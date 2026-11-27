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
        for change in (patch.dict(os.environ, PSBOX_ECONOMY_DB=self.db),
                       patch.object(economy, "verify_xbox", side_effect=lambda auth: {"test-A": "123", "test-B": "456"}[auth])):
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
        self.assertEqual(first["gold"], 1000)
        self.assertEqual(sum(first["inventory"].values()), 7)
        self.assertEqual(len(first["placements"]), 7)
        playmat = next(p for p in first["placements"] if p["item"] == "game_tcg")
        self.assertEqual(playmat["surface"], "table_wood")
        self.assertEqual(first["collection"], first["decks"][0]["cards"])
        self.assertEqual(sum(first["collection"].values()), 30)
        for now, gold in [(120, 1000), (160, 1001), (250, 1001), (295, 1001), (310, 1002)]:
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
                self.assertEqual((status, result["pokerReward"], result["gold"]), (200, 5, 1005))
            self.assertEqual(self.post("session", "test-A")[1]["gold"], 1005)
            self.assertEqual(self.post("session", "test-B")[1]["gold"], 1000)
            with patch.object(economy.secrets, "randbelow", return_value=match["pokerSeed"] - 1):
                status, other_match = self.post("poker", other, start=True)
            self.assertEqual(status, 200)
            self.assertNotEqual(other_match["pokerMatch"], key)
            for _ in range(2):
                status, result = self.post("poker", other, match=other_match["pokerMatch"], moves=winning_moves)
                self.assertEqual((status, result["pokerReward"], result["gold"]), (200, 5, 1005))
            self.assertEqual(self.post("session", "test-A")[1]["gold"], 1005)
            self.assertEqual(self.post("session", "test-B")[1]["gold"], 1005)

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
                self.assertEqual((status, result["kartReward"], result["gold"]), (200, 1, 1001))
            self.assertEqual(self.post("session", "test-A")[1]["gold"], 1001)
            self.assertEqual(self.post("session", "test-B")[1]["gold"], 1000)
            with patch.object(economy.secrets, "randbelow", return_value=match["kartSeed"] - 1):
                status, other_match = self.post("kart", other, difficulty=int(difficulty))
            self.assertEqual(status, 200)
            self.assertNotEqual(other_match["kartMatch"], key)
            for _ in range(2):
                status, result = self.post("kart", other, match=other_match["kartMatch"], replay="".join(chunks))
                self.assertEqual((status, result["kartReward"], result["gold"]), (200, 1, 1001))
            self.assertEqual(self.post("session", "test-A")[1]["gold"], 1001)
            self.assertEqual(self.post("session", "test-B")[1]["gold"], 1001)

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
            for _ in range(2):
                status, result = self.post("tcg", auth, match=key, moves=moves)
                self.assertEqual((status, result["tcgReward"], result["gold"]), (200, 2, 1002))
            self.assertEqual(self.post("session", "test-A")[1]["gold"], 1002)
            self.assertEqual(self.post("session", "test-B")[1]["gold"], 1000)
            with patch.object(economy.secrets, "randbelow", return_value=match["tcgSeed"] - 1):
                status, other_match = self.post("tcg", other, tier=int(tier), deck=deck)
            self.assertEqual(status, 200)
            self.assertNotEqual(other_match["tcgMatch"], key)
            for _ in range(2):
                status, result = self.post("tcg", other, match=other_match["tcgMatch"], moves=moves)
                self.assertEqual((status, result["tcgReward"], result["gold"]), (200, 2, 1002))
            self.assertEqual(self.post("session", "test-A")[1]["gold"], 1002)
            self.assertEqual(self.post("session", "test-B")[1]["gold"], 1002)

    def test_uno_server_replay_and_single_credit(self):
        first = self.post("session", "test-A")[1]
        second = self.post("session", "test-B")[1]
        auth = "Bearer " + first["token"]
        other = "Bearer " + second["token"]
        # Generated by UnoEngine on Linux with seed 5 and blue wildcards.
        moves = [[index, 1] for index in (5, 5, -1, 2, -1, 1, 3, 0, -1,
                                         2, 2, -1, 0, 0, -1, 0, 0)]
        with patch.object(economy.secrets, "randbelow", return_value=4):
            status, match = self.post("uno", auth, start=True)
        self.assertEqual((status, match["unoSeed"]), (200, 5))
        key = match["unoMatch"]
        self.assertEqual(self.post("uno", auth, start=True)[1]["unoMatch"], key)
        self.assertEqual(self.post("uno", other, match=key, moves=moves)[0], 409)
        self.assertEqual(self.post("uno", auth, match=key, moves=moves[:-1])[0], 400)
        self.assertEqual(self.post("uno", auth, match=key, moves=[[999, 0]])[0], 400)
        for _ in range(2):
            status, result = self.post("uno", auth, match=key, moves=moves)
            self.assertEqual((status, result["unoReward"], result["gold"]), (200, 5, 1005))
        self.assertEqual(self.post("session", "test-A")[1]["gold"], 1005)
        self.assertEqual(self.post("session", "test-B")[1]["gold"], 1000)

        with patch.object(economy.secrets, "randbelow", return_value=0):
            _, match = self.post("uno", auth, start=True)
        losing_moves = [[index, 1] for index in (0, -1, -1, 0, 2, -1, 0, 3,
                                                 0, 3, -1, -1, 1, 0, 1)]
        status, result = self.post("uno", auth, match=match["unoMatch"], moves=losing_moves)
        self.assertEqual((status, result["unoReward"], result["gold"]), (200, 0, 1005))

    def test_sales_are_account_scoped_and_idempotent(self):
        first = self.post("session", "test-A")[1]
        second = self.post("session", "test-B")[1]
        auth = "Bearer " + first["token"]
        other = "Bearer " + second["token"]

        def edit(revision, number, **payload):
            return self.post("edit", auth, revision=revision, request_id=f"{number:032x}", **payload)

        self.assertEqual(edit(0, 1, sale={"kind": "furn", "key": "chair_cafe"})[0], 409)
        status, state = edit(0, 2, cart=[{"kind": "furn", "key": "plant", "qty": 1}])
        self.assertEqual(status, 200)
        sale = {"kind": "furn", "key": "plant"}
        for _ in range(2):
            status, sold = edit(state["revision"], 3, sale=sale)
            self.assertEqual((status, sold["saleGold"], sold["gold"]), (200, 30, 970))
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
        ])
        self.assertEqual(status, 200)
        status, sold_card = edit(moved["revision"], 7, sale=sale)
        self.assertEqual(status, 200)
        self.assertGreater(sold_card["saleGold"], 0)
        restored = self.post("session", "test-A")[1]
        self.assertEqual(restored["collection"].get(card, 0), count - 1)
        self.assertEqual(restored["decks"][1]["order"], [card] * (count - 1))
        self.assertEqual(restored["gold"], 970 + sold_card["saleGold"])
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
            self.assertEqual(state["gold"], 1000)
            return "Bearer " + state["token"]

        first = login(100)
        self.assertEqual(post_at(140, "presence", first)["gold"], 1000)
        login(160)  # 20 seconds closed must not complete the first minute.
        login(190)
        second = login(9000)  # Long shutdown.
        self.assertEqual(post_at(9019, "presence", second)["gold"], 1000)
        self.assertEqual(post_at(9020, "presence", second)["gold"], 1001)

    def test_catalog_matches_linux_and_tcg(self):
        root = Path(__file__).resolve().parents[2]
        source = (root / "src/loft/loft_map.cpp").read_text()
        entries = re.findall(r'FurnitureSpec\{\s*"([^"]+)".*?Currency::Gold, LOFT_PRICE\((\w+), (\d+), \d+\)', source, re.S)
        self.assertTrue(all(item == price_id for item, price_id, _ in entries))
        self.assertEqual({item: int(price) for item, _, price in entries}, economy.CATALOG["prices"])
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
        self.assertEqual((status,paid["gold"],paid["inventory"]["plant"]),(200,940,1))
        self.assertEqual(self.post("edit",auth,**cart)[1]["gold"],940)
        rows = paid["placements"] + [dict(instance="plant1",item="plant",x=5,y=6,rot=1,surface=None)]
        decks = paid["decks"]
        decks[0]["cards"]["s01_096"] -= 1
        style = dict(paid["style"],wallColor=4281354091)
        edit = dict(revision=1,request_id="2"*32,placements=rows,decks=decks,activeDeck=0,style=style)
        self.assertEqual(self.post("edit",auth,**edit)[0],200)
        status, reopened = self.post("session","test-A")
        self.assertEqual((status,reopened["gold"],reopened["placements"],reopened["decks"],reopened["style"]),
                         (200,940,rows,decks,style))
        self.assertEqual(self.post("edit",auth,**dict(edit,request_id="3"*32))[0],409)
        invalid = dict(edit,revision=2,request_id="4"*32,cart=cart["cart"],
                       decks=[dict(name="Invalid",cards={"s01_999":1})])
        self.assertEqual(self.post("edit",auth,**invalid)[0],400)
        restored = self.post("session","test-A")[1]
        self.assertEqual((restored["gold"],restored["inventory"]["plant"],restored["revision"]),(940,1,2))
        self.assertEqual(self.post("session","test-B")[1]["gold"],1000)

    def test_booster_charges_once_and_persists(self):
        first = self.post("session", "test-A")[1]
        auth = "Bearer " + first["token"]
        order = dict(booster=True, request_id="b"*32, revision=first["revision"])
        status, bought = self.post("edit", auth, **order)
        self.assertEqual((status, bought["gold"], bought["packsOpened"]), (200, 950, 1))
        self.assertEqual(len(bought["boosterPulls"]), 5)
        self.assertEqual(sum(bought["collection"].values()), 35)
        energy = {card[0] for card in economy.CATALOG["booster"]["cards"] if card[2]}
        self.assertIn(bought["boosterPulls"][0]["card"].split("@")[0], energy)
        self.assertEqual(self.post("edit", auth, **order), (200, bought))
        reopened = self.post("session", "test-A")[1]
        self.assertEqual((reopened["gold"], reopened["collection"]), (950, bought["collection"]))
        with closing(sqlite3.connect(self.db)) as db, db:
            db.execute("INSERT INTO ledger VALUES(?,?,?)", ("123", "test-spend", -925))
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
                             {"credited": 100, "gold": 1100})
            self.assertEqual(economy.credit_kofi_test_event(db, event, now),
                             {"credited": 0, "gold": 1100})
            with self.assertRaises(ValueError):
                economy.credit_kofi_test_event(db, dict(event, kofi_transaction_id="test-" + "b"*32), now)
        self.assertEqual(self.post("presence", auth)[1]["gold"], 1100)
        self.assertEqual(self.post("presence", other)[1]["gold"], 1000)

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
            self.assertEqual(self.post("presence", auth)[1]["gold"], 1100)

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
            self.assertEqual(self.post("presence", auth)[1]["gold"], 2234)
            self.assertEqual(self.post("session", "test-B")[1]["gold"], 1000)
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
            self.assertEqual(self.post("presence", auth)[1]["gold"], 2234)
            self.assertEqual(self.post("session", "test-B")[1]["gold"], 1000)
            for amount in (99, 100001, True, 1.5):
                self.assertEqual(self.post("stripe/test-checkout", auth, request_id="b"*32, amountMinor=amount)[0], 400)
            with closing(sqlite3.connect(self.db)) as db, db:
                db.execute("INSERT INTO ledger VALUES('123','test-spend',-2000)")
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
            self.assertEqual(self.post("presence", auth)[1]["gold"], 1000)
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
        avatar = dict(bodyType="female", hairStyle="short", eyeStyle="classic",
                      mouthStyle="calm", outfitStyle="hoodie", pantsStyle="none",
                      shoeStyle="sneakers", accessoryStyle="none")
        avatar.update({name: 0xFFE2E8F0 for name in ("skinColor", "hairColor", "eyeColor",
            "outfitColor", "pantsColor", "shoeColor", "accessoryColor")})
        status, saved = self.post("edit", "Bearer " + first["token"],
                                  request_id="e"*32, revision=first["revision"], avatarConfig=avatar, xuid="456")
        self.assertEqual(status, 200)
        self.assertEqual(saved["avatarConfig"], avatar)
        self.assertEqual(self.post("session", "test-A")[1]["avatarConfig"], avatar)
        self.assertNotIn("avatarConfig", self.post("presence", "Bearer " + other["token"])[1])

    def test_shop(self):
        auth = "Bearer " + self.post("session", "test-A")[1]["token"]
        order = dict(item="game_poker", request_id="a"*32)
        with ThreadPoolExecutor(2) as pool:
            results=list(pool.map(lambda _:self.post("purchase", auth, **order),range(2)))
        for status, data in results:
            self.assertEqual((status,data["gold"],data["inventory"]["game_poker"]), (200,400,1))
        self.assertEqual(self.post("purchase", auth, item="arcade_kart", request_id="b"*32)[0],409)
        self.assertEqual(self.post("purchase", auth, item="game_uno", request_id="a"*32)[0],409)
        self.assertEqual(self.post("presence","Bearer invalid")[0],401)
        self.assertEqual(self.post("session","test-B")[1]["gold"],1000)


if __name__ == "__main__":
    unittest.main()
