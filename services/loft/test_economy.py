import gzip
import io
import json
import os
import re
from pathlib import Path
import sqlite3
import struct
from contextlib import closing
import tempfile
import unittest
from urllib.parse import urlencode
from concurrent.futures import ThreadPoolExecutor
from unittest.mock import patch
import economy


class EconomyTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.db = self.temp.name + "/test.sqlite"
        for change in (patch.dict(os.environ, PSBOX_ECONOMY_DB=self.db, PSBOX_MINIGAME_MIN_SECONDS="0"),
                       patch.object(economy, "verify_xbox", side_effect=lambda auth: {"test-A": ("123", "PlayerA"), "test-B": ("456", "PlayerB")}[auth])):
            change.start()
            self.addCleanup(change.stop)
        with closing(sqlite3.connect(self.db)) as db:
            db.executescript(economy.SCHEMA)

    def post(self, path, auth, **payload):
        body = json.dumps(payload).encode()
        status = []
        response = economy.application(dict(PATH_INFO="/v1/"+path, REQUEST_METHOD="POST",
                HTTP_AUTHORIZATION=auth, CONTENT_LENGTH=str(len(body)), **{"wsgi.input": io.BytesIO(body)}),
                lambda code, headers: status.append(code))
        return int(status[0][:3]), json.loads(response[0])

    def test_account_and_presence(self):
        with patch.object(economy, "time", return_value=100):
            with ThreadPoolExecutor(2) as pool:
                accounts = list(pool.map(lambda _: self.post("session", "test-A")[1], range(2)))
        first, second = accounts
        self.assertEqual(first["gold"], 200)
        self.assertEqual(first["style"], economy.STARTER_STYLE)
        self.assertEqual(first["style"]["windowDecor"], "none")
        self.assertEqual(first["style"]["floorPattern"], "planks")
        self.assertEqual(first["style"]["wallPattern"], "solid")
        self.assertEqual(first["avatarConfig"], economy.STARTER_AVATAR)
        self.assertEqual(first["avatarConfig"]["pantsStyle"], "jeans")
        self.assertEqual(first["avatarConfig"]["shoeStyle"], "none")
        self.assertEqual(first["avatarConfig"]["accessoryStyle"], "none")
        self.assertEqual(first["avatarConfig"]["hairStyle"], "short")
        self.assertEqual(first["avatarConfig"]["eyeStyle"], "classic")
        self.assertEqual(first["avatarConfig"]["mouthStyle"], "calm")
        self.assertEqual(first["avatarConfig"]["outfitStyle"], "hoodie")
        self.assertEqual(sum(first["inventory"].values()), 7)
        self.assertEqual(len(first["placements"]), 7)
        playmat = next(p for p in first["placements"] if p["item"] == "game_tcg")
        self.assertEqual(playmat["surface"], "table_wood")
        self.assertEqual(first["collection"], first["decks"][0]["cards"])
        self.assertEqual(sum(first["collection"].values()), 30)
        self.assertEqual(first["passiveDailyCap"], 100)
        self.assertEqual(first["passiveSecondsPerGold"], 300)
        self.assertEqual(first["passiveGoldToday"], 0)
        self.assertEqual(first["minigameHourlyCap"], 60)
        self.assertEqual(first["minigameDailyCap"], 120)
        self.assertEqual(first["minigameGoldToday"], 0)
        schedule = [
            (160, 200), (220, 200), (280, 200), (340, 200), (399, 200), (400, 201),
            (490, 201), (550, 201), (610, 201), (670, 201), (730, 201), (790, 202),
        ]
        for now, gold in schedule:
            with patch.object(economy, "time", return_value=now):
                for account in (first, second):
                    status, data = self.post("presence", "Bearer "+account["token"], xuid="456", gold=99999)
                    self.assertEqual((status, data["gold"], data["xuid"]), (200, gold, "123"))

    @unittest.skipUnless(os.environ.get("PSBOX_LOFT_REPLAY_BINARY"), "native replay verifier unavailable")
    def test_poker_replay_for_both_accounts_and_idempotence(self):
        with patch.dict(os.environ, PSBOX_LOFT_POKER_PILOT_XUID="123"):
            first = self.post("session", "test-A")[1]
            second = self.post("session", "test-B")[1]
            auth = "Bearer " + first["token"]
            other = "Bearer " + second["token"]
            self.assertTrue(first["minigameRewards"])
            self.assertTrue(second["minigameRewards"])
            with patch.object(economy.secrets, "randbelow", return_value=1):
                status, match = self.post("poker", auth, start=True)
            self.assertEqual((status, match["pokerSeed"]), (200, 2))
            winning_moves = [[action, 0] for action in (5, -1, 5, -1, 5, -1, 5)]
            key = match["pokerMatch"]
            self.assertEqual(self.post("poker", other, match=key, moves=winning_moves)[0], 409)
            self.assertEqual(self.post("poker", auth, match=key, moves=winning_moves[:-1])[0], 400)
            for _ in range(2):
                status, result = self.post("poker", auth, match=key, moves=winning_moves)
                self.assertEqual((status, result["pokerReward"], result["gold"]), (200, 3, 203))
            self.assertEqual(self.post("session", "test-A")[1]["gold"], 203)
            self.assertEqual(self.post("session", "test-B")[1]["gold"], 200)
            with patch.object(economy.secrets, "randbelow", return_value=match["pokerSeed"] - 1):
                status, other_match = self.post("poker", other, start=True)
            self.assertEqual(status, 200)
            self.assertNotEqual(other_match["pokerMatch"], key)
            for _ in range(2):
                status, result = self.post("poker", other, match=other_match["pokerMatch"], moves=winning_moves)
                self.assertEqual((status, result["pokerReward"], result["gold"]), (200, 3, 203))
            self.assertEqual(self.post("session", "test-A")[1]["gold"], 203)
            self.assertEqual(self.post("session", "test-B")[1]["gold"], 203)

    @unittest.skipUnless(os.environ.get("PSBOX_LOFT_REPLAY_BINARY"), "native replay verifier unavailable")
    def test_recorded_kart_championship_rewards(self):
        fixtures = Path(__file__).with_name("fixtures")
        auth = "Bearer " + self.post("session", "test-A")[1]["token"]
        starting_gold = self.post("session", "test-A")[1]["gold"]
        races = (("kart-50cc", 0, 2), ("kart-100cc", 1, 4), ("kart-150cc", 2, 7),
                 ("kart-ps5-50cc", 0, 2))
        for name, difficulty, reward in races:
            with self.subTest(recording=name):
                with gzip.open(fixtures / f"{name}.txt.gz", "rt") as recording:
                    game, seed, runs, tier = recording.readline().split()
                    self.assertIn(game, ("kart", "kart7"))
                    self.assertEqual(int(tier), difficulty)
                    replay = bytearray()
                    for line in recording:
                        micros, steering, flags, repeats = map(int, line.split())
                        replay.extend(struct.pack(">HbBH", micros + 1, steering, flags, repeats))
                self.assertEqual(len(replay), 6 * int(runs))
                with patch.object(economy.secrets, "randbelow", return_value=int(seed) - 1):
                    status, match = self.post("kart", auth, difficulty=difficulty)
                self.assertEqual(status, 200)
                for _ in range(2):
                    status, result = self.post("kart", auth, match=match["kartMatch"],
                                               replay="v7:" + replay.hex())
                    self.assertEqual(status, 200)
                    self.assertEqual((result["kartReward"], result["gold"]),
                                     (reward, starting_gold + reward))
                starting_gold += reward

    @unittest.skipUnless(os.environ.get("PSBOX_KART_REPLAY_FIXTURE"), "native Kart replay fixture unavailable")
    def test_kart_replay_for_both_accounts_and_idempotence(self):
        lines = Path(os.environ["PSBOX_KART_REPLAY_FIXTURE"]).read_text().splitlines()
        game, seed, count, difficulty = lines[0].split()
        self.assertEqual(game, "kart")
        self.assertEqual(int(count), len(lines) - 1)
        chunks = []
        for line in lines[1:]:
            micros, steering, flags, repeats = map(int, line.split())
            chunks.append(struct.pack(">HbBH", micros + 1, steering, flags, repeats).hex())
        with patch.dict(os.environ, PSBOX_LOFT_POKER_PILOT_XUID="123"):
            first = self.post("session", "test-A")[1]
            second = self.post("session", "test-B")[1]
            auth = "Bearer " + first["token"]
            other = "Bearer " + second["token"]
            with patch.object(economy.secrets, "randbelow", return_value=int(seed) - 1):
                status, match = self.post("kart", auth, difficulty=int(difficulty))
            self.assertEqual((status, match["kartSeed"]), (200, int(seed)))
            key = match["kartMatch"]
            self.assertEqual(self.post("kart", other, match=key, replay="".join(chunks))[0], 409)
            self.assertEqual(self.post("kart", auth, match=key, replay=chunks[0])[0], 400)
            for _ in range(2):
                status, result = self.post("kart", auth, match=key, replay="".join(chunks))
                self.assertEqual((status, result["kartReward"], result["gold"]), (200, 1, 201))
            self.assertEqual(self.post("session", "test-A")[1]["gold"], 201)
            self.assertEqual(self.post("session", "test-B")[1]["gold"], 200)
            with patch.object(economy.secrets, "randbelow", return_value=match["kartSeed"] - 1):
                status, other_match = self.post("kart", other, difficulty=int(difficulty))
            self.assertEqual(status, 200)
            self.assertNotEqual(other_match["kartMatch"], key)
            for _ in range(2):
                status, result = self.post("kart", other, match=other_match["kartMatch"], replay="".join(chunks))
                self.assertEqual((status, result["kartReward"], result["gold"]), (200, 1, 201))
            self.assertEqual(self.post("session", "test-A")[1]["gold"], 201)
            self.assertEqual(self.post("session", "test-B")[1]["gold"], 201)

    @unittest.skipUnless(os.environ.get("PSBOX_TCG_REPLAY_FIXTURE"), "native TCG replay fixture unavailable")
    def test_tcg_owned_deck_and_idempotent_replay(self):
        lines = Path(os.environ["PSBOX_TCG_REPLAY_FIXTURE"]).read_text().splitlines()
        game, seed, count, tier = lines[0].split()
        self.assertEqual(game, "tcg")
        deck = lines[1].split()
        moves = [list(map(int, line.split())) for line in lines[2:]]
        self.assertEqual(len(moves), int(count))
        with patch.dict(os.environ, PSBOX_LOFT_POKER_PILOT_XUID="123"):
            first = self.post("session", "test-A")[1]
            second = self.post("session", "test-B")[1]
            auth = "Bearer " + first["token"]
            other = "Bearer " + second["token"]
            modified = ["s01_002"] + deck[1:]
            self.assertEqual(self.post("tcg", auth, tier=int(tier), deck=modified)[0], 409)
            with patch.object(economy.secrets, "randbelow", return_value=int(seed) - 1):
                status, match = self.post("tcg", auth, tier=int(tier), deck=deck)
            self.assertEqual((status, match["tcgSeed"]), (200, int(seed)))
            key = match["tcgMatch"]
            self.assertEqual(self.post("tcg", other, match=key, moves=moves)[0], 409)
            self.assertEqual(self.post("tcg", auth, match=key, moves=moves[:-1])[0], 400)
            expected_reward = economy.TCG_REWARDS_BY_TIER[int(tier)]
            for _ in range(2):
                status, result = self.post("tcg", auth, match=key, moves=moves)
                self.assertEqual((status, result["tcgReward"], result["gold"]), (200, expected_reward, 200 + expected_reward))
            self.assertEqual(self.post("session", "test-A")[1]["gold"], 200 + expected_reward)
            self.assertEqual(self.post("session", "test-B")[1]["gold"], 200)
            with patch.object(economy.secrets, "randbelow", return_value=match["tcgSeed"] - 1):
                status, other_match = self.post("tcg", other, tier=int(tier), deck=deck)
            self.assertEqual(status, 200)
            self.assertNotEqual(other_match["tcgMatch"], key)
            for _ in range(2):
                status, result = self.post("tcg", other, match=other_match["tcgMatch"], moves=moves)
                self.assertEqual((status, result["tcgReward"], result["gold"]), (200, expected_reward, 200 + expected_reward))
            self.assertEqual(self.post("session", "test-A")[1]["gold"], 200 + expected_reward)
            self.assertEqual(self.post("session", "test-B")[1]["gold"], 200 + expected_reward)

    def test_uno_server_replay_and_single_credit(self):
        first = self.post("session", "test-A")[1]
        second = self.post("session", "test-B")[1]
        auth = "Bearer " + first["token"]
        other = "Bearer " + second["token"]
        # Generated by UnoEngine on Linux with seed 5 and blue wildcards.
        moves = [[index, 1] for index in (5, 5, -1, 2, -1, 1, 3, 0, -1,
                                         2, 2, -1, 0, 0, -1, 0, 0)]
        with patch.object(economy.secrets, "randbelow", return_value=9):
            status, abandoned = self.post("uno", auth, start=True)
        self.assertEqual((status, abandoned["unoSeed"]), (200, 10))
        with patch.object(economy.secrets, "randbelow", return_value=4):
            status, match = self.post("uno", auth, start=True)
        self.assertEqual((status, match["unoSeed"]), (200, 5))
        key = match["unoMatch"]
        self.assertNotEqual(key, abandoned["unoMatch"])
        self.assertEqual(self.post("uno", auth, match=abandoned["unoMatch"], moves=moves)[0], 409)
        self.assertEqual(self.post("uno", other, match=key, moves=moves)[0], 409)
        self.assertEqual(self.post("uno", auth, match=key, moves=moves[:-1])[0], 400)
        self.assertEqual(self.post("uno", auth, match=key, moves=[[999, 0]])[0], 400)
        for _ in range(2):
            status, result = self.post("uno", auth, match=key, moves=moves)
            self.assertEqual((status, result["unoReward"], result["gold"]), (200, 2, 202))
        self.assertEqual(self.post("session", "test-A")[1]["gold"], 202)
        self.assertEqual(self.post("session", "test-B")[1]["gold"], 200)

        with patch.object(economy.secrets, "randbelow", return_value=0):
            _, match = self.post("uno", auth, start=True)
        losing_moves = [[index, 1] for index in (0, -1, -1, 0, 2, -1, 0, 3,
                                                 0, 3, -1, -1, 1, 0, 1)]
        status, result = self.post("uno", auth, match=match["unoMatch"], moves=losing_moves)
        self.assertEqual((status, result["unoReward"], result["gold"]), (200, 0, 202))

    def test_sales_are_account_scoped_and_idempotent(self):
        first = self.post("session", "test-A")[1]
        second = self.post("session", "test-B")[1]
        auth = "Bearer " + first["token"]
        other = "Bearer " + second["token"]

        def edit(revision, number, **payload):
            return self.post("edit", auth, revision=revision, request_id=f"{number:032x}", **payload)

        self.assertEqual(edit(0, 1, sale={"kind": "furn", "key": "chair_cafe"})[0], 409)
        status, state = edit(0, 2, cart=[{"kind": "furn", "key": "plant", "qty": 1}])
        self.assertEqual((status, state["gold"]), (200, 50))
        sale = {"kind": "furn", "key": "plant"}
        for _ in range(2):
            status, sold = edit(state["revision"], 3, sale=sale)
            self.assertEqual((status, sold["saleGold"], sold["gold"]), (200, 37, 87))
            self.assertNotIn("plant", sold["inventory"])
        self.assertEqual(edit(sold["revision"], 4, sale=sale)[0], 409)

        card = next(iter(first["collection"]))
        sale = {"kind": "card", "key": card}
        self.assertEqual(edit(sold["revision"], 5, sale=sale)[0], 409)
        count = first["collection"][card]
        active = dict(first["collection"])
        del active[card]
        status, moved = edit(sold["revision"], 6, activeDeck=0, decks=[
            {"name": "Active", "cards": active},
            {"name": "Spare", "cards": {card: count}, "order": [card] * count},
            {"name": "Slot3", "cards": {}},
            {"name": "Slot4", "cards": {}},
            {"name": "Slot5", "cards": {}},
        ])
        self.assertEqual(status, 200)
        # Cards used in ANY deck (including inactive decks) are protected from sale
        self.assertEqual(edit(moved["revision"], 7, sale=sale)[0], 409)
        spare_cards = {card: count - 1} if count > 1 else {}
        status, freed = edit(moved["revision"], 8, activeDeck=0, decks=[
            {"name": "Active", "cards": active},
            {"name": "Spare", "cards": spare_cards, "order": [card] * (count - 1)},
            {"name": "Slot3", "cards": {}},
            {"name": "Slot4", "cards": {}},
            {"name": "Slot5", "cards": {}},
        ])
        self.assertEqual(status, 200)
        status, sold_card = edit(freed["revision"], 9, sale=sale)
        self.assertEqual(status, 200)
        self.assertGreater(sold_card["saleGold"], 0)
        restored = self.post("session", "test-A")[1]
        self.assertEqual(restored["collection"].get(card, 0), count - 1)
        self.assertEqual(restored["decks"][1]["order"], [card] * (count - 1))
        self.assertEqual(restored["gold"], 87 + sold_card["saleGold"])
        untouched = self.post("presence", other)[1]
        for field in ("gold", "inventory", "collection", "decks"):
            self.assertEqual(untouched[field], second[field])

    def test_closed_client_and_repeated_login(self):
        def post_at(now, route, auth):
            with patch.object(economy, "time", return_value=now):
                status, state = self.post(route, auth)
                self.assertEqual(status, 200)
                return state
        def login(now):
            state = post_at(now, "session", "test-A")
            self.assertEqual(state["gold"], 200)
            return "Bearer " + state["token"]

        first = login(100)
        for tick in (160, 220, 280, 340, 380):
            self.assertEqual(post_at(tick, "presence", first)["gold"], 200)
        login(400)  # 20 seconds closed must not complete the first 5-minute interval (280s accrued).
        login(430)
        second = login(9000)  # Long shutdown preserves the 280s remainder.
        self.assertEqual(post_at(9019, "presence", second)["gold"], 200)
        self.assertEqual(post_at(9020, "presence", second)["gold"], 201)

    def test_catalog_matches_linux_and_tcg(self):
        approved_prices = {
            "stool_wood": 180, "stool_classic": 200, "chair_cafe": 220, "stool_scandi": 250,
            "stool_casino": 280, "stool_leather": 320, "chair_lounge": 350, "stool_neon": 380,
            "stool_cyber": 420, "chair_gamer": 450,
            "table_wood": 400, "bookshelf": 450, "tv_rack": 500, "counter": 520,
            "sofa": 600, "sofa_cream": 680, "table_casino": 750, "sofa_leather": 900,
            "table_neon": 950, "table_tcg": 1200,
            "plant": 150, "plant_snake": 180, "lamp": 220, "plant_bonsai": 280,
            "lamp_tripod": 320, "rug_blue": 400, "rug_emerald": 400, "lamp_neon": 420,
            "neon_sign": 480, "window_city": 800, "window_rain": 950, "trophy_wall": 2000,
            "game_tcg": 200, "game_uno": 500, "game_poker": 500, "tv_frame": 950,
            "tv_wall": 1000, "fridge_slim": 1200, "tv_console": 1450, "tv_cinema": 1750,
            "fridge": 2000, "arcade_kart": 2000, "mini_console": 4800,
            "food_bread": 50, "food_choco": 50, "food_pizza": 75, "food_cake": 75,
            "drink_pack": 50,
            "drink_soda_cola": 50, "drink_soda_orange": 50, "drink_soda_lime": 50, "drink_soda_blue": 50,
            "drink_juice_orange": 50, "drink_juice_grape": 50, "drink_juice_strawberry": 50, "drink_juice_tropical": 50,
            "drink_energy_neon": 60, "drink_energy_silver": 60, "drink_energy_volt": 60, "drink_energy_blaze": 60,
            "console_ps5": 800, "gamepad_ps5": 200,
            "console_xbox_series_x": 800, "gamepad_xbox_series_x": 200,
            "console_xbox_series_s": 800, "gamepad_xbox_series_s": 200,
            "console_xbox_360": 800, "gamepad_xbox_360": 200,
            "console_xbox": 800, "gamepad_xbox": 200,
            "console_snes": 800, "gamepad_snes": 200,
            "console_switch": 800, "gamepad_switch": 200,
            "console_nintendo_64": 800, "gamepad_nintendo_64": 200,
            "console_mega_drive": 800, "gamepad_mega_drive": 200,
            "console_gamecube": 800, "gamepad_gamecube": 200,
            "console_ps1": 800, "gamepad_ps1": 200,
            "console_ps2": 800, "gamepad_ps2": 200,
            "console_ps3": 800, "gamepad_ps3": 200,
            "console_ps4": 800, "gamepad_ps4": 200,
            "console_xbox_one": 800, "gamepad_xbox_one": 200,
            "tcg_booster_pack": 0,
        }
        self.assertEqual(economy.CATALOG["prices"], approved_prices)
        self.assertEqual(len(economy.CATALOG["palettes"]["default"]), 16)
        self.assertEqual(len(economy.CATALOG["palettes"]["hair"]), 16)

        root = Path(__file__).resolve().parents[2]
        source = (root / "src/loft/loft_map.cpp").read_text()
        spec_ids = re.findall(r'FurnitureSpec\{\s*"([^"]+)"', source)
        self.assertEqual(set(spec_ids), set(economy.CATALOG["prices"]))
        macro_entries = re.findall(
            r'FurnitureSpec\{\s*"([^"]+)".*?Currency::Gold,\s*LOFT_PRICE\((\w+),\s*(\d+),\s*(\d+)\)',
            source,
            re.S,
        )
        direct_entries = re.findall(
            r'FurnitureSpec\{\s*"([^"]+)".*?Currency::Gold,\s*(\d+)\b',
            source,
            re.S,
        )
        if direct_entries and not macro_entries:
            self.assertEqual({item: int(price) for item, price in direct_entries}, economy.CATALOG["prices"])
        elif macro_entries and "LOFT_PRICE(tv_wall, 840, 420)" not in source:
            self.assertTrue(all(item == price_id and p1 == p2 for item, price_id, p1, p2 in macro_entries))
            self.assertEqual({item: int(p1) for item, _, p1, _ in macro_entries}, economy.CATALOG["prices"])

        consumables = re.findall(
            r'FurnitureSpec\{\s*"([^"]+)"(?:(?!FurnitureSpec\{).)*?ConsumableSpec\{true,\s*(\d+)',
            source,
            re.S,
        )
        self.assertEqual(len(consumables), 17)
        self.assertEqual({item: int(uses) for item, uses in consumables}, economy.CATALOG["consumables"])
        source = (root / "src/loft/minigames/tcg/tcg_catalog.cpp").read_text()
        starter = source.split("kStarter[] = {", 1)[1].split("};", 1)[0]
        cards = re.findall(r'\{"(s01_\d+)", (\d+)\}', starter)
        self.assertEqual({card: int(qty) for card, qty in cards}, economy.CATALOG["starter_deck"])

    def test_checkout_edit_and_login_again(self):
        first = self.post("session", "test-A")[1]
        auth = "Bearer " + first["token"]
        cart = dict(revision=0, request_id="1"*32,
                    cart=[dict(kind="furn",key="plant",qty=1)])
        status, paid = self.post("edit",auth,**cart)
        self.assertEqual((status,paid["gold"],paid["inventory"]["plant"]),(200,50,1))
        self.assertEqual(self.post("edit",auth,**cart)[1]["gold"],50)
        rows = paid["placements"] + [dict(instance="plant1",item="plant",x=5,y=6,rot=1,surface=None)]
        decks = paid["decks"]
        decks[0]["cards"]["s01_096"] -= 1
        style = dict(paid["style"],roomLightOn=True)
        edit = dict(revision=1,request_id="2"*32,placements=rows,decks=decks,activeDeck=0,style=style)
        self.assertEqual(self.post("edit",auth,**edit)[0],200)
        status, reopened = self.post("session","test-A")
        self.assertEqual((status,reopened["gold"],reopened["placements"],reopened["decks"],reopened["style"]),
                         (200,50,rows,decks,style))
        self.assertEqual(self.post("edit",auth,**dict(edit,request_id="3"*32))[0],409)
        invalid = dict(edit,revision=2,request_id="4"*32,
                       cart=[dict(kind="furn",key="food_bread",qty=1)],
                       decks=[dict(name="Invalid",cards={"s01_999":1})])
        self.assertEqual(self.post("edit",auth,**invalid)[0],400)
        restored = self.post("session","test-A")[1]
        self.assertNotIn("food_bread", restored["inventory"])
        self.assertEqual((restored["gold"],restored["inventory"]["plant"],restored["revision"]),(50,1,2))
        self.assertEqual(self.post("session","test-B")[1]["gold"],200)

    def test_booster_charges_once_and_persists(self):
        first = self.post("session", "test-A")[1]
        auth = "Bearer " + first["token"]
        order = dict(booster=True, request_id="b"*32, revision=first["revision"])
        status, bought = self.post("edit", auth, **order)
        self.assertEqual((status, bought["gold"], bought["packsOpened"]), (200, 150, 1))
        self.assertEqual(len(bought["boosterPulls"]), 5)
        self.assertEqual(sum(bought["collection"].values()), 35)
        energy = {card[0] for card in economy.CATALOG["booster"]["cards"] if card[2]}
        self.assertIn(bought["boosterPulls"][0]["card"].split("@")[0], energy)
        self.assertEqual(self.post("edit", auth, **order), (200, bought))
        reopened = self.post("session", "test-A")[1]
        self.assertEqual((reopened["gold"], reopened["collection"]), (150, bought["collection"]))
        with closing(sqlite3.connect(self.db)) as db, db:
            db.execute("INSERT INTO ledger(xuid, ref, delta) VALUES(?,?,?)", ("123", "test-spend", -125))
        denied = dict(order, request_id="c"*32, revision=bought["revision"])
        self.assertEqual(self.post("edit", auth, **denied)[0], 409)
        self.assertEqual(self.post("presence", auth)[1]["collection"], bought["collection"])

    def test_kofi_sandbox_links_only_the_authenticated_account(self):
        auth = "Bearer " + self.post("session", "test-A")[1]["token"]
        other = "Bearer " + self.post("session", "test-B")[1]["token"]
        with patch.dict(os.environ, PSBOX_KOFI_TEST="0"):
            self.assertEqual(self.post("kofi/test-link", auth)[0], 404)
        with patch.dict(os.environ, PSBOX_KOFI_TEST="1"):
            self.assertEqual(self.post("kofi/test-link", "Bearer invalid")[0], 401)
            code = self.post("kofi/test-link", auth, xuid="456")[1]["linkCode"]
        event = dict(type="Donation", kofi_transaction_id="test-" + "a" * 32, message=code)
        with closing(sqlite3.connect(self.db)) as db, db:
            now = int(economy.time())
            self.assertEqual(economy.credit_kofi_test_event(db, event, now),
                             {"credited": 100, "gold": 300})
            self.assertEqual(economy.credit_kofi_test_event(db, event, now),
                             {"credited": 0, "gold": 300})
            with self.assertRaises(ValueError):
                economy.credit_kofi_test_event(db, dict(event, kofi_transaction_id="test-" + "b"*32), now)
        self.assertEqual(self.post("presence", auth)[1]["gold"], 300)
        self.assertEqual(self.post("presence", other)[1]["gold"], 200)

    def test_kofi_http_notification(self):
        login = self.post("session", "test-A")[1]
        auth = "Bearer " + login["token"]
        with patch.dict(os.environ, PSBOX_KOFI_TEST="1", PSBOX_KOFI_VERIFICATION_TOKEN="fixture"):
            code = self.post("kofi/test-link", auth)[1]["linkCode"]

            def notify(token, event_id):
                event = dict(verification_token=token, type="Tip", message="Fixed sample text",
                             kofi_transaction_id=event_id)
                data = urlencode({"data": json.dumps(event)}).encode()
                status = []
                body = economy.application(dict(PATH_INFO="/v1/kofi/test-webhook/" + code,
                    REQUEST_METHOD="POST", CONTENT_TYPE="application/x-www-form-urlencoded",
                    CONTENT_LENGTH=str(len(data)), **{"wsgi.input": io.BytesIO(data)}),
                    lambda value, headers: status.append(int(value[:3])))
                return status[0], json.loads(body[0])

            event_id = "b162ad62-ddea-4dc9-883a-ade887aeb138"
            self.assertEqual(notify("wrong", event_id)[0], 401)
            self.assertEqual(notify("fixture", "payment-id")[0], 400)
            self.assertEqual(notify("fixture", event_id), (200, {"credited": 100}))
            self.assertEqual(notify("fixture", event_id.upper()), (200, {"credited": 0}))
            self.assertEqual(self.post("presence", auth)[1]["gold"], 300)

    def test_kofi_production_webhook_brl_and_account_link(self):
        with patch.dict(os.environ, PSBOX_KOFI_PRODUCTION="1",
                        PSBOX_KOFI_GOLD_PER_UNIT='{"BRL":100}',
                        PSBOX_KOFI_VERIFICATION_TOKEN="fixture"):
            first = self.post("session", "test-A")[1]
            second = self.post("session", "test-B")[1]
            auth = "Bearer " + first["token"]
            code = first["kofiLinkCode"]
            self.assertNotEqual(code, second["kofiLinkCode"])
            self.assertEqual(code, self.post("session", "test-A")[1]["kofiLinkCode"])

            def notify(**overrides):
                event = dict(type="Tip", verification_token="fixture", message=code,
                             amount="12.34", currency="BRL",
                             kofi_transaction_id="b162ad62-ddea-4dc9-883a-ade887aeb138")
                event.update(overrides)
                raw = urlencode({"data": json.dumps(event)}).encode()
                status = []
                body = economy.application(dict(PATH_INFO="/v1/kofi/webhook",
                    REQUEST_METHOD="POST", CONTENT_TYPE="application/x-www-form-urlencoded",
                    CONTENT_LENGTH=str(len(raw)), **{"wsgi.input": io.BytesIO(raw)}),
                    lambda value, headers: status.append(int(value[:3])))
                return status[0], json.loads(body[0])

            self.assertEqual(notify(verification_token="wrong")[0], 401)
            self.assertEqual(notify(currency="USD"), (200, {"credited": 0}))
            self.assertEqual(notify(message="Test from Ko-fi"), (200, {"credited": 0}))
            self.assertEqual(notify(), (200, {"credited": 1234}))
            self.assertEqual(notify(message=second["kofiLinkCode"]), (200, {"credited": 0}))
            self.assertEqual(self.post("presence", auth)[1]["gold"], 1434)
            self.assertEqual(self.post("session", "test-B")[1]["gold"], 200)
            with patch.dict(os.environ, PSBOX_KOFI_PRODUCTION="0"):
                self.assertEqual(notify()[0], 404)
                self.assertNotIn("kofiLinkCode", self.post("session", "test-A")[1])

    def test_stripe_checkout_credits_only_verified_paid_test_order(self):
        first = self.post("session", "test-A")[1]
        auth = "Bearer " + first["token"]
        self.assertEqual(self.post("stripe/test-checkout", auth, request_id="a"*32)[0], 404)
        with patch.dict(os.environ, PSBOX_STRIPE_TEST_KEY="sk_test_fixture",
                        PSBOX_STRIPE_TEST_WEBHOOK_SECRET="whsec_fixture"):
            with patch.object(economy, "create_stripe_checkout",
                              return_value="https://checkout.stripe.com/test") as create:
                self.assertEqual(self.post("stripe/test-checkout", "Bearer invalid", request_id="a"*32)[0], 401)
                status, checkout = self.post("stripe/test-checkout", auth, request_id="a"*32, xuid="456", amountMinor=1234)
                self.assertEqual((status, checkout["checkoutUrl"]), (200, "https://checkout.stripe.com/test"))
                reference = create.call_args.args[0]

            def notify(event_type="checkout.session.completed", *, signed=True, live=False, **fields):
                session = dict(id="cs_test_fixture", livemode=live, mode="payment",
                               payment_status="paid", currency="brl", amount_total=1234, payment_intent="pi_fixture",
                               client_reference_id=reference)
                session.update(fields)
                raw = json.dumps(dict(type=event_type, livemode=live, data={"object": session})).encode()
                timestamp = str(int(economy.time()))
                signature = economy.hmac_digest(b"whsec_fixture", timestamp.encode()+b"."+raw, "sha256").hex()
                status = []
                response = economy.application(dict(PATH_INFO="/v1/stripe/test-webhook", REQUEST_METHOD="POST",
                    HTTP_STRIPE_SIGNATURE=f"t={timestamp},v1={signature if signed else 'invalid'}",
                    CONTENT_LENGTH=str(len(raw)), **{"wsgi.input": io.BytesIO(raw)}),
                    lambda value, headers: status.append(int(value[:3])))
                return status[0], json.loads(response[0])

            self.assertEqual(notify(signed=False)[0], 401)
            self.assertEqual(notify(live=True)[0], 401)
            self.assertEqual(notify("checkout.session.expired"), (200, {"credited": 0}))
            self.assertEqual(notify(payment_status="unpaid"), (200, {"credited": 0}))
            self.assertEqual(notify(amount_total=500), (200, {"credited": 0}))
            self.assertEqual(notify("checkout.session.async_payment_succeeded"), (200, {"credited": 1234}))
            self.assertEqual(notify(), (200, {"credited": 0}))
            self.assertEqual(self.post("presence", auth)[1]["gold"], 1434)
            self.assertEqual(self.post("session", "test-B")[1]["gold"], 200)
            for amount in (99, 100001, True, 1.5):
                self.assertEqual(self.post("stripe/test-checkout", auth, request_id="b"*32, amountMinor=amount)[0], 400)
            with closing(sqlite3.connect(self.db)) as db, db:
                db.execute("INSERT INTO ledger(xuid, ref, delta) VALUES('123','test-spend',-1200)")
            self.assertEqual(notify("charge.refunded", amount_refunded=500), (200, {"reversed": 500}))
            self.assertEqual(notify("charge.refunded", amount_refunded=1234), (200, {"reversed": 734}))
            self.assertEqual(notify("charge.refunded", amount_refunded=500), (200, {"reversed": 0}))
            self.assertEqual(self.post("presence", auth)[1]["gold"], -1000)
            self.assertEqual(self.post("purchase", auth, item="plant", request_id="b"*32)[0], 409)
            self.assertEqual(self.post("stripe/test-checkout", auth, request_id="b"*32, amountMinor=100)[0], 409)

    def test_stripe_live_isolated_and_paused(self):
        auth = "Bearer " + self.post("session", "test-A")[1]["token"]
        settings = dict(PSBOX_STRIPE_LIVE_ENABLED="0", PSBOX_STRIPE_LIVE_PILOT_XUID="123", PSBOX_STRIPE_LIVE_KEY="rk_live_fixture",
                        PSBOX_STRIPE_LIVE_WEBHOOK_SECRET="whsec_live_fixture",
                        PSBOX_STRIPE_LIVE_RETURN_URL="https://example.com/return")
        with patch.dict(os.environ, **settings), patch.object(economy, "create_stripe_checkout",
                              return_value="https://checkout.stripe.com/live") as create:
            order = dict(amountMinor=100, request_id="d"*32)
            self.assertEqual(self.post("stripe/checkout", auth, **order)[0], 404)
            create.assert_not_called()
            with patch.dict(os.environ, PSBOX_STRIPE_LIVE_ENABLED="1"):
                other = "Bearer " + self.post("session", "test-B")[1]["token"]
                self.assertEqual(self.post("stripe/checkout", other, **order)[0], 404)
                self.assertEqual(self.post("stripe/checkout", auth, **dict(order, amountMinor=101))[0], 400)
                self.assertEqual(self.post("stripe/checkout", auth, **order)[0], 200)
                self.assertTrue(create.call_args.kwargs["live"])
                reference = create.call_args.args[0]
            session = dict(id="cs_live_fixture", livemode=True, mode="payment",
                           payment_status="paid", currency="brl", amount_total=100,
                           payment_intent="pi_fixture", client_reference_id=reference)

            def notify(kind, obj, *, live=True, secret=b"whsec_live_fixture"):
                raw = json.dumps(dict(type=kind, livemode=live, data={"object": obj})).encode()
                timestamp = str(int(economy.time()))
                signature = economy.hmac_digest(secret, timestamp.encode()+b"."+raw, "sha256").hex()
                status = []
                response = economy.application(dict(PATH_INFO="/v1/stripe/webhook", REQUEST_METHOD="POST",
                    HTTP_STRIPE_SIGNATURE=f"t={timestamp},v1={signature}",
                    CONTENT_LENGTH=str(len(raw)), **{"wsgi.input": io.BytesIO(raw)}),
                    lambda value, headers: status.append(int(value[:3])))
                return status[0], json.loads(response[0])

            self.assertEqual(notify("checkout.session.completed", session, live=False)[0], 401)
            self.assertEqual(notify("checkout.session.completed", session, secret=b"whsec_test_fixture")[0], 401)
            self.assertEqual(notify("checkout.session.completed", session), (200, {"credited": 100}))
            self.assertEqual(notify("checkout.session.completed", session), (200, {"credited": 0}))
            self.assertEqual(notify("charge.refunded", dict(livemode=True, currency="brl",
                payment_intent="pi_fixture", amount_refunded=100)), (200, {"reversed": 100}))
            self.assertEqual(self.post("presence", auth)[1]["gold"], 200)
            with closing(sqlite3.connect(self.db)) as db:
                self.assertEqual(db.execute("SELECT count(*) FROM stripe_test_orders").fetchone()[0], 0)
                self.assertEqual(db.execute("SELECT count(*) FROM stripe_live_orders").fetchone()[0], 1)

    def test_stripe_public_checkout_range(self):
        with patch.dict(os.environ, PSBOX_STRIPE_LIVE_ENABLED="1", PSBOX_STRIPE_LIVE_PUBLIC="1",
                        PSBOX_STRIPE_LIVE_KEY="rk_live_fixture", PSBOX_STRIPE_LIVE_WEBHOOK_SECRET="whsec_fixture",
                        PSBOX_STRIPE_LIVE_RETURN_URL="https://example.com/return"):
            other = self.post("session", "test-B")[1]
            self.assertFalse(other["stripeLivePilot"])
            auth = "Bearer " + other["token"]
            with patch.object(economy, "create_stripe_checkout", return_value="https://checkout.stripe.com/live"):
                for amount, status in ((99, 400), (100, 200), (1234, 200), (100000, 200), (100001, 400)):
                    self.assertEqual(self.post("stripe/checkout", auth, amountMinor=amount,
                                               request_id=f"{amount:032x}")[0], status)

    def test_avatar_persists_for_only_the_authenticated_account(self):
        first = self.post("session", "test-A")[1]
        other = self.post("session", "test-B")[1]
        avatar = dict(bodyType="female", hairStyle="bob", eyeStyle="classic",
                      mouthStyle="smile", outfitStyle="hoodie", pantsStyle="jeans",
                      shoeStyle="none", accessoryStyle="none")
        avatar.update({name: 0xFF123456 for name in ("skinColor", "hairColor", "eyeColor",
            "outfitColor", "pantsColor", "shoeColor", "accessoryColor")})
        status, saved = self.post("edit", "Bearer " + first["token"],
                                  request_id="e"*32, revision=first["revision"], avatarConfig=avatar, xuid="456")
        self.assertEqual(status, 200)
        self.assertEqual(saved["avatarConfig"], avatar)
        self.assertEqual(self.post("session", "test-A")[1]["avatarConfig"], avatar)
        self.assertEqual(self.post("presence", "Bearer " + other["token"])[1]["avatarConfig"],
                         economy.STARTER_AVATAR)

    def test_shop(self):
        auth = "Bearer " + self.post("session", "test-A")[1]["token"]
        order = dict(item="stool_wood", request_id="a"*32)
        with ThreadPoolExecutor(2) as pool:
            results=list(pool.map(lambda _:self.post("purchase", auth, **order),range(2)))
        for status, data in results:
            self.assertEqual((status,data["gold"],data["inventory"]["stool_wood"]), (200,20,1))
        self.assertEqual(self.post("purchase", auth, item="plant", request_id="b"*32)[0],409)
        self.assertEqual(self.post("purchase", auth, item="food_bread", request_id="a"*32)[0],409)
        self.assertEqual(self.post("presence","Bearer invalid")[0],401)
        self.assertEqual(self.post("session","test-B")[1]["gold"],200)

    def test_sqlite_wal_migration_and_snapshot_without_placements_table(self):
        legacy_path = self.temp.name + "/legacy.sqlite"
        with closing(sqlite3.connect(legacy_path)) as db:
            db.executescript("""
                CREATE TABLE accounts (xuid TEXT PRIMARY KEY, last_seen INTEGER NOT NULL, remainder INTEGER NOT NULL DEFAULT 0);
                CREATE TABLE tcg_matches (xuid TEXT NOT NULL, id TEXT NOT NULL, seed INTEGER NOT NULL, tier INTEGER NOT NULL, deck TEXT NOT NULL, expires INTEGER NOT NULL, finished INTEGER NOT NULL, PRIMARY KEY(xuid,id));
                CREATE TABLE kart_matches (xuid TEXT NOT NULL, id TEXT NOT NULL, seed INTEGER NOT NULL, difficulty INTEGER NOT NULL, expires INTEGER NOT NULL, finished INTEGER NOT NULL, PRIMARY KEY(xuid,id));
                CREATE TABLE poker_matches (xuid TEXT NOT NULL, id TEXT NOT NULL, seed INTEGER NOT NULL, expires INTEGER NOT NULL, finished INTEGER NOT NULL, PRIMARY KEY(xuid,id));
                CREATE TABLE uno_matches (xuid TEXT NOT NULL, id TEXT NOT NULL, seed INTEGER NOT NULL, expires INTEGER NOT NULL, finished INTEGER NOT NULL, PRIMARY KEY(xuid,id));
                CREATE TABLE ledger (xuid TEXT NOT NULL, ref TEXT NOT NULL, delta INTEGER NOT NULL, PRIMARY KEY(xuid, ref));
                CREATE TABLE edit_receipts (xuid TEXT NOT NULL, request_id TEXT NOT NULL, digest TEXT NOT NULL, PRIMARY KEY(xuid,request_id));
            """)
            db.execute("INSERT INTO accounts VALUES('999', 50, 0)")
            db.execute("INSERT INTO ledger VALUES('999', 'starter', 1000)")
        with closing(economy.open_db(legacy_path)) as db:
            self.assertEqual(db.execute("PRAGMA journal_mode").fetchone()[0].lower(), "wal")
            self.assertEqual(db.execute("PRAGMA busy_timeout").fetchone()[0], 10000)
            self.assertEqual(db.execute("PRAGMA foreign_keys").fetchone()[0], 1)
            for table, col in (("ledger", "created"), ("edit_receipts", "created"),
                               ("uno_matches", "started"), ("poker_matches", "started"),
                               ("kart_matches", "started"), ("tcg_matches", "started")):
                cols = {row[1] for row in db.execute(f"PRAGMA table_info({table})")}
                self.assertIn(col, cols)
            indexes = {row[1] for row in db.execute("SELECT type, name FROM sqlite_master WHERE type='index'")}
            for idx in ("idx_sessions_expires", "idx_uno_matches_expires", "idx_poker_matches_expires",
                        "idx_kart_matches_expires", "idx_tcg_matches_expires"):
                self.assertIn(idx, indexes)
            with db:
                economy.provision(db, "888", 200)
            self.assertEqual(db.execute("SELECT count(*) FROM placements").fetchone()[0], 0)
            before_init = economy.snapshot(db, "888")
            with db:
                economy.initial_state(db, "888")
            after_init = economy.snapshot(db, "888")
            self.assertEqual(before_init["placements"], after_init["placements"])
            self.assertEqual(before_init["style"], after_init["style"])

    def test_wsgi_chunked_body_early_bearer_and_xbox_semaphore(self):
        first = self.post("session", "test-A")[1]
        auth = "Bearer " + first["token"]

        def raw_post(path, auth_header, body=b"", include_length=False):
            status = []
            env = dict(PATH_INFO="/v1/" + path, REQUEST_METHOD="POST",
                       HTTP_AUTHORIZATION=auth_header, **{"wsgi.input": io.BytesIO(body)})
            if include_length:
                env["CONTENT_LENGTH"] = str(len(body))
            reply = economy.application(env, lambda code, headers: status.append(int(code[:3])))
            return status[0], json.loads(reply[0])

        # Unauthenticated Bearer probes must return 401 before opening SQLite.
        with patch.object(economy, "open_db", side_effect=AssertionError("DB opened for unauthenticated probe")):
            self.assertEqual(raw_post("presence", "")[0], 401)
            self.assertEqual(raw_post("edit", "Basic abc")[0], 401)
            self.assertEqual(raw_post("uno", "Bearer ")[0], 401)

        # Missing CONTENT_LENGTH (HTTP/2 / chunked) works for empty and JSON bodies and enforces size bounds.
        self.assertEqual(raw_post("presence", auth, b"", include_length=False)[0], 200)
        edit_body = json.dumps(dict(revision=0, request_id="a" * 32,
                                    cart=[dict(kind="furn", key="plant", qty=1)])).encode()
        status, updated = raw_post("edit", auth, edit_body, include_length=False)
        self.assertEqual((status, updated["inventory"]["plant"]), (200, 1))
        self.assertEqual(raw_post("edit", auth, b"{" + b" " * 131072 + b"}", include_length=False)[0], 400)
        self.assertEqual(raw_post("kart", auth, b"{" + b" " * 300000 + b"}", include_length=False)[0], 400)

        # XBOX_SEMAPHORE bounds concurrent Xbox profile lookups to 3.
        import threading
        import time as real_time
        active = 0
        peak = 0
        lock = threading.Lock()

        def slow_xbox(header):
            nonlocal active, peak
            with lock:
                active += 1
                peak = max(peak, active)
            real_time.sleep(0.05)
            with lock:
                active -= 1
            return ("123", "PlayerA")

        with patch.object(economy, "verify_xbox", side_effect=slow_xbox):
            with ThreadPoolExecutor(6) as pool:
                statuses = [res[0] for res in pool.map(lambda _: self.post("session", "test-A"), range(6))]
        self.assertEqual(statuses, [200] * 6)
        self.assertLessEqual(peak, 3)

    def test_sliding_session_ttl_per_user_cap_and_receipt_pruning(self):
        with patch.object(economy, "time", return_value=100):
            first = self.post("session", "test-A")[1]
        auth = "Bearer " + first["token"]
        # Slide TTL at t=3000 -> valid until 6600.
        with patch.object(economy, "time", return_value=3000):
            self.assertEqual(self.post("presence", auth)[0], 200)
        with patch.object(economy, "time", return_value=6000):
            self.assertEqual(self.post("presence", auth)[0], 200)
        with patch.object(economy, "time", return_value=9700):
            self.assertEqual(self.post("presence", auth)[0], 401)

        # Cap active sessions per user to 8 without evicting other accounts.
        with patch.object(economy, "time", return_value=10000):
            other_auth = "Bearer " + self.post("session", "test-B")[1]["token"]
            tokens = ["Bearer " + self.post("session", "test-A")[1]["token"] for _ in range(10)]
            self.assertEqual(self.post("presence", other_auth)[0], 200)
            self.assertEqual([self.post("presence", t)[0] for t in tokens[:2]], [401, 401])
            self.assertEqual([self.post("presence", t)[0] for t in tokens[2:]], [200] * 8)

        # Prune edit_receipts and booster_receipts older than 7 days while keeping recent & created=0 rows.
        active_auth = tokens[-1]
        with patch.object(economy, "time", return_value=10000):
            state = self.post("presence", active_auth)[1]
            status, boosted = self.post("edit", active_auth, booster=True,
                                        request_id="1" * 32, revision=state["revision"])
            self.assertEqual(status, 200)
        with closing(economy.open_db(self.db)) as db, db:
            db.execute("INSERT INTO edit_receipts(xuid, request_id, digest, created) VALUES('123', ?, 'legacy', 0)",
                       ("2" * 32,))
        with patch.object(economy, "time", return_value=10000 + 604801):
            fresh_auth = "Bearer " + self.post("session", "test-A")[1]["token"]
            self.assertEqual(self.post("presence", fresh_auth)[0], 200)
        with closing(economy.open_db(self.db)) as db:
            remaining = dict(db.execute("SELECT request_id, created FROM edit_receipts WHERE xuid='123'"))
            self.assertNotIn("1" * 32, remaining)
            self.assertIn("2" * 32, remaining)
            self.assertEqual(db.execute("SELECT count(*) FROM booster_receipts WHERE xuid='123'").fetchone()[0], 0)

    def test_stripe_zero_balance_allowed_and_live_disables_sandbox(self):
        first = self.post("session", "test-A")[1]
        auth = "Bearer " + first["token"]
        # Spend all 200 Gold down to exact 0 Gold (game_tcg=200).
        status, spent = self.post(
            "edit", auth, revision=0, request_id="a" * 32,
            cart=[dict(kind="furn", key="game_tcg", qty=1)],
        )
        self.assertEqual((status, spent["gold"]), (200, 0))

        test_env = dict(
            PSBOX_STRIPE_TEST_KEY="sk_test_fixture",
            PSBOX_STRIPE_TEST_WEBHOOK_SECRET="whsec_test_fixture",
            PSBOX_STRIPE_TEST_RETURN_URL="https://example.com/test-return",
        )
        live_env = dict(
            PSBOX_STRIPE_LIVE_KEY="rk_live_fixture",
            PSBOX_STRIPE_LIVE_WEBHOOK_SECRET="whsec_live_fixture",
            PSBOX_STRIPE_LIVE_RETURN_URL="https://example.com/live-return",
        )
        with patch.dict(os.environ, **test_env), patch.object(
            economy, "create_stripe_checkout", return_value="https://checkout.stripe.com/test"
        ):
            self.assertEqual(self.post("stripe/test-checkout", auth, request_id="b" * 32, amountMinor=500)[0], 200)
            with closing(economy.open_db(self.db)) as db, db:
                db.execute("INSERT INTO ledger(xuid, ref, delta) VALUES('123', 'debt', -1)")
            self.assertEqual(self.post("stripe/test-checkout", auth, request_id="c" * 32, amountMinor=500)[0], 409)

        # When live Stripe credentials are configured, sandbox is disabled unless explicitly overridden.
        with patch.dict(os.environ, **test_env, **live_env):
            self.assertFalse(economy.stripe_test_enabled())
            status_resp = json.loads(economy.application(
                dict(PATH_INFO="/v1/stripe/status", REQUEST_METHOD="GET"), lambda *_: None
            )[0])
            self.assertTrue(status_resp["liveConfigured"])
            self.assertFalse(status_resp["sandboxEnabled"])
            self.assertEqual(self.post("stripe/test-checkout", auth, request_id="d" * 32, amountMinor=500)[0], 404)
            with patch.dict(os.environ, PSBOX_STRIPE_ALLOW_MIXED_MODES="1"):
                self.assertTrue(economy.stripe_test_enabled())

    def test_strict_avatar_unlocks_and_outfit_bundle_rules(self):
        first = self.post("session", "test-A")[1]
        auth = "Bearer " + first["token"]
        with closing(economy.open_db(self.db)) as db, db:
            db.execute("INSERT INTO ledger(xuid, ref, delta, created) VALUES('123', 'kofi:bonus', 4800, 100)")
        self.assertRaises(ValueError, economy.furniture_price, "table_neon@-")
        self.assertGreater(economy.furniture_price("table_neon@-:#06B6D4"), 0)

        def rgba(hex_str):
            r, g, b = int(hex_str[1:3], 16), int(hex_str[3:5], 16), int(hex_str[5:7], 16)
            return 0xFF000000 | (b << 16) | (g << 8) | r

        def base_avatar(**overrides):
            cfg = dict(economy.STARTER_AVATAR)
            cfg.update(overrides)
            return cfg

        # Reject free options in cart, qty != 1 on options, and buying outfit_color without owning the outfit.
        self.assertEqual(self.post("edit", auth, revision=0, request_id="1" * 32,
                                   cart=[dict(kind="hair", key="short", qty=1)])[0], 400)
        self.assertEqual(self.post("edit", auth, revision=0, request_id="2" * 32,
                                   cart=[dict(kind="outfit", key="hoodie", qty=1)])[0], 400)
        self.assertEqual(self.post("edit", auth, revision=0, request_id="3" * 32,
                                   cart=[dict(kind="hair", key="long", qty=2)])[0], 400)
        self.assertEqual(self.post("edit", auth, revision=0, request_id="4" * 32,
                                   cart=[dict(kind="outfit_color", key="cyber:#DC2626", qty=1)])[0], 400)
        self.assertEqual(self.post("edit", auth, revision=0, request_id="5" * 32,
                                   cart=[dict(kind="outfit_color", key="tee:#283246", qty=1)])[0], 400)

        # Reject equipping locked hair or locked outfit before purchasing.
        blue_rgba = rgba("#3B82F6")
        red_rgba = rgba("#DC2626")
        base_outfit_rgba = rgba("#283246")
        custom_rgba = rgba("#123456")
        self.assertEqual(self.post("edit", auth, revision=0, request_id="6" * 32,
                                   avatarConfig=base_avatar(hairStyle="long"))[0], 400)
        self.assertEqual(self.post("edit", auth, revision=0, request_id="7" * 32,
                                   avatarConfig=base_avatar(outfitStyle="tee", outfitColor=base_outfit_rgba))[0], 400)

        # Buy outfit:tee (200) + hair:long (100) -> unlocks tee with base color #283246 and long hair with #523322.
        status, bought_base = self.post(
            "edit", auth, revision=0, request_id="8" * 32,
            cart=[dict(kind="outfit", key="tee", qty=1),
                  dict(kind="hair", key="long", qty=1)],
            avatarConfig=base_avatar(hairStyle="long", outfitStyle="tee", outfitColor=base_outfit_rgba),
        )
        self.assertEqual((status, bought_base["gold"]), (200, 4700))
        rev = bought_base["revision"]
        # Duplicate outfit:tee purchase raises Conflict; unbought tee colors remain locked.
        self.assertEqual(self.post("edit", auth, revision=rev, request_id="9" * 32,
                                   cart=[dict(kind="outfit", key="tee", qty=1)])[0], 409)
        self.assertEqual(self.post("edit", auth, revision=rev, request_id="a" * 32,
                                   avatarConfig=base_avatar(hairStyle="long", outfitStyle="tee", outfitColor=blue_rgba))[0], 400)

        # Buy single preset color outfit_color:tee:#3B82F6 (100) -> equips blue, red/custom still locked.
        status, unlocked_one = self.post(
            "edit", auth, revision=rev, request_id="b" * 32,
            cart=[dict(kind="outfit_color", key="tee:#3B82F6", qty=1)],
            avatarConfig=base_avatar(hairStyle="long", outfitStyle="tee", outfitColor=blue_rgba),
        )
        self.assertEqual((status, unlocked_one["gold"]), (200, 4600))
        rev = unlocked_one["revision"]
        self.assertEqual(self.post("edit", auth, revision=rev, request_id="c" * 32,
                                   avatarConfig=base_avatar(hairStyle="long", outfitStyle="tee", outfitColor=red_rgba))[0], 400)
        self.assertEqual(self.post("edit", auth, revision=rev, request_id="d" * 32,
                                   avatarConfig=base_avatar(hairStyle="long", outfitStyle="tee", outfitColor=custom_rgba))[0], 400)

        # Buy premium outfit:cyber (500) + outfit_all:cyber (1000) in one cart (even with color_all before outfit!) -> 1500G.
        status, unlocked_cyber = self.post(
            "edit", auth, revision=rev, request_id="e" * 32,
            cart=[dict(kind="outfit_all", key="cyber", qty=1),
                  dict(kind="outfit", key="cyber", qty=1)],
            avatarConfig=base_avatar(hairStyle="long", outfitStyle="cyber", outfitColor=custom_rgba),
        )
        self.assertEqual((status, unlocked_cyber["gold"]), (200, 3100))
        rev = unlocked_cyber["revision"]
        # Redundant outfit_color after outfit_all raises 409 Conflict; same-cart outfit_color + outfit_all also 409.
        self.assertEqual(self.post(
            "edit", auth, revision=rev, request_id="f" * 32,
            cart=[dict(kind="outfit_color", key="cyber:#DC2626", qty=1)],
        )[0], 409)
        self.assertEqual(self.post(
            "edit", auth, revision=rev, request_id="01" * 16,
            cart=[dict(kind="outfit", key="kimono", qty=1),
                  dict(kind="outfit_color", key="kimono:#DC2626", qty=1),
                  dict(kind="outfit_all", key="kimono", qty=1)],
        )[0], 409)

    def test_placements_rotations_uses_closed_lamp_cycling_and_consumed(self):
        with closing(economy.open_db(self.db)) as db, db:
            pass
        first = self.post("session", "test-A")[1]
        auth = "Bearer " + first["token"]
        with closing(economy.open_db(self.db)) as db, db:
            db.execute("INSERT INTO ledger(xuid, ref, delta, created) VALUES('123', 'kofi:bonus', 2000, 100)")

        status, bought = self.post(
            "edit", auth, revision=0, request_id="1" * 32,
            cart=[dict(kind="furn", key="game_uno", qty=1),
                  dict(kind="furn", key="game_poker", qty=1),
                  dict(kind="furn", key="lamp_neon", qty=1),
                  dict(kind="furn", key="food_pizza", qty=2)],
        )
        self.assertEqual(status, 200)
        rev = bought["revision"]
        base_rows = [dict(r) for r in bought["placements"]]
        for r in base_rows:
            if r["item"] == "game_tcg":
                r["rot"] = 5
            elif r["item"] == "tv_wall":
                r["usesLeft"] = 1
            elif r["item"] == "window_city":
                r["closed"] = True

        # Place UNO (rot=4), lamp_neon cycled to preset #18E8FF, and 1 food_pizza (usesLeft=4).
        placed = base_rows + [
            dict(instance="uno1", item="game_uno", x=10, y=7, rot=4, surface="sofa"),
            dict(instance="lamp1", item="lamp_neon@#18E8FF", x=4, y=4, rot=0, surface=None),
            dict(instance="pizza1", item="food_pizza", x=10, y=2, rot=0, surface="tv_rack", usesLeft=4),
        ]
        status, saved = self.post("edit", auth, revision=rev, request_id="2" * 32, placements=placed)
        self.assertEqual(status, 200)
        self.assertEqual(saved["inventory"].get("lamp_neon@#18E8FF"), 1)
        self.assertNotIn("lamp_neon", saved["inventory"])
        rev = saved["revision"]

        # Cycle lamp_neon to another preset #FF2AB9, and reject unpurchased custom RGB #123456.
        bad_lamp = [dict(r, item="lamp_neon@#123456") if r["instance"] == "lamp1" else r for r in placed]
        self.assertEqual(self.post("edit", auth, revision=rev, request_id="3" * 32, placements=bad_lamp)[0], 400)
        cycled = [dict(r, item="lamp_neon@#FF2AB9") if r["instance"] == "lamp1" else r for r in placed]
        status, saved = self.post("edit", auth, revision=rev, request_id="4" * 32, placements=cycled)
        self.assertEqual((status, saved["inventory"].get("lamp_neon@#FF2AB9")), (200, 1))
        self.assertNotIn("lamp_neon@#18E8FF", saved["inventory"])
        rev = saved["revision"]

        # Validation bounds for rot, usesLeft, closed, and extra keys.
        bad_rot = [dict(r, rot=6) if r["item"] == "game_tcg" else r for r in cycled]
        self.assertEqual(self.post("edit", auth, revision=rev, request_id="5" * 32, placements=bad_rot)[0], 400)
        bad_uno_rot = [dict(r, rot=5) if r["instance"] == "uno1" else r for r in cycled]
        self.assertEqual(self.post("edit", auth, revision=rev, request_id="6" * 32, placements=bad_uno_rot)[0], 400)
        bad_uses = [dict(r, usesLeft=7) if r["instance"] == "pizza1" else r for r in cycled]
        self.assertEqual(self.post("edit", auth, revision=rev, request_id="7" * 32, placements=bad_uses)[0], 400)
        bad_closed = [dict(r, closed=1) if r["item"] == "window_city" else r for r in cycled]
        self.assertEqual(self.post("edit", auth, revision=rev, request_id="8" * 32, placements=bad_closed)[0], 400)
        bad_extra = [dict(r, bogus=True) if r["instance"] == "pizza1" else r for r in cycled]
        self.assertEqual(self.post("edit", auth, revision=rev, request_id="9" * 32, placements=bad_extra)[0], 400)

        # Consuming food_pizza: 1st consumes unplaced spare (2 -> 1); 2nd requires removing from placements (1 -> 0).
        self.assertEqual(self.post("edit", auth, revision=rev, request_id="a" * 32, consumed=["sofa"])[0], 400)
        status, after_one = self.post("edit", auth, revision=rev, request_id="b" * 32, consumed=["food_pizza"])
        self.assertEqual((status, after_one["inventory"]["food_pizza"]), (200, 1))
        rev = after_one["revision"]
        # Cannot consume the last copy while it is still placed on tv_rack.
        self.assertEqual(self.post("edit", auth, revision=rev, request_id="c" * 32, consumed=["food_pizza"])[0], 409)
        without_pizza = [r for r in cycled if r["instance"] != "pizza1"]
        status, after_two = self.post("edit", auth, revision=rev, request_id="d" * 32,
                                      consumed=["food_pizza"], placements=without_pizza)
        self.assertEqual(status, 200)
        self.assertNotIn("food_pizza", after_two["inventory"])

    def test_trophy_showcase_and_snapshot_transactions(self):
        with patch.object(economy, "time", return_value=1700000000):
            first = self.post("session", "test-A")[1]
        auth = "Bearer " + first["token"]
        self.assertEqual(first["transactions"], [{
            "date": "14/11 22:13",
            "description": "Pacote Inicial do Loft",
            "delta": 200,
        }])

        slot = dict(achievementId="ach_01", gameTitle="Halo Infinite",
                    achievementTitle="Lenda", tier="gold", artBg=0xFF112233, artAccent=0xFFFFCC00)
        with patch.object(economy, "time", return_value=1700000010):
            self.assertEqual(self.post("edit", auth, revision=0, request_id="1" * 32, trophyShowcase=[])[0], 400)
            self.assertEqual(self.post("edit", auth, revision=0, request_id="2" * 32, trophyShowcase=[slot] * 7)[0], 400)
            self.assertEqual(self.post("edit", auth, revision=0, request_id="3" * 32,
                                       trophyShowcase=[dict(slot, extra=1)])[0], 400)
            self.assertEqual(self.post("edit", auth, revision=0, request_id="4" * 32,
                                       trophyShowcase=[dict(slot, gameTitle="x" * 161)])[0], 400)

        with patch.object(economy, "time", return_value=1700000060):
            # Presence ticks must be excluded from snapshot["transactions"].
            self.post("presence", auth)
        with patch.object(economy, "time", return_value=1700000100):
            self.post("presence", auth)
            status, updated = self.post(
                "edit", auth, revision=0, request_id="5" * 32,
                cart=[dict(kind="furn", key="plant", qty=1)],
                trophyShowcase=[slot],
            )
        self.assertEqual(status, 200)
        self.assertEqual(updated["trophyShowcase"], [slot])
        self.assertEqual([tx["description"] for tx in updated["transactions"]], [
            "Pacote Inicial do Loft",
            "Compra na Loja do Loft",
        ])
        self.assertEqual(updated["transactions"][-1]["delta"], -150)

    def test_minigame_fresh_seed_type_safety_anti_bot_and_hourly_cap(self):
        first = self.post("session", "test-A")[1]
        auth = "Bearer " + first["token"]
        uno_win = [[index, 1] for index in (5, 5, -1, 2, -1, 1, 3, 0, -1,
                                            2, 2, -1, 0, 0, -1, 0, 0)]

        # Non-string / malformed match IDs return 400 (never 503).
        for bad_match in (123, ["a" * 32], None, "not-a-32-hex"):
            self.assertEqual(self.post("uno", auth, match=bad_match, moves=uno_win)[0], 400)

        # Anti-bot minimum duration rejects wins submitted too fast.
        with patch.dict(os.environ, PSBOX_MINIGAME_MIN_SECONDS="10"):
            with patch.object(economy, "time", return_value=1000), patch.object(
                economy.secrets, "randbelow", return_value=4
            ):
                status, started = self.post("uno", auth, start=True)
            self.assertEqual(status, 200)
            with patch.object(economy, "time", return_value=1005):
                self.assertEqual(self.post("uno", auth, match=started["unoMatch"], moves=uno_win)[0], 409)
            with patch.object(economy, "time", return_value=1010):
                status, won = self.post("uno", auth, match=started["unoMatch"], moves=uno_win)
                self.assertEqual((status, won["unoReward"]), (200, 2))

        # Rolling 1-hour 60 Gold cap across minigames (2 + 57 = 59 -> +1 capped, then 0).
        with closing(economy.open_db(self.db)) as db, db:
            db.execute("INSERT INTO ledger(xuid, ref, delta, created) VALUES('123', 'kart:prior', 57, 1020)")
        with patch.object(economy, "time", return_value=1200), patch.object(
            economy.secrets, "randbelow", return_value=4
        ):
            _, m1 = self.post("uno", auth, start=True)
            status, capped = self.post("uno", auth, match=m1["unoMatch"], moves=uno_win)
            self.assertEqual((status, capped["unoReward"], capped["minigameGoldToday"]), (200, 1, 60))
            _, m2 = self.post("uno", auth, start=True)
            status, zeroed = self.post("uno", auth, match=m2["unoMatch"], moves=uno_win)
            self.assertEqual((status, zeroed["unoReward"], zeroed["minigameGoldToday"]), (200, 0, 60))
        # Keep session alive via sliding TTL at t=3000, then after 1 hour passes from t=1010/1020, cap window rolls forward.
        with patch.object(economy, "time", return_value=3000):
            self.assertEqual(self.post("presence", auth)[0], 200)
        with patch.object(economy, "time", return_value=4900), patch.object(
            economy.secrets, "randbelow", return_value=4
        ):
            _, m3 = self.post("uno", auth, start=True)
            status, restored = self.post("uno", auth, match=m3["unoMatch"], moves=uno_win)
            self.assertEqual((status, restored["unoReward"], restored["minigameGoldToday"]), (200, 2, 62))

        # UTC daily 120 Gold cap across uno: + poker: + kart: + tcg: even when 1-hour window is clean!
        with closing(economy.open_db(self.db)) as db, db:
            db.execute("INSERT INTO ledger(xuid, ref, delta, created) VALUES('123', 'tcg:prior', 57, 10000)")
        for ping_t in (6600, 8400, 10200, 12000, 13800):
            with patch.object(economy, "time", return_value=ping_t):
                self.assertEqual(self.post("presence", auth)[0], 200)
        with patch.object(economy, "time", return_value=15000), patch.object(
            economy.secrets, "randbelow", return_value=4
        ):
            _, m4 = self.post("uno", auth, start=True)
            status, day_capped = self.post("uno", auth, match=m4["unoMatch"], moves=uno_win)
            self.assertEqual((status, day_capped["unoReward"], day_capped["minigameGoldToday"]), (200, 1, 120))
            _, m5 = self.post("uno", auth, start=True)
            status, day_zeroed = self.post("uno", auth, match=m5["unoMatch"], moves=uno_win)
            self.assertEqual((status, day_zeroed["unoReward"], day_zeroed["minigameGoldToday"]), (200, 0, 120))

        # Next UTC day (t=86500 >= 86400) resets minigameGoldToday and restores full rewards!
        with patch.object(economy, "time", return_value=86500), patch.object(
            economy.secrets, "randbelow", return_value=4
        ):
            auth = "Bearer " + self.post("session", "test-A")[1]["token"]
            _, m6 = self.post("uno", auth, start=True)
            status, next_day = self.post("uno", auth, match=m6["unoMatch"], moves=uno_win)
            self.assertEqual((status, next_day["unoReward"], next_day["minigameGoldToday"]), (200, 2, 2))

        if os.environ.get("PSBOX_LOFT_REPLAY_BINARY"):
            # Verify poker restart mints fresh seed, non-string match is 400, and replay runs outside write lock.
            with patch.object(economy, "time", return_value=86600):
                self.assertEqual(self.post("poker", auth, match=["bad"], moves=[[5, 0]])[0], 400)
                with patch.object(economy.secrets, "randbelow", side_effect=[10, 1]):
                    _, p1 = self.post("poker", auth, start=True)
                    _, p2 = self.post("poker", auth, start=True)
                self.assertNotEqual(p1["pokerMatch"], p2["pokerMatch"])
                self.assertEqual((p1["pokerSeed"], p2["pokerSeed"]), (11, 2))
                winning_poker = [[action, 0] for action in (5, -1, 5, -1, 5, -1, 5)]
                self.assertEqual(self.post("poker", auth, match=p1["pokerMatch"], moves=winning_poker)[0], 409)

            concurrent_write_ok = []
            real_run = economy.subprocess.run

            def check_unlocked(*args, **kwargs):
                # Prove no SQLite write lock is held while C++ replay subprocess runs!
                with closing(sqlite3.connect(self.db, timeout=0.2)) as writer:
                    writer.execute("BEGIN IMMEDIATE")
                    writer.rollback()
                concurrent_write_ok.append(True)
                return real_run(*args, **kwargs)

            with patch.object(economy, "time", return_value=87000), patch.object(
                economy.secrets, "randbelow", return_value=1
            ):
                _, p3 = self.post("poker", auth, start=True)
                with patch.object(economy.subprocess, "run", side_effect=check_unlocked):
                    status, settled = self.post("poker", auth, match=p3["pokerMatch"], moves=winning_poker)
            self.assertEqual((status, settled["pokerReward"], concurrent_write_ok), (200, 3, [True]))

            # Verify fallback temp-copy works when replay binary is readable (0400) without X_OK.
            ro_bin = Path(self.temp.name) / "replay_ro"
            ro_bin.write_bytes(Path(os.environ["PSBOX_LOFT_REPLAY_BINARY"]).read_bytes())
            ro_bin.chmod(0o400)
            with patch.dict(os.environ, PSBOX_LOFT_REPLAY_BINARY=str(ro_bin)), patch.object(
                economy, "time", return_value=87100
            ), patch.object(economy.secrets, "randbelow", return_value=1):
                _, p4 = self.post("poker", auth, start=True)
                status, fallback_settled = self.post("poker", auth, match=p4["pokerMatch"], moves=winning_poker)
            self.assertEqual((status, fallback_settled["pokerReward"]), (200, 3))

    def test_backup_verify_counts_and_pruning(self):
        import importlib.util
        spec = importlib.util.spec_from_file_location(
            "backup_verify", Path(__file__).with_name("truenas") / "backup-verify.py"
        )
        backup_verify = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(backup_verify)

        self.post("session", "test-A")
        backups_dir = Path(self.temp.name) / "backups"
        created = []
        for _ in range(4):
            target, counts = backup_verify.run_backup(self.db, backups_dir, keep=2)
            created.append(target)
        self.assertIn("inventory", counts)
        self.assertIn("stripe_live_orders", counts)
        self.assertEqual(counts["accounts"], 1)
        self.assertEqual(counts["inventory"], 7)
        remaining = sorted(backups_dir.glob("economy-*.sqlite"))
        self.assertEqual(remaining, sorted(created)[-2:])

    def test_starter_furniture_unsellable_and_resale_25pct_anti_arbitrage(self):
        first = self.post("session", "test-A")[1]
        auth = "Bearer " + first["token"]
        with closing(economy.open_db(self.db)) as db, db:
            db.execute("INSERT INTO ledger(xuid, ref, delta, created) VALUES('123', 'kofi:bonus', 2800, 100)")

        req = 0

        def edit(rev, **payload):
            nonlocal req
            req += 1
            return self.post("edit", auth, revision=rev, request_id=f"{req:032x}", **payload)

        # Pick up all 7 starter items from the floor; every single one must STILL be unsellable (409 Conflict).
        status, emptied = edit(0, placements=[])
        self.assertEqual(status, 200)
        rev = emptied["revision"]
        for starter_id in economy.STARTER_FURNITURE:
            self.assertEqual(edit(rev, sale={"kind": "furn", "key": starter_id})[0], 409)

        # Put starter chair_cafe back on the floor, buy a 2nd chair_cafe (220G), and sell the extra copy while 1st stays placed.
        placed_chair = [dict(instance="chair_cafe", item="chair_cafe", x=18, y=7, rot=1, surface=None)]
        status, with_extra = edit(
            rev,
            placements=placed_chair,
            cart=[dict(kind="furn", key="chair_cafe", qty=1)],
        )
        self.assertEqual((status, with_extra["gold"], with_extra["inventory"]["chair_cafe"]), (200, 2780, 2))
        rev = with_extra["revision"]
        status, sold_extra = edit(rev, sale={"kind": "furn", "key": "chair_cafe"})
        self.assertEqual((status, sold_extra["saleGold"], sold_extra["gold"]), (200, 55, 2835))
        rev = sold_extra["revision"]
        self.assertEqual(edit(rev, sale={"kind": "furn", "key": "chair_cafe"})[0], 409)

        # Buy colored sofa@#DC2626 (600G), place it on the floor, sell plain sofa (150G), then verify sofa@#DC2626 is locked as the remaining 1 sofa.
        status, bought_sofa = edit(
            rev,
            placements=[dict(instance="sofa_red", item="sofa@#DC2626", x=10, y=7, rot=0, surface=None)],
            cart=[dict(kind="furn", key="sofa@#DC2626", qty=1)],
        )
        self.assertEqual((status, bought_sofa["gold"]), (200, 2235))
        rev = bought_sofa["revision"]
        status, sold_plain_sofa = edit(rev, sale={"kind": "furn", "key": "sofa"})
        self.assertEqual((status, sold_plain_sofa["saleGold"], sold_plain_sofa["gold"]), (200, 150, 2385))
        rev = sold_plain_sofa["revision"]
        status, unplaced_red_sofa = edit(rev, placements=[])
        self.assertEqual(status, 200)
        rev = unplaced_red_sofa["revision"]
        self.assertEqual(edit(rev, sale={"kind": "furn", "key": "sofa@#DC2626"})[0], 409)

        # Custom HSL furniture charges +50% surcharge (150 + 75 = 225G), but resale pays 25% of BASE price (37G, no HSL refund).
        status, hsl_plant = edit(rev, cart=[dict(kind="furn", key="plant@#123456", qty=1)])
        self.assertEqual((status, hsl_plant["gold"], hsl_plant["paid_prices"]["plant@#123456"]), (200, 2160, 150))
        rev = hsl_plant["revision"]
        status, sold_hsl = edit(rev, sale={"kind": "furn", "key": "plant@#123456"})
        self.assertEqual((status, sold_hsl["saleGold"], sold_hsl["gold"]), (200, 37, 2197))
        rev = sold_hsl["revision"]

        # Historical paid_prices anti-arbitrage: buying at 80G then later at 150G keeps min=80G and caps resale at 80 // 4 = 20G.
        with patch.dict(economy.CATALOG["prices"], {"plant": 80}):
            status, cheap = edit(rev, cart=[dict(kind="furn", key="plant", qty=1)])
            self.assertEqual((status, cheap["gold"], cheap["paid_prices"]["plant"]), (200, 2117, 80))
            rev = cheap["revision"]
        status, pricier = edit(rev, cart=[dict(kind="furn", key="plant", qty=1)])
        self.assertEqual((status, pricier["gold"], pricier["paid_prices"]["plant"]), (200, 1967, 80))
        rev = pricier["revision"]
        status, capped_sale = edit(rev, sale={"kind": "furn", "key": "plant"})
        self.assertEqual((status, capped_sale["saleGold"], capped_sale["gold"]), (200, 20, 1987))

    def test_design_styles_surface_colors_and_surface_all_bundles(self):
        first = self.post("session", "test-A")[1]
        auth = "Bearer " + first["token"]
        with closing(economy.open_db(self.db)) as db, db:
            db.execute("INSERT INTO ledger(xuid, ref, delta, created) VALUES('123', 'kofi:bonus', 3800, 100)")

        def rgba(hex_str):
            r, g, b = int(hex_str[1:3], 16), int(hex_str[3:5], 16), int(hex_str[5:7], 16)
            return 0xFF000000 | (b << 16) | (g << 8) | r

        req = 0

        def edit(rev, **payload):
            nonlocal req
            req += 1
            return self.post("edit", auth, revision=rev, request_id=f"{req:032x}", **payload)

        # When windowDecor == "none", any curtainColor (including custom HSL) is accepted at 0G.
        custom_hsl = rgba("#123456")
        red = rgba("#DC2626")
        blue_win_default = rgba("#3B82F6")
        status, free_none = edit(0, style=dict(economy.STARTER_STYLE, curtainColor=custom_hsl))
        self.assertEqual((status, free_none["gold"]), (200, 4000))
        rev = free_none["revision"]

        # Reject unowned patterns and unowned floor/wall colors.
        self.assertEqual(edit(rev, style=dict(economy.STARTER_STYLE, floorPattern="tatami"))[0], 400)
        self.assertEqual(edit(rev, style=dict(economy.STARTER_STYLE, wallPattern="cyberGrid"))[0], 400)
        self.assertEqual(edit(rev, style=dict(economy.STARTER_STYLE, windowDecor="curtains"))[0], 400)
        self.assertEqual(edit(rev, style=dict(economy.STARTER_STYLE, floorColor=red))[0], 400)
        self.assertEqual(edit(rev, style=dict(economy.STARTER_STYLE, wallColor=red))[0], 400)

        # Reject buying default free surface colors in cart.
        self.assertEqual(edit(rev, cart=[dict(kind="surface_color", key="floor:#6B4730", qty=1)])[0], 400)
        self.assertEqual(edit(rev, cart=[dict(kind="surface_color", key="wall:#283246", qty=1)])[0], 400)
        self.assertEqual(edit(rev, cart=[dict(kind="surface_color", key="winDecor:#3B82F6", qty=1)])[0], 400)

        # Anti-smuggling: switching windowDecor from "none" to "curtains" cannot keep unowned custom curtainColor=#123456!
        self.assertEqual(edit(
            rev,
            cart=[dict(kind="winDecor", key="curtains", qty=1)],
            style=dict(economy.STARTER_STYLE, windowDecor="curtains", curtainColor=custom_hsl),
        )[0], 400)

        # Multi-item Design cart: floor:herringbone (200) + surface_color:floor:#DC2626 (100) + winDecor:curtains (200) = 500G.
        status, designed = edit(
            rev,
            cart=[dict(kind="floor", key="herringbone", qty=1),
                  dict(kind="surface_color", key="floor:#DC2626", qty=1),
                  dict(kind="winDecor", key="curtains", qty=1)],
            style=dict(economy.STARTER_STYLE, floorPattern="herringbone", floorColor=red,
                       windowDecor="curtains", curtainColor=blue_win_default),
        )
        self.assertEqual((status, designed["gold"]), (200, 3500))
        rev = designed["revision"]
        self.assertEqual(edit(rev, style=dict(designed["style"], floorColor=custom_hsl))[0], 400)

        # Buy surface_all:floor (1000G) -> unlocks custom HSL on floor and blocks redundant surface_color:floor:*.
        status, floor_all = edit(
            rev,
            cart=[dict(kind="surface_all", key="floor", qty=1)],
            style=dict(designed["style"], floorColor=custom_hsl),
        )
        self.assertEqual((status, floor_all["gold"]), (200, 2500))
        rev = floor_all["revision"]
        self.assertEqual(edit(rev, cart=[dict(kind="surface_color", key="floor:#3B82F6", qty=1)])[0], 409)
        self.assertEqual(edit(rev, cart=[dict(kind="surface_color", key="wall:#DC2626", qty=1),
                                         dict(kind="surface_all", key="wall", qty=1)])[0], 409)

    def test_avatar_hair_shared_colors_pants_shoes_accessories_and_emotes(self):
        first = self.post("session", "test-A")[1]
        auth = "Bearer " + first["token"]
        with closing(economy.open_db(self.db)) as db, db:
            db.execute("INSERT INTO ledger(xuid, ref, delta, created) VALUES('123', 'kofi:bonus', 5800, 100)")

        def rgba(hex_str):
            r, g, b = int(hex_str[1:3], 16), int(hex_str[3:5], 16), int(hex_str[5:7], 16)
            return 0xFF000000 | (b << 16) | (g << 8) | r

        req = 0

        def edit(rev, **payload):
            nonlocal req
            req += 1
            return self.post("edit", auth, revision=rev, request_id=f"{req:032x}", **payload)

        pink_hair = rgba("#EC4899")
        dark_hair = rgba("#241914")
        custom_hsl = rgba("#123456")
        red = rgba("#DC2626")

        # Free hair ("short", "bob") allows arbitrary HSL hairColor, skinColor, and eyeColor at 0G.
        status, free_cfg = edit(0, avatarConfig=dict(
            economy.STARTER_AVATAR,
            hairStyle="bob", hairColor=custom_hsl, skinColor=custom_hsl, eyeColor=custom_hsl,
            pantsStyle="jeans", pantsColor=custom_hsl, outfitStyle="none", outfitColor=custom_hsl,
        ))
        self.assertEqual((status, free_cfg["gold"]), (200, 6000))
        rev = free_cfg["revision"]

        # Reject buying free base hair colors; reject unowned hair_color on paid cut; anti-smuggling from bob -> spiky!
        self.assertEqual(edit(rev, cart=[dict(kind="hair_color", key="#523322", qty=1)])[0], 400)
        self.assertEqual(edit(rev, cart=[dict(kind="hair_color", key="#241914", qty=1)])[0], 400)
        self.assertEqual(edit(
            rev,
            cart=[dict(kind="hair", key="spiky", qty=1)],
            avatarConfig=dict(free_cfg["avatarConfig"], hairStyle="spiky", hairColor=custom_hsl),
        )[0], 400)

        # Buy hair:spiky (100) + hair:ponytail (100) + hair_color:#EC4899 (100) + eye:determined (100) = 400G.
        # Verify #241914 base color and #EC4899 shared color work on BOTH spiky and ponytail without paying twice!
        status, shared_hair = edit(
            rev,
            cart=[dict(kind="hair", key="spiky", qty=1),
                  dict(kind="hair", key="ponytail", qty=1),
                  dict(kind="hair_color", key="#EC4899", qty=1),
                  dict(kind="eye", key="determined", qty=1)],
            avatarConfig=dict(economy.STARTER_AVATAR, hairStyle="spiky", hairColor=pink_hair,
                              eyeStyle="determined", eyeColor=custom_hsl),
        )
        self.assertEqual((status, shared_hair["gold"]), (200, 5600))
        rev = shared_hair["revision"]
        status, switched_cut = edit(
            rev,
            avatarConfig=dict(shared_hair["avatarConfig"], hairStyle="ponytail", hairColor=pink_hair),
        )
        self.assertEqual((status, switched_cut["gold"]), (200, 5600))
        rev = switched_cut["revision"]
        status, base_dark_cut = edit(
            rev,
            avatarConfig=dict(shared_hair["avatarConfig"], hairStyle="ponytail", hairColor=dark_hair),
        )
        self.assertEqual(status, 200)
        rev = base_dark_cut["revision"]

        # Buy hair_all:all (1000) -> unlocks custom HSL hair on paid cuts and blocks redundant hair_color.
        status, all_hair = edit(
            rev,
            cart=[dict(kind="hair_all", key="all", qty=1)],
            avatarConfig=dict(shared_hair["avatarConfig"], hairStyle="ponytail", hairColor=custom_hsl),
        )
        self.assertEqual((status, all_hair["gold"]), (200, 4600))
        rev = all_hair["revision"]
        self.assertEqual(edit(rev, cart=[dict(kind="hair_color", key="#2563EB", qty=1)])[0], 409)

        # Pants (100), Shoe (100), Accessory (200), + colors (100 each), + Emotes (cool=150, dance=300) = 1150G.
        status, full_kit = edit(
            rev,
            cart=[
                dict(kind="pants", key="skirt", qty=1),
                dict(kind="pants_color", key="skirt:#DC2626", qty=1),
                dict(kind="shoe", key="sneakers", qty=1),
                dict(kind="shoe_color", key="sneakers:#DC2626", qty=1),
                dict(kind="accessory", key="headset", qty=1),
                dict(kind="accessory_color", key="headset:#DC2626", qty=1),
                dict(kind="emote", key="cool", qty=1),
                dict(kind="emote", key="dance", qty=1),
            ],
            avatarConfig=dict(
                all_hair["avatarConfig"],
                pantsStyle="skirt", pantsColor=red,
                shoeStyle="sneakers", shoeColor=red,
                accessoryStyle="headset", accessoryColor=red,
            ),
        )
        self.assertEqual((status, full_kit["gold"]), (200, 3450))
        rev = full_kit["revision"]
        self.assertEqual(edit(rev, avatarConfig=dict(full_kit["avatarConfig"], shoeColor=custom_hsl))[0], 400)
        status, shoe_hsl = edit(
            rev,
            cart=[dict(kind="shoe_all", key="sneakers", qty=1)],
            avatarConfig=dict(full_kit["avatarConfig"], shoeColor=custom_hsl),
        )
        self.assertEqual((status, shoe_hsl["gold"]), (200, 2450))

    def test_legacy_account_grandfathering_style_avatar_and_outfits(self):
        first = self.post("session", "test-A")[1]
        auth = "Bearer " + first["token"]

        def rgba(hex_str):
            r, g, b = int(hex_str[1:3], 16), int(hex_str[3:5], 16), int(hex_str[5:7], 16)
            return 0xFF000000 | (b << 16) | (g << 8) | r

        legacy_style = dict(
            floorPattern="herringbone", floorColor=rgba("#6B4730"),
            wallPattern="brick", wallColor=rgba("#E2E8F0"),
            windowDecor="curtains", curtainColor=rgba("#283246"),
            roomLightOn=False,
        )
        legacy_avatar = dict(
            economy.STARTER_AVATAR,
            hairStyle="spiky", hairColor=rgba("#EC4899"),
            shoeStyle="sneakers", shoeColor=rgba("#3B82F6"),
            accessoryStyle="headset", accessoryColor=rgba("#06B6D4"),
        )
        with closing(economy.open_db(self.db)) as db, db:
            row = db.execute("SELECT state FROM room_edits WHERE xuid='123'").fetchone()
            state = json.loads(row[0])
            state["style"] = legacy_style
            state["avatarConfig"] = legacy_avatar
            state["unlocks"] = ["outfit_color:tee:#3B82F6"]
            db.execute("UPDATE room_edits SET state=? WHERE xuid='123'", (json.dumps(state),))

        # Editing roomLightOn or mouthStyle while keeping grandfathered style/avatar fields unchanged succeeds!
        updated_style = dict(legacy_style, roomLightOn=True)
        updated_avatar = dict(legacy_avatar, mouthStyle="happy", outfitStyle="tee", outfitColor=rgba("#3B82F6"))
        status, saved = self.post(
            "edit", auth, revision=0, request_id="1" * 32,
            style=updated_style, avatarConfig=updated_avatar,
        )
        self.assertEqual(status, 200)
        rev = saved["revision"]

        # Legacy outfit_color:tee:#3B82F6 blocks duplicate outfit:tee (409) and allows buying another tee color for 100G.
        self.assertEqual(self.post("edit", auth, revision=rev, request_id="2" * 32,
                                   cart=[dict(kind="outfit", key="tee", qty=1)])[0], 409)
        status, extra_tee_color = self.post(
            "edit", auth, revision=rev, request_id="3" * 32,
            cart=[dict(kind="outfit_color", key="tee:#DC2626", qty=1)],
            avatarConfig=dict(updated_avatar, outfitColor=rgba("#DC2626")),
        )
        self.assertEqual((status, extra_tee_color["gold"]), (200, 100))
        rev = extra_tee_color["revision"]

        # Switching to a DIFFERENT paid shoe ("boots") or new paid curtain ("blinds") still requires unlocking it!
        self.assertEqual(self.post("edit", auth, revision=rev, request_id="4" * 32,
                                   avatarConfig=dict(updated_avatar, shoeStyle="boots"))[0], 400)
        self.assertEqual(self.post("edit", auth, revision=rev, request_id="5" * 32,
                                   style=dict(updated_style, windowDecor="blinds"))[0], 400)

    def test_passive_gold_1_to_5_and_daily_100_cap_and_active_isolation(self):
        import admin

        t = 1000
        with patch.object(economy, "time", return_value=t):
            session = self.post("session", "test-A")[1]
        auth = "Bearer " + session["token"]
        self.assertEqual((session["gold"], session["passiveGoldToday"], session["passiveDailyCap"], session["passiveSecondsPerGold"]),
                         (200, 0, 100, 300))

        def advance_presence(total_seconds):
            nonlocal t
            state = None
            left = total_seconds
            while left > 0:
                step = min(60, left)
                t += step
                left -= step
                with patch.object(economy, "time", return_value=t):
                    status, state = self.post("presence", auth)
                    self.assertEqual(status, 200)
            return state

        def remainder_in_db():
            with closing(sqlite3.connect(self.db)) as db:
                return db.execute("SELECT remainder FROM accounts WHERE xuid='123'").fetchone()[0]

        # 1:5 conversion: 299s = 0g (remainder 299); +1s = 1g (remainder 0); 1500s total = 5g (remainder 0).
        s299 = advance_presence(299)
        self.assertEqual((s299["gold"], s299["passiveGoldToday"], remainder_in_db()), (200, 0, 299))
        s300 = advance_presence(1)
        self.assertEqual((s300["gold"], s300["passiveGoldToday"], remainder_in_db()), (201, 1, 0))
        s1500 = advance_presence(1200)
        self.assertEqual((s1500["gold"], s1500["passiveGoldToday"], remainder_in_db()), (205, 5, 0))

        # Advance to 99 passive Gold today with 290s remainder (needs 94 * 300 + 290 = 28,490s).
        s99 = advance_presence(94 * 300 + 290)
        self.assertEqual((s99["gold"], s99["passiveGoldToday"], remainder_in_db()), (299, 99, 290))

        # +50s (340s >= 300s) hits the 100th passive Gold of the UTC day and zeroes the 40s excess remainder!
        s100 = advance_presence(50)
        self.assertEqual((s100["gold"], s100["passiveGoldToday"], remainder_in_db()), (300, 100, 0))

        # Further presence on the same UTC day (1800s = 30 min) grants 0 Gold and keeps remainder locked at 0.
        capped = advance_presence(1800)
        self.assertEqual((capped["gold"], capped["passiveGoldToday"], remainder_in_db()), (300, 100, 0))

        # Active Gold rewards (UNO win, furniture sale, admin grant) are neither blocked nor counted in passiveGoldToday.
        uno_win = [[index, 1] for index in (5, 5, -1, 2, -1, 1, 3, 0, -1,
                                            2, 2, -1, 0, 0, -1, 0, 0)]
        with patch.object(economy, "time", return_value=t), patch.object(economy.secrets, "randbelow", return_value=4):
            _, started = self.post("uno", auth, start=True)
            status, won = self.post("uno", auth, match=started["unoMatch"], moves=uno_win)
        self.assertEqual((status, won["unoReward"], won["gold"], won["passiveGoldToday"]), (200, 2, 302, 100))

        with patch.object(economy, "time", return_value=t):
            status, bought = self.post("edit", auth, revision=won["revision"], request_id="1" * 32,
                                       cart=[dict(kind="furn", key="plant", qty=1)])
            self.assertEqual((status, bought["gold"]), (200, 152))
            status, sold = self.post("edit", auth, revision=bought["revision"], request_id="2" * 32,
                                     sale=dict(kind="furn", key="plant"))
            self.assertEqual((status, sold["saleGold"], sold["gold"], sold["passiveGoldToday"]), (200, 37, 189, 100))

        with closing(economy.open_db(self.db)) as db:
            admin.grant(db, "123", "a" * 32, "", 150, "Support bonus", t)
        with patch.object(economy, "time", return_value=t):
            after_grant = self.post("presence", auth)[1]
        self.assertEqual((after_grant["gold"], after_grant["passiveGoldToday"], remainder_in_db()), (339, 100, 0))

        # Jump near UTC midnight on Day 0 (86380), confirm session presence, then cross into Day 1 (86430):
        # Only post-midnight 30s on Day 1 may enter remainder (pre-midnight 20s on capped Day 0 is discarded).
        t = 86380
        with patch.object(economy, "time", return_value=t):
            fresh = self.post("session", "test-A")[1]
        auth = "Bearer " + fresh["token"]
        self.assertEqual((fresh["gold"], fresh["passiveGoldToday"], remainder_in_db()), (339, 100, 0))

        t = 86430
        with patch.object(economy, "time", return_value=t):
            day2_first = self.post("presence", auth)[1]
        self.assertEqual((day2_first["gold"], day2_first["passiveGoldToday"], remainder_in_db()), (339, 0, 30))

        # +269s on Day 1 -> 299s remainder (0g); +1s -> +1g on Day 1!
        day2_299 = advance_presence(269)
        self.assertEqual((day2_299["gold"], day2_299["passiveGoldToday"], remainder_in_db()), (339, 0, 299))
        day2_300 = advance_presence(1)
        self.assertEqual((day2_300["gold"], day2_300["passiveGoldToday"], remainder_in_db()), (340, 1, 0))

    def test_lightweight_container_optimizations(self):
        # /healthz responds without auth or JSON body for both GET and HEAD.
        for method, expected in (("GET", b"ok"), ("HEAD", b"")):
            meta = []
            body = b"".join(economy.application(
                {"PATH_INFO": "/healthz", "REQUEST_METHOD": method},
                lambda status, headers: meta.append((status, dict(headers))),
            ))
            self.assertEqual((meta[0][0], meta[0][1].get("Cache-Control"), body), ("200 OK", "no-store", expected))

        # SQLite connection PRAGMAs tuned for low NAS RAM/IOPS.
        with closing(economy.open_db(self.db)) as db:
            self.assertEqual(db.execute("PRAGMA journal_mode").fetchone()[0].lower(), "wal")
            self.assertEqual(db.execute("PRAGMA synchronous").fetchone()[0], 1)
            self.assertEqual(db.execute("PRAGMA temp_store").fetchone()[0], 2)
            self.assertEqual(db.execute("PRAGMA cache_size").fetchone()[0], -4000)
            self.assertEqual(db.execute("PRAGMA wal_autocheckpoint").fetchone()[0], 1000)

        # Session expiry write throttling + strict expiry enforcement before GC.
        economy._GC_LAST_RUN.clear()
        with patch.object(economy, "time", return_value=1000):
            session = self.post("session", "test-A")[1]
        token = session["token"]
        auth = "Bearer " + token
        token_digest = economy.digest(token)

        def session_expires():
            with closing(sqlite3.connect(self.db)) as db:
                row = db.execute("SELECT expires FROM sessions WHERE digest=?", (token_digest,)).fetchone()
                return row[0] if row else None

        self.assertEqual(session_expires(), 4600)
        with patch.object(economy, "time", return_value=1020):
            self.assertEqual(self.post("presence", auth)[0], 200)
        self.assertEqual(session_expires(), 4600)
        with patch.object(economy, "time", return_value=1060):
            self.assertEqual(self.post("presence", auth)[0], 200)
        self.assertEqual(session_expires(), 4660)
        with patch.object(economy, "time", return_value=4660):
            self.assertEqual(self.post("presence", auth)[0], 401)

        # Throttled match/receipt GC preserves immediate own-match replacement and real expiration.
        with patch.object(economy, "time", return_value=605000):
            fresh_auth = "Bearer " + self.post("session", "test-A")[1]["token"]
            m1 = self.post("uno", fresh_auth, start=True)[1]["unoMatch"]
        with closing(economy.open_db(self.db)) as db, db:
            economy.provision(db, "999", 605000)
            db.execute("INSERT INTO uno_matches(xuid, id, seed, expires, finished, started) VALUES('999','other_exp',7,605005,0,605000)")
            db.execute("INSERT INTO edit_receipts(xuid, request_id, digest, created) VALUES('123','old_rcpt','d',100)")

        with patch.object(economy, "time", return_value=605010):
            m2 = self.post("uno", fresh_auth, start=True)[1]["unoMatch"]
        self.assertNotEqual(m1, m2)
        with closing(economy.open_db(self.db)) as db:
            # Own unfinished m1 replaced immediately; other user's expired match waits for GC window.
            ids = {r[0] for r in db.execute("SELECT id FROM uno_matches").fetchall()}
            self.assertEqual(ids, {m2, "other_exp"})
            with db:
                economy.prune_old_receipts(db, 605010)
            self.assertEqual(db.execute("SELECT COUNT(*) FROM edit_receipts WHERE request_id='old_rcpt'").fetchone()[0], 1)
            with db:
                economy.prune_old_receipts(db, 605010, force=True)
            self.assertEqual(db.execute("SELECT COUNT(*) FROM edit_receipts WHERE request_id='old_rcpt'").fetchone()[0], 0)

        with patch.object(economy, "time", return_value=605305):
            m3 = self.post("uno", fresh_auth, start=True)[1]["unoMatch"]
        with closing(economy.open_db(self.db)) as db:
            ids = {r[0] for r in db.execute("SELECT id FROM uno_matches").fetchall()}
            self.assertEqual(ids, {m3})

        old_locks = (economy._INIT_LOCK, economy._GC_LOCK, economy.XBOX_SEMAPHORE, economy.REPLAY_SEMAPHORE)
        economy._reset_locks_after_fork()
        for prev, curr in zip(old_locks, (economy._INIT_LOCK, economy._GC_LOCK, economy.XBOX_SEMAPHORE, economy.REPLAY_SEMAPHORE)):
            self.assertIsNot(prev, curr)

    def test_presence_platform_subscription_streaming_and_legacy_compat(self):
        # Verify idempotent ALTER TABLE migration on a pre-v1.9.2 admin_presence schema.
        with tempfile.TemporaryDirectory() as tmp:
            legacy_db = os.path.join(tmp, "legacy.sqlite")
            with closing(sqlite3.connect(legacy_db)) as raw_db, raw_db:
                raw_db.executescript("""
                    CREATE TABLE accounts (xuid TEXT PRIMARY KEY, last_seen INTEGER NOT NULL, remainder INTEGER NOT NULL DEFAULT 0);
                    CREATE TABLE admin_presence (
                        xuid TEXT PRIMARY KEY REFERENCES accounts, gamertag TEXT,
                        last_seen INTEGER NOT NULL DEFAULT 0, seconds INTEGER NOT NULL DEFAULT 0,
                        activity TEXT, activity_since INTEGER, match_id TEXT,
                        chilling_seconds INTEGER NOT NULL DEFAULT 0,
                        uno_seconds INTEGER NOT NULL DEFAULT 0, poker_seconds INTEGER NOT NULL DEFAULT 0,
                        kart_seconds INTEGER NOT NULL DEFAULT 0, tcg_seconds INTEGER NOT NULL DEFAULT 0
                    );
                """)
            with closing(economy.open_db(legacy_db)) as migrated:
                cols = {row[1] for row in migrated.execute("PRAGMA table_info(admin_presence)")}
                self.assertTrue({"platform", "subscription", "stream_game", "streaming_seconds"}.issubset(cols))
                economy.init_db(migrated)  # Idempotent second run

        # /v1/session records initial platform + subscription; /v1/presence accumulates streaming_seconds + passive Gold.
        with patch.object(economy, "time", return_value=1000):
            _, s1 = self.post("session", "test-A", platform="PlayStation 5", subscription="Ultimate")
        auth = "Bearer " + s1["token"]

        def row_123():
            with closing(sqlite3.connect(self.db)) as db:
                db.row_factory = sqlite3.Row
                return dict(db.execute("SELECT * FROM admin_presence WHERE xuid='123'").fetchone())

        self.assertEqual((row_123()["platform"], row_123()["subscription"], row_123()["stream_game"]),
                         ("PS5", "ultimate", None))

        # Stream Fortnite for 5 intervals of 60s (= 300s -> +1 passive Gold, 300 streaming_seconds, 0 chilling_seconds).
        long_title = "  Fortnite\n\tCapítulo 6 — " + ("Épico " * 20)
        for tick in (1060, 1120, 1180, 1240, 1300):
            with patch.object(economy, "time", return_value=tick):
                code, state = self.post("presence", auth, platform="PS5", subscription="Ultimate",
                                        activity="streaming", streamGame=long_title)
                self.assertEqual(code, 200)
        self.assertEqual((state["gold"], state["passiveGoldToday"]), (201, 1))
        r = row_123()
        self.assertEqual((r["platform"], r["subscription"], r["activity"], r["streaming_seconds"], r["chilling_seconds"]),
                         ("PS5", "ultimate", "streaming", 300, 0))
        self.assertTrue(r["stream_game"].startswith("Fortnite Capítulo 6 — Épico"))
        self.assertLessEqual(len(r["stream_game"]), 80)

        # Legacy v1.9.1 heartbeat ({}) preserves last known platform & subscription, clears streaming & stream_game,
        # and counts non-streaming time under chilling_seconds.
        with patch.object(economy, "time", return_value=1340):
            self.assertEqual(self.post("presence", auth)[0], 200)
        r2 = row_123()
        self.assertEqual((r2["platform"], r2["subscription"], r2["activity"], r2["stream_game"],
                          r2["streaming_seconds"], r2["chilling_seconds"]),
                         ("PS5", "ultimate", None, None, 300, 40))

        # Same-second transition into Remote Play updates metadata immediately without double-counting time or Gold.
        with patch.object(economy, "time", return_value=1340):
            _, same_sec = self.post("presence", auth, platform="Steam Deck", subscription="free",
                                    activity="streaming", streamGame="Remote Play")
        self.assertEqual((same_sec["gold"], same_sec["passiveGoldToday"]), (201, 1))
        r3 = row_123()
        self.assertEqual((r3["platform"], r3["subscription"], r3["activity"], r3["stream_game"],
                          r3["seconds"], r3["streaming_seconds"]),
                         ("Steam Deck", "free", "streaming", "Remote Play", 340, 300))

        # Unknown/invalid platform or subscription values are ignored safely without wiping valid stored values.
        with patch.object(economy, "time", return_value=1360):
            self.assertEqual(self.post("presence", auth, platform="ToasterOS", subscription="invalid_tier")[0], 200)
        r4 = row_123()
        self.assertEqual((r4["platform"], r4["subscription"], r4["activity"], r4["stream_game"]),
                         ("Steam Deck", "free", None, None))

    def test_minigame_match_duration_telemetry_clamping_and_gc_survival(self):
        with patch.dict(os.environ, {"PSBOX_MINIGAME_MIN_SECONDS": ""}):
            with patch.object(economy, "time", return_value=1000):
                sess = self.post("session", "test-A")[1]
            auth = "Bearer " + sess["token"]
            deck_cards = []
            for card_id, qty in sorted(sess["decks"][0]["cards"].items()):
                deck_cards.extend([card_id] * qty)

            def post_at(endpoint, when, **body):
                with patch.object(economy, "time", return_value=when):
                    return self.post(endpoint, auth, **body)

            # 1) UNO Match 1: started=1010, finished=1300 (wall=290s), active client durationSeconds=90s -> records 90s win (+2 Gold).
            m_uno1 = post_at("uno", 1010, start=True)[1]["unoMatch"]
            self.assertEqual(post_at("uno", 1100, match=m_uno1, moves=[[0, 0]], durationSeconds=True)[0], 400)
            self.assertEqual(post_at("uno", 1100, match=m_uno1, moves=[[0, 0]], durationSeconds=0)[0], 400)
            self.assertEqual(post_at("uno", 1100, match=m_uno1, moves=[[0, 0]], extra=1)[0], 400)
            with patch.object(economy, "replay_uno", return_value=0):
                code, res = post_at("uno", 1300, match=m_uno1, moves=[[0, 0]], durationSeconds=90)
                self.assertEqual((code, res["unoReward"]), (200, 2))
                # Idempotent retry must NOT double-count finishes, wins, duration, or Gold.
                code2, res2 = post_at("uno", 1350, match=m_uno1, moves=[[0, 0]], durationSeconds=90)
                self.assertEqual((code2, res2["unoReward"]), (200, 2))

            # 2) UNO Match 2: started=1400, finished=1580 (wall=180s), spoofed inflated durationSeconds=999 -> clamped to 180s loss (0 Gold).
            m_uno2 = post_at("uno", 1400, start=True)[1]["unoMatch"]
            with patch.object(economy, "replay_uno", return_value=2):
                code, res = post_at("uno", 1580, match=m_uno2, moves=[[0, 0]], durationSeconds=999)
                self.assertEqual((code, res["unoReward"]), (200, 0))

            # 3) UNO Match 3: started=2000, finished=4500 (AFK wall=2500s, legacy client without durationSeconds) -> clamped to 1800s!
            m_uno3 = post_at("uno", 2000, start=True)[1]["unoMatch"]
            with patch.object(economy, "replay_uno", return_value=0):
                code, res = post_at("uno", 4500, match=m_uno3, moves=[[0, 0]])
                self.assertEqual((code, res["unoReward"]), (200, 2))

            # 4) Poker, Kart, and TCG end-to-end duration tracking (including floor clamp against spoofed tiny durationSeconds=1).
            with patch.object(economy, "replay_rewards_available", return_value=True):
                m_poker = post_at("poker", 5000, start=True)[1]["pokerMatch"]
                self.assertEqual(post_at("poker", 5120, match=m_poker, moves=[[0, 0]], durationSeconds="bad")[0], 400)
                with patch.object(economy, "run_native_replay", return_value=3):
                    code, res = post_at("poker", 5240, match=m_poker, moves=[[0, 0]], durationSeconds=210)
                    self.assertEqual((code, res["pokerReward"]), (200, 3))

                m_kart1 = post_at("kart", 5300, difficulty=1)[1]["kartMatch"]
                valid_kart_hex = "v7:" + ("001000000001" * 2)
                with patch.object(economy, "run_native_replay", return_value=4):
                    # Client spoofs durationSeconds=1 on Kart (min_seconds=25) -> clamped up to 25s!
                    code, res = post_at("kart", 5500, match=m_kart1, replay=valid_kart_hex, durationSeconds=1)
                    self.assertEqual((code, res["kartReward"]), (200, 4))
                m_kart2 = post_at("kart", 5600, difficulty=1)[1]["kartMatch"]
                with patch.object(economy, "run_native_replay", return_value=0):
                    code, res = post_at("kart", 5815, match=m_kart2, replay=valid_kart_hex, durationSeconds=195)
                    self.assertEqual((code, res["kartReward"]), (200, 0))

                m_tcg = post_at("tcg", 6000, tier=2, opponent=6, deck=deck_cards)[1]["tcgMatch"]
                with patch.object(economy, "run_native_replay", return_value=5):
                    code, res = post_at("tcg", 6300, match=m_tcg, moves=[[0, -1, -1]], durationSeconds=240)
                    self.assertEqual((code, res["tcgReward"]), (200, 5))

                # Invalid legacy row with started=0 is ignored by duration telemetry without skewing averages.
                with closing(sqlite3.connect(self.db)) as db, db:
                    db.execute("INSERT INTO uno_matches(xuid, id, seed, expires, finished, started) VALUES('123', ?, 7, 9999, 0, 0)",
                               ("c" * 32,))
                with patch.object(economy, "replay_uno", return_value=1):
                    self.assertEqual(post_at("uno", 6400, match="c" * 32, moves=[[0, 0]])[0], 200)

                # Trigger match-table GC at t=20000 (after all previous matches expired) -> admin_activity aggregates must persist!
                with patch.object(economy, "time", return_value=20000):
                    auth = "Bearer " + self.post("session", "test-A")[1]["token"]
                economy._GC_LAST_RUN.clear()
                self.assertEqual(post_at("uno", 20000, start=True)[0], 200)
                self.assertEqual(post_at("poker", 20000, start=True)[0], 200)
                self.assertEqual(post_at("kart", 20000, difficulty=0)[0], 200)
                self.assertEqual(post_at("tcg", 20000, tier=0, deck=deck_cards)[0], 200)

            with closing(sqlite3.connect(self.db)) as db:
                db.row_factory = sqlite3.Row
                for tbl in ("uno_matches", "poker_matches", "kart_matches", "tcg_matches"):
                    # Only the new unfinished match at t=20000 remains; all settled historical rows were GC'd.
                    self.assertEqual(db.execute(f"SELECT COUNT(*) FROM {tbl}").fetchone()[0], 1)
                stats = {
                    r["game"]: dict(r)
                    for r in db.execute("SELECT * FROM admin_activity WHERE xuid='123'").fetchall()
                }
            # UNO: 4 starts (3 settled + 1 started at t=20000), 3 finishes (90 + 180 + 1800 = 2070s), 2 wins, 4 Gold, min=90, max=1800.
            self.assertEqual(
                (stats["uno"]["starts"], stats["uno"]["finishes"], stats["uno"]["wins"],
                 stats["uno"]["duration_seconds"], stats["uno"]["min_duration_seconds"],
                 stats["uno"]["max_duration_seconds"], stats["uno"]["reward_gold"]),
                (4, 3, 2, 2070, 90, 1800, 4),
            )
            # Poker: 2 starts, 1 finish (210s), 1 win, 3 Gold.
            self.assertEqual(
                (stats["poker"]["starts"], stats["poker"]["finishes"], stats["poker"]["wins"],
                 stats["poker"]["duration_seconds"], stats["poker"]["reward_gold"]),
                (2, 1, 1, 210, 3),
            )
            # Kart: 3 starts, 2 finishes (25 + 195 = 220s), 1 win, 4 Gold, min=25, max=195.
            self.assertEqual(
                (stats["kart"]["starts"], stats["kart"]["finishes"], stats["kart"]["wins"],
                 stats["kart"]["duration_seconds"], stats["kart"]["min_duration_seconds"],
                 stats["kart"]["max_duration_seconds"], stats["kart"]["reward_gold"]),
                (3, 2, 1, 220, 25, 195, 4),
            )
            # TCG: 2 starts, 1 finish (240s), 1 win, 5 Gold (Archmage in 1:5 economy).
            self.assertEqual(
                (stats["tcg"]["starts"], stats["tcg"]["finishes"], stats["tcg"]["wins"],
                 stats["tcg"]["duration_seconds"], stats["tcg"]["reward_gold"]),
                (2, 1, 1, 240, 5),
            )

    def test_tcg_four_tiers_dynamic_opponents_and_native_verifier(self):
        # 1. Verify bit-exact parity with C++ TcgCatalog::pickAiOpponentForTier(tier, seed)
        #    and guarantee all 3 opponents of every tier (0..11) are covered as seed varies!
        expected_vectors = {
            0x00000000: (2, 5, 8, 11),
            0x00000001: (2, 5, 7, 9),
            0x00000006: (0, 5, 7, 9),
            0x0000000A: (1, 5, 7, 9),
            0x12345678: (2, 3, 6, 9),
            0x778899AA: (0, 3, 7, 9),
            0xFFFFFFFF: (2, 3, 7, 11),
        }
        for seed, row in expected_vectors.items():
            self.assertEqual(tuple(economy.opponent_from_seed(t, seed) for t in range(4)), row)
        for tier in range(4):
            covered = {economy.opponent_from_seed(tier, s) for s in range(1, 32)}
            self.assertEqual(covered, {tier * 3, tier * 3 + 1, tier * 3 + 2})

        # Compile the real native C++ replay verifier via build-replay.sh and verify tcg2 end-to-end!
        replay_bin = Path(self.temp.name) / "psbox-loft-replay"
        build_script = Path(__file__).with_name("truenas") / "build-replay.sh"
        built = economy.subprocess.run(["bash", str(build_script), str(replay_bin)], capture_output=True, text=True, timeout=120)
        self.assertEqual(built.returncode, 0, built.stderr)

        with patch.dict(os.environ, PSBOX_LOFT_REPLAY_BINARY=str(replay_bin)):
            session = self.post("session", "test-A")[1]
            auth = "Bearer " + session["token"]
            deck_cards = [card for card, count in session["decks"][0]["cards"].items() for _ in range(count)]

            # Reject out-of-range tier!
            self.assertEqual(self.post("tcg", auth, tier=4, deck=deck_cards)[0], 400)
            self.assertEqual(self.post("tcg", auth, tier=-1, deck=deck_cards)[0], 400)

            # Server MUST ignore any manual/spoofed client opponent and enforce opponent_from_seed(tier, seed)!
            for tier, fixed_seed, spoofed_opp in ((0, 0x00000006, 2), (1, 0x12345678, 5), (2, 0x778899AA, 0), (3, 0xFFFFFFFF, 9)):
                expected_opp = economy.opponent_from_seed(tier, fixed_seed)
                self.assertNotEqual(expected_opp, spoofed_opp)
                with patch.object(economy.secrets, "randbelow", return_value=fixed_seed - 1):
                    code, started = self.post("tcg", auth, tier=tier, opponent=spoofed_opp, deck=deck_cards)
                self.assertEqual((code, started["tcgSeed"], started["tcgOpponent"]), (200, fixed_seed, expected_opp))

                # Native verifier rejects mismatched opponent in tcg2 header, and accepts exact seeded opponent!
                wrong_opp = tier * 3 + ((expected_opp + 1) % 3)
                bad_run = economy.subprocess.run(
                    [str(replay_bin)],
                    input=f"tcg2 {fixed_seed} 1 {tier} {wrong_opp}\n{' '.join(deck_cards)}\n13 -1 -1\n",
                    capture_output=True, text=True, timeout=5,
                )
                self.assertNotEqual(bad_run.returncode, 0)

                code, settled = self.post("tcg", auth, match=started["tcgMatch"], moves=[[13, -1, -1]])
                self.assertEqual((code, settled["tcgReward"]), (200, 0))

            # Verify reward schedule (1, 3, 5, 8) across all 4 tiers when native verifier reports winGoldFor(tier)
            expected = (1, 3, 5, 8)
            self.assertEqual(economy.TCG_REWARDS_BY_TIER, expected)
            running_gold = 200
            for tier in range(4):
                code, started = self.post("tcg", auth, tier=tier, deck=deck_cards)
                self.assertEqual(code, 200)
                self.assertEqual(started["tcgOpponent"], economy.opponent_from_seed(tier, started["tcgSeed"]))
                # Spoofed wrong reward from binary must be rejected with HTTP 400
                with patch.object(economy.subprocess, "run", return_value=economy.subprocess.CompletedProcess(
                    args=[str(replay_bin)], returncode=0, stdout="10\n", stderr=""
                )):
                    self.assertEqual(self.post("tcg", auth, match=started["tcgMatch"], moves=[[13, -1, -1]])[0], 400)
                # Exact tier reward is accepted and credited once
                with patch.object(economy.subprocess, "run", return_value=economy.subprocess.CompletedProcess(
                    args=[str(replay_bin)], returncode=0, stdout=f"{expected[tier]}\n", stderr=""
                )):
                    code, settled = self.post("tcg", auth, match=started["tcgMatch"], moves=[[13, -1, -1]])
                    running_gold += expected[tier]
                    self.assertEqual((code, settled["tcgReward"], settled["gold"]), (200, expected[tier], running_gold))

            # Verify real native Poker verifier outputs 3 Gold (never legacy 5 Gold) end-to-end!
            self.assertEqual(economy.UNO_WIN_GOLD, 2)
            self.assertEqual(economy.POKER_WIN_GOLD, 3)
            self.assertEqual(economy.MINIGAME_HOURLY_CAP, 60)
            self.assertEqual(economy.MINIGAME_DAILY_CAP, 120)
            with patch.object(economy.secrets, "randbelow", return_value=1):
                code, p_match = self.post("poker", auth, start=True)
            self.assertEqual((code, p_match["pokerSeed"]), (200, 2))
            winning_poker = [[action, 0] for action in (5, -1, 5, -1, 5, -1, 5)]
            code, p_settled = self.post("poker", auth, match=p_match["pokerMatch"], moves=winning_poker)
            running_gold += 3
            self.assertEqual((code, p_settled["pokerReward"], p_settled["gold"]), (200, 3, running_gold))

            # Verify Kart 1:5 podium schedules ((0, 1, 2), (0, 2, 3, 4), (0, 5, 7, 9)) & reject legacy payouts!
            expected_kart = ((0, 1, 2), (0, 2, 3, 4), (0, 5, 7, 9))
            self.assertEqual(economy.KART_REWARDS_BY_DIFFICULTY, expected_kart)
            valid_kart_hex = "v7:" + ("001000000001" * 2)
            for diff, legacy_bad, new_top in ((0, 3, 2), (1, 10, 4), (2, 25, 9)):
                code, k_match = self.post("kart", auth, difficulty=diff)
                self.assertEqual(code, 200)
                with patch.object(economy.subprocess, "run", return_value=economy.subprocess.CompletedProcess(
                    args=[str(replay_bin)], returncode=0, stdout=f"{legacy_bad}\n", stderr=""
                )):
                    self.assertEqual(self.post("kart", auth, match=k_match["kartMatch"], replay=valid_kart_hex)[0], 400)
                with patch.object(economy.subprocess, "run", return_value=economy.subprocess.CompletedProcess(
                    args=[str(replay_bin)], returncode=0, stdout=f"{new_top}\n", stderr=""
                )):
                    code, k_settled = self.post("kart", auth, match=k_match["kartMatch"], replay=valid_kart_hex)
                    running_gold += new_top
                    self.assertEqual((code, k_settled["kartReward"], k_settled["gold"]), (200, new_top, running_gold))

    def test_tcg_weekly_showcase_100_weeks_limits_idempotency_and_rollover(self):
        card_meta = {row[0]: (row[1], row[2], row[3]) for row in economy.CATALOG["booster"]["cards"]}
        t0 = 1764547200  # Monday 2025-12-01 00:00:00 UTC
        prev_cards = set()
        seen_themes = set()

        for w in range(100):
            ts = t0 + w * 604800
            shop = economy.weekly_tcg_shop(now=ts)
            self.assertEqual(shop["renewsAt"], ts + 604800)
            self.assertEqual(shop["setId"], "S01")
            seen_themes.add(shop["themeId"])
            items = shop["items"]
            self.assertEqual(len(items), 3)
            self.assertEqual([it["slot"] for it in items], [0, 1, 2])
            self.assertEqual([it["rarity"] for it in items], ["common", "uncommon", "rare"])
            self.assertEqual([it["price"] for it in items], [35, 90, 250])

            week_cards = [it["card"] for it in items]
            self.assertEqual(len(set(week_cards)), 3)
            for cid, expected_rarity in zip(week_cards, ("common", "uncommon", "rare")):
                self.assertNotIn("@", cid)
                self.assertIn(cid, card_meta)
                rarity, is_basic, _has_fa = card_meta[cid]
                self.assertEqual(rarity, expected_rarity)
                self.assertNotIn(rarity, ("epic", "legendary"))
                self.assertFalse(is_basic)

            if w > 0:
                self.assertTrue(prev_cards.isdisjoint(week_cards), f"Repeated card at week {w}: {prev_cards} vs {week_cards}")
            prev_cards = set(week_cards)

        self.assertEqual(seen_themes, {"flame", "frost", "nature", "solar", "umbral", "royal"})

        # Verify multi-set rotation readiness (e.g. when S02 cards join S01 in the future)
        multi_cat = {
            "booster": {
                "cards": list(economy.CATALOG["booster"]["cards"]) + [
                    ["s02_001", "common", False, False],
                    ["s02_002", "common", False, False],
                    ["s02_003", "uncommon", False, False],
                    ["s02_004", "uncommon", False, False],
                    ["s02_005", "rare", False, False],
                    ["s02_006", "rare", False, False],
                    ["s02_007", "epic", False, True],
                    ["s02_008", "legendary", False, True],
                    ["s02_009", "common", True, False],
                ],
                "weeklyShop": economy.CATALOG["booster"]["weeklyShop"],
            }
        }
        multi_sets = {economy.weekly_tcg_shop(now=t0 + w * 604800, catalog=multi_cat)["setId"] for w in range(4)}
        self.assertEqual(multi_sets, {"S01", "S02"})
        for w in range(12):
            ms = economy.weekly_tcg_shop(now=t0 + w * 604800, catalog=multi_cat)
            for it in ms["items"]:
                self.assertNotIn(it["card"], ("s02_007", "s02_008", "s02_009"))

        # Authoritative weekly-buy endpoint, 1-per-slot weekly limit, idempotent retry, insufficient Gold & rollover
        now = [t0 + 3600]
        with patch.object(economy, "time", side_effect=lambda: now[0]):
            _, session = self.post("session", "test-A")
            auth = "Bearer " + session["token"]
            with closing(economy.open_db()) as db, db:
                # Set player balance to 150 Gold so Slot 0 (35G) + Slot 1 (90G) leaves 25G (< 250G Rare)
                db.execute(
                    "INSERT INTO ledger(xuid, ref, delta, created) VALUES('123', 'admin-adjust:wktest', ?, ?)",
                    (150 - economy.STARTER_GOLD, now[0]),
                )

            code, snap0 = self.post("presence", auth)
            self.assertEqual(code, 200)
            self.assertEqual(snap0["gold"], 150)
            wk0 = snap0["tcgWeeklyShop"]
            self.assertEqual([it["bought"] for it in wk0["items"]], [False, False, False])
            c0 = wk0["items"][0]["card"]
            c1 = wk0["items"][1]["card"]
            c2 = wk0["items"][2]["card"]
            before_c0 = snap0["collection"].get(c0, 0)
            before_c1 = snap0["collection"].get(c1, 0)

            # 1) Buy Common slot 0 (35G) via POST /v1/tcg/weekly-buy with requestId
            req0 = "7" * 32
            code, bought0 = self.post("tcg/weekly-buy", auth, slot=0, weekKey=wk0["weekKey"], requestId=req0)
            self.assertEqual(code, 200)
            self.assertEqual(bought0["gold"], 115)
            self.assertEqual(bought0["weeklyPurchase"], {"weekKey": wk0["weekKey"], "slot": 0, "card": c0, "rarity": "common", "price": 35})
            self.assertEqual(bought0["collection"].get(c0, 0), before_c0 + 1)
            self.assertNotIn(c0 + "@foil", bought0["collection"])
            self.assertNotIn(c0 + "@fullart", bought0["collection"])
            self.assertEqual([it["bought"] for it in bought0["tcgWeeklyShop"]["items"]], [True, False, False])
            self.assertEqual(bought0["transactions"][-1]["description"], "Carta da Vitrine Semanal TCG")
            self.assertEqual(bought0["transactions"][-1]["delta"], -35)

            # 2) Idempotent retry with same requestId -> 200 OK, no double charge or extra card!
            code, retry0 = self.post("tcg/weekly-buy", auth, slot=0, weekKey=wk0["weekKey"], requestId=req0)
            self.assertEqual(code, 200)
            self.assertEqual(retry0["gold"], 115)
            self.assertEqual(retry0["collection"].get(c0, 0), before_c0 + 1)

            # Reusing same requestId for a different slot -> 409 Conflict
            self.assertEqual(self.post("tcg/weekly-buy", auth, slot=1, requestId=req0)[0], 409)

            # 3) Second purchase of slot 0 in same week with new requestId -> 409 Conflict!
            self.assertEqual(self.post("tcg/weekly-buy", auth, slot=0, requestId="8" * 32)[0], 409)

            # 4) Buy Uncommon slot 1 (90G) via POST /v1/edit (weeklyCard) -> leaves 25 Gold
            req1 = "9" * 32
            code, bought1 = self.post(
                "edit", auth,
                weeklyCard={"slot": 1, "weekKey": wk0["weekKey"]},
                request_id=req1,
                revision=bought0["revision"],
            )
            self.assertEqual(code, 200)
            self.assertEqual(bought1["gold"], 25)
            self.assertEqual(bought1["collection"].get(c1, 0), before_c1 + 1)
            self.assertEqual([it["bought"] for it in bought1["tcgWeeklyShop"]["items"]], [True, True, False])

            # Idempotent retry on /v1/edit with same request_id & payload -> 200 OK, no double charge!
            code, retry1 = self.post(
                "edit", auth,
                weeklyCard={"slot": 1, "weekKey": wk0["weekKey"]},
                request_id=req1,
                revision=bought0["revision"],
            )
            self.assertEqual((code, retry1["gold"], retry1["weeklyPurchase"]["card"]), (200, 25, c1))

            # 5) Insufficient Gold for Rare slot 2 (250G vs 25G balance) -> 409 Conflict!
            self.assertEqual(self.post("tcg/weekly-buy", auth, slot=2, requestId="a" * 32)[0], 409)
            code, check_after = self.post("presence", auth)
            self.assertEqual(check_after["gold"], 25)
            self.assertNotIn(c2, {k for k in check_after["collection"] if k not in snap0["collection"] and k not in (c0, c1)})

            # 6) Stale weekKey rejected with 409 Conflict when week rolls over; new week resets slots!
            now[0] += 604800
            _, session2 = self.post("session", "test-A")
            auth2 = "Bearer " + session2["token"]
            self.assertEqual(self.post("tcg/weekly-buy", auth2, slot=0, weekKey=wk0["weekKey"], requestId="c" * 32)[0], 409)

            with closing(economy.open_db()) as db, db:
                db.execute("INSERT INTO ledger(xuid, ref, delta, created) VALUES('123', 'admin-grant:wk2', 400, ?)", (now[0],))
            code, snap_next = self.post("presence", auth2)
            wk1 = snap_next["tcgWeeklyShop"]
            self.assertNotEqual(wk1["weekKey"], wk0["weekKey"])
            self.assertEqual([it["bought"] for it in wk1["items"]], [False, False, False])
            code, bought_next = self.post("tcg/weekly-buy", auth2, slot=2, weekKey=wk1["weekKey"], requestId="d" * 32)
            self.assertEqual(code, 200)
            self.assertEqual(bought_next["gold"], 425 - 250)
            self.assertEqual([it["bought"] for it in bought_next["tcgWeeklyShop"]["items"]], [False, False, True])

    def test_player_feedback_sanitization_idempotency_and_rate_limits(self):
        now = [1764547200]  # 2025-12-01 00:00:00 UTC
        with patch.object(economy, "time", side_effect=lambda: now[0]):
            _, session = self.post("session", "test-A", platform="PS5")
            auth = "Bearer " + session["token"]

            # Unauthorized / bad category / too short
            self.assertEqual(self.post("feedback", "Bearer bad", category="bug", message="Teste ok", requestId="fb_00000001")[0], 401)
            self.assertEqual(self.post("feedback", auth, category="invalid", message="Teste ok", requestId="fb_00000002")[0], 400)
            self.assertEqual(self.post("feedback", auth, category="bug", message="   abc  ", requestId="fb_00000003")[0], 400)

            # Sanitizes control characters, preserves clean newlines, truncates at 500 chars
            raw_msg = "  \x00Sugestão\x07 incrível!\r\n\r\n\r\nLinha 2\x1blimpa   \n" + ("A" * 520)
            code, res1 = self.post(
                "feedback", auth,
                category="suggestion",
                message=raw_msg,
                release="v1.9.3-loft!",
                requestId="fb_req_0001",
            )
            self.assertEqual(code, 200)
            self.assertEqual(res1["feedback"]["category"], "suggestion")
            self.assertEqual(res1["feedback"]["status"], "open")
            self.assertFalse(res1["feedback"]["duplicate"])

            with closing(economy.open_db()) as db:
                row = db.execute(
                    "SELECT gamertag, platform, category, message, release, status FROM player_feedback WHERE request_id='fb_req_0001'"
                ).fetchone()
                self.assertEqual(row[0], "PlayerA")
                self.assertEqual(row[1], "PS5")
                self.assertEqual(row[2], "suggestion")
                self.assertTrue(row[3].startswith("Sugestão incrível!\n\nLinha 2limpa\nAAAA"))
                self.assertEqual(len(row[3]), 500)
                self.assertEqual(row[4], "v1.9.3-loft")
                self.assertEqual(row[5], "open")

            # Idempotent retry with same requestId does NOT consume hourly quota or insert duplicate!
            code, dup1 = self.post(
                "feedback", auth,
                category="suggestion",
                message=raw_msg,
                requestId="fb_req_0001",
            )
            self.assertEqual(code, 200)
            self.assertTrue(dup1["feedback"]["duplicate"])
            self.assertEqual(dup1["feedback"]["id"], res1["feedback"]["id"])

            # Reusing same requestId with different message -> 409 Conflict
            self.assertEqual(
                self.post("feedback", auth, category="suggestion", message="Outra mensagem diferente", requestId="fb_req_0001")[0],
                409,
            )

            # 2nd and 3rd feedbacks within the same hour succeed (including via /v1/edit transport)
            code, res2 = self.post("feedback", auth, category="bug", message="Bug ao girar cadeira na parede", requestId="fb_req_0002")
            self.assertEqual(code, 200)
            code, res3 = self.post(
                "edit", auth,
                feedback={"category": "balance", "message": "Boosters poderiam dar carta brilhante garantida"},
                request_id="a" * 32,
            )
            self.assertEqual(code, 200)
            self.assertEqual(res3["feedback"]["category"], "balance")

            # 4th feedback in the same hour hits hourly rate limit (429 on /v1/feedback, feedbackError on /v1/edit)
            code4, err4 = self.post("feedback", auth, category="other", message="Quarto feedback na mesma hora", requestId="fb_req_0004")
            self.assertEqual(code4, 429)
            self.assertEqual((err4["error"], err4["scope"]), ("rate_limit", "hourly"))

            code4e, err4e = self.post(
                "edit", auth,
                feedback={"category": "other", "message": "Quarto feedback via edit"},
                request_id="b" * 32,
            )
            self.assertEqual(code4e, 200)
            self.assertEqual((err4e["feedbackError"], err4e["feedbackLimitScope"]), ("rate_limit", "hourly"))

            # Idempotent retry of #2 still succeeds even while hourly rate-limited!
            code_retry, retry2 = self.post("feedback", auth, category="bug", message="Bug ao girar cadeira na parede", requestId="fb_req_0002")
            self.assertEqual((code_retry, retry2["feedback"]["duplicate"]), (200, True))

            # Advance >1h repeatedly in the same UTC day up to 10 total feedbacks -> 11th hits daily UTC cap!
            for idx in range(4, 11):
                if (idx - 1) % 3 == 0:
                    now[0] += 3601
                    _, s_new = self.post("session", "test-A", platform="PS5")
                    auth = "Bearer " + s_new["token"]
                code_i, _ = self.post("feedback", auth, category="other", message=f"Feedback valido numero {idx}", requestId=f"fb_req_{idx:04d}")
                self.assertEqual(code_i, 200)

            now[0] += 3601
            _, s_cap = self.post("session", "test-A", platform="PS5")
            auth = "Bearer " + s_cap["token"]
            code11, err11 = self.post("feedback", auth, category="other", message="Decimo primeiro no mesmo dia UTC", requestId="fb_req_0011")
            self.assertEqual(code11, 429)
            self.assertEqual((err11["error"], err11["scope"]), ("rate_limit", "daily"))

    def test_presence_ledger_single_row_consolidation_migration_and_client_toasts(self):
        # 1. Legacy DB migration compacts hundreds of presence:<ts> rows into 1 row while preserving today's UTC cap.
        with tempfile.TemporaryDirectory() as tmp:
            legacy_path = os.path.join(tmp, "legacy_presence.sqlite")
            day3_start = 3 * 86400
            with closing(sqlite3.connect(legacy_path)) as raw_db, raw_db:
                raw_db.executescript("""
                    CREATE TABLE accounts (
                        xuid TEXT PRIMARY KEY, last_seen INTEGER NOT NULL, remainder INTEGER NOT NULL DEFAULT 0
                    );
                    CREATE TABLE ledger (
                        xuid TEXT NOT NULL, ref TEXT NOT NULL, delta INTEGER NOT NULL,
                        created INTEGER NOT NULL DEFAULT 0, PRIMARY KEY(xuid, ref)
                    );
                """)
                raw_db.execute("INSERT INTO accounts VALUES('123', ?, 0)", (day3_start + 12000,))
                raw_db.execute("INSERT INTO accounts VALUES('456', 1000, 0)")
                raw_db.execute("INSERT INTO ledger VALUES('123', 'starter', 200, 100)")
                # 280 passive Gold across days 0..2 + 40 passive Gold on day 3 = 320 total
                for d in range(3):
                    count = 100 if d < 2 else 80
                    for i in range(count):
                        ts = d * 86400 + 300 * (i + 1)
                        raw_db.execute("INSERT INTO ledger VALUES('123', ?, 1, ?)", (f"presence:{ts}", ts))
                last_ts = 0
                for i in range(40):
                    last_ts = day3_start + 300 * (i + 1)
                    raw_db.execute("INSERT INTO ledger VALUES('123', ?, 1, ?)", (f"presence:{last_ts}", last_ts))
                raw_db.execute("INSERT INTO ledger VALUES('456', 'presence:900', 0, 900)")

            with closing(economy.open_db(legacy_path)) as mig_db:
                pres_rows = mig_db.execute(
                    "SELECT ref, delta, created FROM ledger WHERE xuid='123' AND ref LIKE 'presence:%'"
                ).fetchall()
                self.assertEqual(len(pres_rows), 1)
                self.assertEqual(pres_rows[0], (f"presence:{last_ts}:1", 320, last_ts))
                self.assertEqual(
                    mig_db.execute("SELECT COUNT(*) FROM ledger WHERE xuid='456' AND ref LIKE 'presence:%'").fetchone()[0],
                    0,
                )
                self.assertEqual(economy.passive_gold_today(mig_db, "123", last_ts + 60), 40)
                self.assertEqual(economy.passive_gold_today(mig_db, "123", day3_start + 86400 + 10), 0)
                snap_mig = economy.snapshot(mig_db, "123", now=last_ts + 60)
                self.assertEqual(snap_mig["gold"], 520)
                self.assertEqual(snap_mig["passiveGoldToday"], 40)
                self.assertEqual(snap_mig["goldCredits"], [{"id": f"presence:{last_ts}:1", "amount": 1, "earnedAt": last_ts}])
                self.assertEqual(economy.describe_ledger_ref(pres_rows[0][0]), "Tempo online")

        # 2. Fresh account earning +400 passive Gold across 4 UTC days keeps strictly 1 presence row & monotonic goldLedgerVersion.
        t = 1000
        with patch.object(economy, "time", return_value=t):
            sess = self.post("session", "test-A")[1]
        auth = "Bearer " + sess["token"]
        prev_ver = sess["goldLedgerVersion"]
        seen_versions = [prev_ver]

        for day in range(4):
            t = day * 86400 + 1000
            with patch.object(economy, "time", return_value=t):
                sess = self.post("session", "test-A")[1]
            auth = "Bearer " + sess["token"]
            for tick in range(100):
                for _ in range(5):
                    t += 60
                    with patch.object(economy, "time", return_value=t):
                        code, state = self.post("presence", auth)
                        self.assertEqual(code, 200)
                self.assertGreater(state["goldLedgerVersion"], prev_ver)
                prev_ver = state["goldLedgerVersion"]
                seen_versions.append(prev_ver)
                pres_credits = [c for c in state["goldCredits"] if c["id"].startswith("presence:")]
                self.assertEqual(len(pres_credits), 1)
                self.assertEqual(pres_credits[0]["amount"], 1)
                self.assertEqual(pres_credits[0]["earnedAt"], t)
            self.assertEqual(state["passiveGoldToday"], 100)
            # Extra 10 min on capped day adds 0 Gold and keeps the single row untouched
            for _ in range(10):
                t += 60
                with patch.object(economy, "time", return_value=t):
                    _, capped_state = self.post("presence", auth)
            self.assertEqual(capped_state["gold"], 200 + (day + 1) * 100)
            self.assertEqual(capped_state["passiveGoldToday"], 100)

        with closing(sqlite3.connect(self.db)) as check_db:
            rows = check_db.execute(
                "SELECT ref, delta, created FROM ledger WHERE xuid='123' AND (ref='presence' OR ref LIKE 'presence:%')"
            ).fetchall()
            self.assertEqual(len(rows), 1)
            self.assertEqual(rows[0][1], 400)
            self.assertTrue(rows[0][0].endswith(":1"))
            total_rows = check_db.execute("SELECT COUNT(*) FROM ledger WHERE xuid='123'").fetchone()[0]
            self.assertEqual(total_rows, 2)  # 'starter' + 1 consolidated 'presence:...'!
        self.assertEqual(len(seen_versions), 401)
        self.assertEqual(seen_versions, sorted(set(seen_versions)))

        # 3. v1.9.2 TCG replay fallback: tcg2 tried first; tier < 3 falls back to legacy 'tcg' mode, tier 3 does not.
        with closing(economy.open_db(self.db)) as db, db:
            economy.initial_state(db, "123")
            deck_cards = []
            for cid, qty in sorted(economy.CATALOG["starter_deck"].items()):
                deck_cards.extend([cid] * qty)
            db.execute(
                "INSERT INTO tcg_matches(xuid, id, seed, tier, opponent, deck, expires, finished, started) VALUES('123', ?, 42, 1, 4, ?, 9999999, 0, 100)",
                ("a" * 32, json.dumps(deck_cards)),
            )
            db.execute(
                "INSERT INTO tcg_matches(xuid, id, seed, tier, opponent, deck, expires, finished, started) VALUES('123', ?, 42, 3, 10, ?, 9999999, 0, 100)",
                ("b" * 32, json.dumps(deck_cards)),
            )
            calls = []

            def fake_replay(lines, rewards):
                calls.append(lines[0])
                if lines[0].startswith("tcg2 "):
                    raise ValueError("v1.9.2 client used legacy AI deck")
                return 3

            with patch.object(economy, "run_native_replay", side_effect=fake_replay):
                m_id, rew = economy.prepare_native_settlement(
                    db, "tcg", "123", 200, {"match": "a" * 32, "moves": [[0, -1, -1]]}
                )
                self.assertEqual((m_id, rew), ("a" * 32, 3))
                exp_opp = economy.opponent_from_seed(1, 42)
                self.assertEqual(calls, [f"tcg2 42 1 1 {exp_opp}", "tcg 42 1 1"])
                with self.assertRaises(ValueError):
                    economy.prepare_native_settlement(
                        db, "tcg", "123", 200, {"match": "b" * 32, "moves": [[0, -1, -1]]}
                    )

    def get(self, path, auth):
        status = []
        response = economy.application(
            dict(
                PATH_INFO="/v1/" + path,
                REQUEST_METHOD="GET",
                HTTP_AUTHORIZATION=auth,
                **{"wsgi.input": io.BytesIO(b"")},
            ),
            lambda code, headers: status.append(code),
        )
        return int(status[0][:3]), json.loads(response[0])

    def test_daily_spin_wheel_limits_streaks_idempotency_and_rewards(self):
        # Verify exact 8 slices and 1000 total weight
        self.assertEqual(len(economy.DAILY_SPIN_SLICES), 8)
        self.assertEqual([s[0] for s in economy.DAILY_SPIN_SLICES], list(range(8)))
        self.assertEqual(sum(s[3] for s in economy.DAILY_SPIN_SLICES), 1000)

        base_day = 1765065600  # 2025-12-07 00:00:00 UTC
        with patch.object(economy, "time", return_value=base_day + 3600):
            sess = self.post("session", "test-A")[1]
        auth = "Bearer " + sess["token"]
        self.assertEqual(
            sess["dailySpin"],
            {
                "canSpin": True,
                "spinDay": "2025-12-07",
                "streak": 0,
                "nextResetSec": 82800,
                "lastReward": None,
            },
        )
        with patch.object(economy, "time", return_value=base_day + 3600):
            code_get, ds_get = self.get("daily-spin", auth)
            code_me, me_get = self.get("me", auth)
        self.assertEqual((code_get, ds_get["canSpin"], ds_get["dailySpin"]["streak"]), (200, True, 0))
        self.assertEqual((code_me, me_get["dailySpin"]["canSpin"]), (200, True))
        self.assertEqual(self.get("daily-spin", "Bearer invalid")[0], 401)

        # Day 1: Force slice 2 (+50 Gold, roll=400) via POST /v1/daily-spin + test idempotent retry & 1/day limit
        req_d1 = "1" * 32
        with patch.object(economy, "time", return_value=base_day + 3610), patch.object(
            economy.secrets, "randbelow", side_effect=[400]
        ):
            code, spin1 = self.post("daily-spin", auth, request_id=req_d1)
        self.assertEqual(code, 200)
        self.assertEqual(
            spin1["dailySpinResult"],
            {
                "spinDay": "2025-12-07",
                "streak": 1,
                "sliceIndex": 2,
                "kind": "gold",
                "rewardId": "gold",
                "amount": 50,
                "cards": [],
                "createdAt": base_day + 3610,
            },
        )
        self.assertEqual(spin1["gold"], 250)
        self.assertFalse(spin1["dailySpin"]["canSpin"])
        self.assertEqual(spin1["dailySpin"]["streak"], 1)
        self.assertEqual(spin1["transactions"][-1]["description"], "Roleta diária")
        self.assertEqual(spin1["transactions"][-1]["delta"], 50)
        self.assertTrue(any(c["id"] == "daily_spin:2025-12-07" and c["amount"] == 50 for c in spin1["goldCredits"]))

        # Idempotent retry with same request_id returns 200 and does NOT double-credit Gold
        with patch.object(economy, "time", return_value=base_day + 3620):
            code_retry, retry1 = self.post("daily-spin", auth, request_id=req_d1)
        self.assertEqual((code_retry, retry1["gold"], retry1["dailySpinResult"]["sliceIndex"]), (200, 250, 2))

        # Second spin on same day with new or empty request_id is rejected with 409 Conflict
        with patch.object(economy, "time", return_value=base_day + 3630):
            self.assertEqual(self.post("daily-spin", auth, request_id="2" * 32)[0], 409)
            self.assertEqual(self.post("daily-spin", auth)[0], 409)

        # Day 2 (consecutive): status shows streak=1 & canSpin=True; force slice 5 (Mesa de TCG -> table_tcg, roll=840)
        day2 = base_day + 86400 + 500
        with patch.object(economy, "time", return_value=day2):
            sess = self.post("session", "test-A")[1]
            auth = "Bearer " + sess["token"]
        self.assertEqual((sess["dailySpin"]["canSpin"], sess["dailySpin"]["streak"]), (True, 1))
        # Reusing Day 1's request_id on Day 2 is rejected with 409
        with patch.object(economy, "time", return_value=day2):
            self.assertEqual(self.post("daily-spin", auth, request_id=req_d1)[0], 409)

        with patch.object(economy, "time", return_value=day2), patch.object(
            economy.secrets, "randbelow", side_effect=[840]
        ):
            code2, spin2 = self.post("daily-spin", auth, requestId="3" * 32)
        self.assertEqual(code2, 200)
        self.assertEqual(spin2["dailySpinResult"]["sliceIndex"], 5)
        self.assertEqual(spin2["dailySpinResult"]["kind"], "item")
        self.assertEqual(spin2["dailySpinResult"]["rewardId"], "table_tcg")
        self.assertEqual(spin2["dailySpinResult"]["streak"], 2)
        self.assertEqual(spin2["inventory"].get("table_tcg"), 1)

        # Place won table_tcg in room_edits and verify ownership persists cleanly across saves!
        new_placements = list(spin2["placements"]) + [
            {"instance": "won_tcg_table_1", "item": "table_tcg", "x": 6, "y": 6, "rot": 0, "surface": None}
        ]
        with patch.object(economy, "time", return_value=day2 + 10):
            edit_code, edited = self.post(
                "edit",
                auth,
                request_id="4" * 32,
                revision=spin2["revision"],
                placements=new_placements,
            )
        self.assertEqual(edit_code, 200)
        self.assertEqual(edited["inventory"].get("table_tcg"), 1)
        self.assertTrue(any(p["instance"] == "won_tcg_table_1" and p["item"] == "table_tcg" for p in edited["placements"]))

        # Day 3 (consecutive): force slice 4 (Pacote TCG -> tcg_booster_pack item in inventory, roll=700)
        day3 = base_day + 2 * 86400 + 500
        cards_before = sum(edited["collection"].values())
        gold_before_booster = edited["gold"]
        with patch.object(economy, "time", return_value=day3):
            sess = self.post("session", "test-A")[1]
            auth = "Bearer " + sess["token"]
        with patch.object(economy, "time", return_value=day3), patch.object(
            economy.secrets, "randbelow", side_effect=[700]
        ):
            code3, spin3 = self.post("edit", auth, dailySpin=True, request_id="5" * 32, revision=edited["revision"])
        self.assertEqual(code3, 200)
        self.assertEqual(spin3["dailySpinResult"]["sliceIndex"], 4)
        self.assertEqual(spin3["dailySpinResult"]["kind"], "booster")
        self.assertEqual(spin3["dailySpinResult"]["rewardId"], "tcg_booster_pack")
        self.assertEqual(spin3["dailySpinResult"]["streak"], 3)
        self.assertEqual(spin3["dailySpinResult"]["cards"], [])
        self.assertEqual(spin3["inventory"].get("tcg_booster_pack"), 1)
        self.assertEqual(sum(spin3["collection"].values()), cards_before)

        # Using tcg_booster_pack from inventory opens 5 cards on server with 0 Gold spent and consumes the item!
        with patch.object(economy, "time", return_value=day3 + 10):
            use_code, opened = self.post(
                "edit", auth, useBoosterItem=True, request_id="a" * 32, revision=spin3["revision"]
            )
        self.assertEqual(use_code, 200)
        self.assertEqual(len(opened["boosterPulls"]), 5)
        self.assertEqual(opened["gold"], gold_before_booster)
        self.assertNotIn("tcg_booster_pack", opened["inventory"])
        self.assertEqual(sum(opened["collection"].values()), cards_before + 5)
        self.assertEqual(opened["packsOpened"], 1)
        # Cannot use again when inventory has 0 booster packs
        with patch.object(economy, "time", return_value=day3 + 12):
            empty_code, _ = self.post(
                "edit", auth, useBoosterItem=True, request_id="b" * 32, revision=opened["revision"]
            )
        self.assertEqual(empty_code, 409)

        # Skip Day 4 -> on Day 5 streak resets to 0 before spin, and becomes 1 after spin (Jogo de UM slice 1, roll=350)
        day5 = base_day + 4 * 86400 + 500
        with patch.object(economy, "time", return_value=day5):
            sess = self.post("session", "test-A")[1]
            auth = "Bearer " + sess["token"]
        self.assertEqual((sess["dailySpin"]["canSpin"], sess["dailySpin"]["streak"]), (True, 0))
        with patch.object(economy, "time", return_value=day5), patch.object(
            economy.secrets, "randbelow", side_effect=[350]
        ):
            code5, spin5 = self.post("daily-spin", auth, request_id="6" * 32)
        self.assertEqual(code5, 200)
        self.assertEqual(spin5["dailySpinResult"]["sliceIndex"], 1)
        self.assertEqual(spin5["dailySpinResult"]["rewardId"], "game_uno")
        self.assertEqual(spin5["dailySpinResult"]["streak"], 1)
        self.assertEqual(spin5["inventory"].get("game_uno"), 1)

        # Day 6: Rare Full-Art Card slice 7 (Espada Vorpal Runada #080 FA -> s01_080@fullart, roll=995)
        day6 = base_day + 5 * 86400 + 500
        with patch.object(economy, "time", return_value=day6):
            sess = self.post("session", "test-A")[1]
            auth = "Bearer " + sess["token"]
        with patch.object(economy, "time", return_value=day6), patch.object(
            economy.secrets, "randbelow", side_effect=[995]
        ):
            code6, spin6 = self.post("daily-spin", auth, request_id="7" * 32)
        self.assertEqual(code6, 200)
        self.assertEqual(spin6["dailySpinResult"]["sliceIndex"], 7)
        self.assertEqual(spin6["dailySpinResult"]["kind"], "card")
        self.assertEqual(spin6["dailySpinResult"]["rewardId"], "s01_080@fullart")
        self.assertEqual(spin6["dailySpinResult"]["streak"], 2)
        self.assertGreaterEqual(spin6["collection"].get("s01_080@fullart", 0), 1)

    def test_tcg_online_casual_queue_ranked_403_relay_and_pair_cap(self):
        t0 = 1_760_000_000
        starter_deck = [
            cid
            for cid, cnt in sorted(economy.CATALOG["starter_deck"].items())
            for _ in range(cnt)
        ]
        self.assertEqual(len(starter_deck), 30)

        with patch.object(economy, "time", return_value=t0):
            s_a = self.post("session", "test-A")[1]
            s_b = self.post("session", "test-B")[1]
            auth_a = "Bearer " + s_a["token"]
            auth_b = "Bearer " + s_b["token"]

        # 1) Ranked mode is strictly rejected with 403 ranked_disabled
        with patch.object(economy, "time", return_value=t0):
            code_ranked, res_ranked = self.post(
                "tcg/online", auth_a, op="queue", mode="ranked", deck=starter_deck
            )
        self.assertEqual((code_ranked, res_ranked), (403, {"error": "ranked_disabled"}))

        # 2) Deck validation: unowned card -> 409, >3 copies of non-energy -> 400
        unowned_deck = ["s01_002"] + starter_deck[1:]
        quad_deck = ["s01_021"] * 4 + starter_deck[4:]
        with patch.object(economy, "time", return_value=t0):
            self.assertEqual(
                self.post("tcg/online", auth_a, op="queue", mode="casual", deck=unowned_deck)[0],
                409,
            )
            self.assertEqual(
                self.post("tcg/online", auth_a, op="queue", mode="casual", deck=quad_deck)[0],
                400,
            )
            self.assertEqual(
                self.post("tcg/online", auth_a, op="queue", mode="casual", deck=starter_deck[:29])[0],
                400,
            )

        # 3) Queue + cancel_queue
        with patch.object(economy, "time", return_value=t0):
            c1, q1 = self.post("tcg/online", auth_a, op="queue", mode="casual", deck=starter_deck)
            self.assertEqual((c1, q1["status"]), (200, "searching"))
            cc, qc = self.post("tcg/online", auth_a, op="cancel_queue")
            self.assertEqual((cc, qc["status"]), (200, "cancelled"))

        # 4) Pair A and B in Casual queue, verify Fog-of-War & server authority, finish & settle (+4 Gold), and test pair cap (<=2/h)
        gold_a = s_a["gold"]
        for win_idx in range(3):
            t_cur = t0 + win_idx * 120
            with patch.object(economy, "time", return_value=t_cur):
                ca, qa = self.post("tcg/online", auth_a, op="queue", mode="casual", deck=starter_deck)
                self.assertEqual((ca, qa["status"]), (200, "searching"))
                self.assertGreaterEqual(qa["queueCount"], 1)
                cb, qb = self.post("tcg/online", auth_b, op="queue", mode="casual", deck=starter_deck)
                self.assertEqual((cb, qb["status"], qb["seat"]), (200, "active", 1))
                match_id = qb["matchId"]
                # A picks up the matched assignment on next queue poll
                ca2, qa2 = self.post("tcg/online", auth_a, op="queue", mode="casual", deck=starter_deck)
                self.assertEqual((ca2, qa2["status"], qa2["seat"], qa2["matchId"]), (200, "active", 0, match_id))

                # Exploit #4 defense: seed and opponent 30-card deck MUST NOT be leaked in JSON!
                self.assertNotIn("seed", qa2)
                self.assertNotIn("seed", qb)
                self.assertNotIn("deck", qa2["p0"])
                self.assertNotIn("deck", qa2["p1"])
                self.assertEqual(len(qa2["myInitialHand"]), 5)
                self.assertEqual(len(qb["myInitialHand"]), 5)
                self.assertEqual(qa2["p1"]["initialDeckCount"], 25)

                # Out-of-turn action by seat 1 rejected with 409
                self.assertEqual(
                    self.post(
                        "tcg/online", auth_b, op="act", matchId=match_id, seq=0,
                        action={"kind": "end_turn", "actor": 1},
                    )[0],
                    409,
                )

                # Exploit #1 & #3 defense: invalid engine action (end_turn from Main stage, or ability on empty slot)
                # MUST be rejected with 409 and MUST NOT trust spoofed client winnerSeat / nextExpectedActor!
                self.assertEqual(
                    self.post(
                        "tcg/online", auth_a, op="act", matchId=match_id, seq=0,
                        action={"kind": "end_turn", "actor": 0}, winnerSeat=0,
                    )[0],
                    409,
                )
                self.assertEqual(
                    self.post(
                        "tcg/online", auth_a, op="act", matchId=match_id, seq=0,
                        action={"kind": "ability", "actor": 0, "a": 0},
                    )[0],
                    409,
                )

                # Seat 0 plays advance_stage (Main->Final since no ready attackers) + end_turn; spoofed winnerSeat=0 is IGNORED!
                c_act0, r_act0 = self.post(
                    "tcg/online", auth_a, op="act", matchId=match_id, seq=0,
                    action={"kind": "advance_stage", "actor": 0}, winnerSeat=0, nextExpectedActor=1,
                )
                self.assertEqual((c_act0, r_act0["status"], r_act0["expectedActor"], r_act0["turnStage"], r_act0["totalActions"]), (200, "active", 0, 2, 1))
                c_act1, r_act1 = self.post(
                    "tcg/online", auth_a, op="act", matchId=match_id, seq=1,
                    action={"kind": "end_turn", "actor": 0},
                )
                self.assertEqual((c_act1, r_act1["expectedActor"], r_act1["turnsPlayed"]), (200, 1, 1))
                # Draw redaction: seat 0 sees "__hidden__" for seat 1's private turn draw, seat 1 sees real card!
                self.assertEqual(r_act1["actions"][-1]["draws"][0]["card"], "__hidden__")

                # Seat 1 polls incremental actions since afterSeq=1 and sees their real drawn card!
                c_poll, r_poll = self.post("tcg/online", auth_b, op="poll", matchId=match_id, afterSeq=1)
                self.assertEqual((c_poll, len(r_poll["actions"]), r_poll["actions"][0]["kind"]), (200, 1, "end_turn"))
                self.assertTrue(r_poll["actions"][0]["draws"][0]["card"].startswith("s01_"))

                # Seat 1 concedes -> winnerSeat == 0
                c_conc, r_conc = self.post(
                    "tcg/online", auth_b, op="act", matchId=match_id, seq=2,
                    action={"kind": "concede", "actor": 1},
                )
                self.assertEqual((c_conc, r_conc["status"], r_conc["winnerSeat"]), (200, "finished", 0))

                # Settle both seats (idempotent on repeat calls!): +20 Gold win, +5 Gold loss (pair hourly cap = 2)
                expected_gold = 20 if win_idx < 2 else 0
                expected_loss_gold = 5 if win_idx < 2 else 0
                for _ in range(2):
                    cs_a, rs_a = self.post("tcg/online", auth_a, op="settle", matchId=match_id)
                    self.assertEqual((cs_a, rs_a["rewardGold"]), (200, expected_gold))
                gold_a += expected_gold
                self.assertEqual(rs_a["snapshot"]["gold"], gold_a)
                cs_b, rs_b = self.post("tcg/online", auth_b, op="settle", matchId=match_id)
                self.assertEqual((cs_b, rs_b["rewardGold"]), (200, expected_loss_gold))

        # Verify ledger description for tcg_online
        self.assertTrue(
            any(tx["description"] == "Duelo Online PSBox TCG (Casual)" for tx in rs_a["snapshot"]["transactions"])
        )

    def test_tcg_online_private_rooms_and_turn_timeout(self):
        t0 = 1_760_010_000
        starter_deck = [
            cid
            for cid, cnt in sorted(economy.CATALOG["starter_deck"].items())
            for _ in range(cnt)
        ]
        with patch.object(economy, "time", return_value=t0):
            s_a = self.post("session", "test-A")[1]
            s_b = self.post("session", "test-B")[1]
            auth_a = "Bearer " + s_a["token"]
            auth_b = "Bearer " + s_b["token"]

            # Create private room -> 4-digit numeric PIN for fast controller entry!
            cr, rr = self.post("tcg/online", auth_a, op="create_room", deck=starter_deck, targetXuid="456")
            self.assertEqual((cr, rr["status"], rr["seat"], len(rr["roomCode"])), (200, "waiting", 0, 4))
            self.assertTrue(rr["roomCode"].isdigit())
            room_code = rr["roomCode"]
            room_match = rr["matchId"]

            # Target friend sees 1-click incomingInvite via op="status"!
            cst, rst = self.post("tcg/online", auth_b, op="status")
            self.assertEqual((cst, rst["incomingInvite"]["roomCode"]), (200, room_code))

            # Host joining own room returns waiting status
            csame, rsame = self.post("tcg/online", auth_a, op="join_room", roomCode=room_code, deck=starter_deck)
            self.assertEqual((csame, rsame["status"], rsame["seat"]), (200, "waiting", 0))

            # Friend joins room -> active!
            cj, rj = self.post("tcg/online", auth_b, op="join_room", roomCode=room_code, deck=starter_deck)
            self.assertEqual((cj, rj["status"], rj["seat"], rj["matchId"]), (200, "active", 1, room_match))

            # Host polls and sees active room with 30s opening clock + 150s Chess Clock bank
            cp, rp = self.post("tcg/online", auth_a, op="poll", matchId=room_match, afterSeq=0)
            self.assertEqual((cp, rp["status"], rp["turnRemainingSec"], rp["myBankSec"]), (200, "active", 30, 150))
            self.assertIn("p1", rp)

            # Advance Round 1 (Seat 0 ends turn, Seat 1 ends turn -> turns_played == 2, Seat 0 ends turn -> Seat 1 active)
            self.post("tcg/online", auth_a, op="act", matchId=room_match, seq=0, action={"kind": "advance_stage", "actor": 0})
            self.post("tcg/online", auth_a, op="act", matchId=room_match, seq=1, action={"kind": "end_turn", "actor": 0})
            self.post("tcg/online", auth_b, op="act", matchId=room_match, seq=2, action={"kind": "advance_stage", "actor": 1})
            self.post("tcg/online", auth_b, op="act", matchId=room_match, seq=3, action={"kind": "end_turn", "actor": 1})
            self.post("tcg/online", auth_a, op="act", matchId=room_match, seq=4, action={"kind": "advance_stage", "actor": 0})
            self.post("tcg/online", auth_a, op="act", matchId=room_match, seq=5, action={"kind": "end_turn", "actor": 0})

        # Now let seat 1 idle past full timeout -> seat 0 wins by timeout and earns +4 Gold!
        with patch.object(economy, "time", return_value=t0 + 80):
            cp2, rp2 = self.post("tcg/online", auth_a, op="poll", matchId=room_match, afterSeq=0)
            self.assertEqual(
                (cp2, rp2["status"], rp2["winnerSeat"], rp2["finishReason"]),
                (200, "finished", 0, "timeout"),
            )
            cs, rs = self.post("tcg/online", auth_a, op="settle", matchId=room_match)
            self.assertEqual((cs, rs["rewardGold"], rs["snapshot"]["gold"]), (200, 20, s_a["gold"] + 20))

    def test_tcg_online_anti_roping_ready_check_disconnect_and_rematch(self):
        t0 = 1_760_020_000
        starter_deck = [
            cid
            for cid, cnt in sorted(economy.CATALOG["starter_deck"].items())
            for _ in range(cnt)
        ]
        with patch.object(economy, "time", return_value=t0):
            s_a = self.post("session", "test-A")[1]
            s_b = self.post("session", "test-B")[1]
            auth_a = "Bearer " + s_a["token"]
            auth_b = "Bearer " + s_b["token"]

            # 1) Ready Check flow (10s): B joins with readyCheck=True -> status='ready_check' until both accept!
            self.post("tcg/online", auth_a, op="queue", mode="casual", deck=starter_deck, readyCheck=True)
            _, qb = self.post("tcg/online", auth_b, op="queue", mode="casual", deck=starter_deck, readyCheck=True)
            self.assertEqual(qb["status"], "ready_check")
            mid = qb["matchId"]
            _, ra = self.post("tcg/online", auth_a, op="ready", matchId=mid)
            self.assertEqual((ra["status"], ra["myReady"], ra["oppReady"]), ("ready_check", True, False))
            _, rb = self.post("tcg/online", auth_b, op="ready", matchId=mid)
            self.assertEqual(rb["status"], "active")

            # 2) Auto-resume via op="status" returns activeMatch!
            _, st_a = self.post("tcg/online", auth_a, op="status")
            self.assertEqual(st_a["activeMatch"]["matchId"], mid)

            # 3) Mute traps toggle via op="set_trap_mode"
            _, mt_b = self.post("tcg/online", auth_b, op="set_trap_mode", matchId=mid, muteTraps=True)
            self.assertTrue(mt_b["muteTraps"])

        # 4) Rope Escalation: Seat 0 goes AFK on Turn 1 (30s) while Seat 1 stays connected polling ->
        #    Turn 1 auto-passes to Seat 1 (Seat 0 timeouts=1), Seat 1 passes back, Seat 0 gets 15s rope & forfeits on 2nd timeout!
        with patch.object(economy, "time", return_value=t0 + 15):
            self.post("tcg/online", auth_a, op="poll", matchId=mid)
            self.post("tcg/online", auth_b, op="poll", matchId=mid)
        with patch.object(economy, "time", return_value=t0 + 31):
            self.post("tcg/online", auth_a, op="poll", matchId=mid)
            _, p_b = self.post("tcg/online", auth_b, op="poll", matchId=mid)
            self.assertEqual((p_b["status"], p_b["expectedActor"], p_b["turnsPlayed"]), ("active", 1, 1))
            # Seat 1 passes turn back to Seat 0 -> Round 2 starts and Seat 0 now ONLY gets 15s escalated rope!
            self.post("tcg/online", auth_b, op="act", matchId=mid, seq=p_b["totalActions"], action={"kind": "advance_stage", "actor": 1})
            _, end_b = self.post("tcg/online", auth_b, op="act", matchId=mid, seq=p_b["totalActions"] + 1, action={"kind": "end_turn", "actor": 1})
            self.assertEqual((end_b["expectedActor"], end_b["turnsPlayed"], end_b["turnRemainingSec"]), (0, 2, 15))
        with patch.object(economy, "time", return_value=t0 + 42):
            self.post("tcg/online", auth_a, op="poll", matchId=mid)
            self.post("tcg/online", auth_b, op="poll", matchId=mid)
        with patch.object(economy, "time", return_value=t0 + 47):
            self.post("tcg/online", auth_a, op="poll", matchId=mid)
            _, win_b = self.post("tcg/online", auth_b, op="poll", matchId=mid)
            self.assertEqual((win_b["status"], win_b["winnerSeat"], win_b["finishReason"]), ("finished", 1, "timeout"))

            # 5) Rematch with automatic first-turn seat swap (old seat 1 -> new seat 0)!
            _, rem1 = self.post("tcg/online", auth_a, op="rematch", matchId=mid, deck=starter_deck)
            self.assertEqual((rem1["status"], rem1["myRematch"], rem1["oppRematch"]), ("finished", True, False))
            _, rem2 = self.post("tcg/online", auth_b, op="rematch", matchId=mid, deck=starter_deck)
            self.assertEqual((rem2["status"], rem2["seat"]), ("active", 0))
            rem_mid = rem2["matchId"]
            self.assertNotEqual(rem_mid, mid)
            _, rem_a_poll = self.post("tcg/online", auth_a, op="poll", matchId=rem_mid)
            self.assertEqual(rem_a_poll["seat"], 1)

        # 6) Silent disconnect (Alt+F4): Seat 1 (A) stops polling while Seat 0 (B) polls at +10s and +21s -> disconnect win in 20s!
        with patch.object(economy, "time", return_value=t0 + 57):
            _, recon_b = self.post("tcg/online", auth_b, op="poll", matchId=rem_mid)
            self.assertTrue(recon_b["opponentReconnecting"])
        with patch.object(economy, "time", return_value=t0 + 69):
            _, disc_b = self.post("tcg/online", auth_b, op="poll", matchId=rem_mid)
            self.assertEqual((disc_b["status"], disc_b["winnerSeat"], disc_b["finishReason"]), ("finished", 0, "disconnect"))


if __name__ == "__main__":
    unittest.main()
