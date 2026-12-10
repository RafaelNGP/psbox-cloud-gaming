import base64
from contextlib import closing
from io import BytesIO
import json
import os
from pathlib import Path
import re
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch
from urllib.parse import urlencode

import admin
import economy


class AdminTest(unittest.TestCase):
    def setUp(self):
        directory = self.enterContext(TemporaryDirectory())
        self.password = "local-test-password-at-least-24"
        self.enterContext(patch.dict(os.environ, {
            "PSBOX_LOFT_ADMIN_PASSWORD": self.password,
            "PSBOX_ECONOMY_DB": str(Path(directory) / "economy.sqlite"),
        }))
        self.enterContext(patch.object(admin, "time", return_value=1200))
        self.auth = "Basic " + base64.b64encode(f"loft-admin:{self.password}".encode()).decode()
        with closing(economy.open_db()) as db, db:
            economy.provision(db, "123", 1000)
            economy.provision(db, "456", 1000)
            db.execute("INSERT INTO admin_presence(xuid,gamertag) VALUES('123','<Player>')")
            db.execute("INSERT INTO sessions VALUES('session','123',3000)")
            economy.heartbeat(db, "123", "session", 1160)
            economy.heartbeat(db, "123", "session", 1180)

    def request(self, path, method="GET", query="", data=None, auth=None, app=admin.application, language="", extra_env=None):
        encoded = urlencode(data).encode() if data else b""
        response = []
        env = {
            "PATH_INFO": path, "QUERY_STRING": query, "REQUEST_METHOD": method,
            "HTTP_ACCEPT_LANGUAGE": language,
            "CONTENT_TYPE": "application/x-www-form-urlencoded;charset=UTF-8", "CONTENT_LENGTH": str(len(encoded)),
            "wsgi.input": BytesIO(encoded), "HTTP_AUTHORIZATION": self.auth if auth is None else auth,
        }
        if extra_env:
            env.update(extra_env)
        body = b"".join(app(env, lambda status, headers: response.extend((status, dict(headers)))))
        return int(response[0].split()[0]), response[1], body

    def form(self):
        status, _, page = self.request("/usuarios/123")
        self.assertEqual(status, 200)
        return {key: re.search(rb'name="' + key.encode() + rb'" value="([a-f0-9]+)"', page)[1].decode()
                for key in ("request_id", "csrf")}

    def test_recent_reports_defer_group_attachments_and_triage(self):
        groups = [dict(platform="PS5", release="1", kind="crash", stage="game", context=f"group-{i}",
                       first_seen=i, last_seen=i, occurrences=1) for i in range(22)]
        snapshot = dict(generated_at=1200, groups=groups)
        self.enterContext(patch.object(admin, "report_snapshot", return_value=snapshot))
        newest = admin.report_group_id(groups[-1])
        detail = f"/relatorios/grupo/{newest}"
        with patch.object(admin, "report_log_directory", side_effect=AssertionError("eager attachment lookup")):
            status, _, first = self.request("/relatorios")
            self.assertEqual(status, 200)
            self.assertEqual(first.count(b'href="/relatorios/grupo/'), 20)
            self.assertIn(detail.encode(), first)
            self.assertNotIn(b"textarea", first)
            _, _, second = self.request("/relatorios", query="pagina=2")
            self.assertEqual(second.count(b'href="/relatorios/grupo/'), 2)
            self.assertNotIn(detail.encode(), second)
            _, _, oldest = self.request("/relatorios", query="ordem=oldest")
            self.assertNotIn(detail.encode(), oldest)
            self.assertIn(b"ordem=oldest", oldest)
        self.assertEqual(self.request(detail, auth="")[0], 401)
        folder = admin.report_log_directory(newest)
        folder.mkdir(parents=True)
        log = folder / ("a" * 32 + ".log")
        log.write_text("test log")
        status, _, body = self.request(detail)
        self.assertEqual(status, 200)
        self.assertIn(b'textarea name="note"', body)
        self.assertIn(f"/relatorios/log/{newest}/{log.stem}".encode(), body)
        self.assertEqual(self.request("/relatorios/grupo/" + "0" * 64)[0], 404)

    def test_shop_follows_browser_language(self):
        status, headers, body = self.request("/loja", query="busca=plant", language="fr-CA,en;q=0.8")
        self.assertEqual((status, headers["Content-Language"]), (200, "fr"))
        self.assertIn(b'<html lang="fr">', body)
        self.assertIn(b"Masquer dans la boutique", body)
        self.assertIn(b"Prix de la boutique", body)
        self.assertIn(b'<html lang="pt-BR">', self.request("/loja", language="ja")[2])

    def test_private_presence_and_account_pages(self):
        self.assertEqual(self.request("/", auth="")[0], 401)
        self.assertEqual(self.request("/usuarios/123/avatar.png", auth="Bearer session")[0], 401)
        self.assertEqual(self.request("/usuarios/123", app=economy.application)[0], 404)
        status, headers, page = self.request("/", query="status=online")
        self.assertEqual(status, 200)
        self.assertEqual(headers["Cache-Control"], "no-store")
        self.assertIn(b"&lt;Player&gt;", page)
        self.assertIn(b"Chilling", page)
        self.assertIn(b'<meta http-equiv="refresh" content="60">', page)
        self.assertNotIn(b'http-equiv="refresh"', self.request("/usuarios/123")[2])
        self.assertNotIn(b"/usuarios/456", page)
        offline_page = self.request("/", query="status=offline")[2]
        self.assertIn(b'href="/usuarios/456"', offline_page)
        self.assertIn(b'<strong class="account-name">456</strong>', offline_page)
        self.assertEqual(self.request("/usuarios/999")[0], 404)
        with closing(admin.connect()) as db:
            self.assertEqual(db.execute("SELECT seconds,chilling_seconds FROM admin_presence").fetchone()[:], (20, 20))

    def test_gold_and_card_grants_are_atomic_idempotent_and_audited(self):
        path = "/usuarios/123/ajuste"
        gold = dict(self.form(), card="", amount="150", reason="<Repayment>")
        self.assertEqual(self.request(path, "POST", data=dict(gold, csrf="bad"))[0], 403)
        self.assertEqual(self.request("/usuarios/456/ajuste", "POST", data=gold)[0], 403)
        self.assertEqual(self.request(path, "POST", data=gold)[0], 303)
        self.assertEqual(self.request(path, "POST", data=gold)[0], 303)
        self.assertEqual(self.request(path, "POST", data=dict(gold, amount="350"))[0], 400)
        with closing(economy.open_db()) as db, db:
            economy.initial_state(db, "123")
        card = next(iter(admin.CARDS))
        cards = dict(self.form(), card=card, amount="2", reason="Compensação")
        self.assertEqual(self.request(path, "POST", data=dict(cards, card="unknown"))[0], 400)
        with closing(admin.connect(write=True)) as db, db:
            before = db.execute("SELECT quantity FROM collection WHERE xuid='123' AND card=?", (card,)).fetchone()
            db.execute("BEGIN IMMEDIATE")
            self.assertEqual(self.request(path, "POST", data=cards)[0], 503)
        self.assertEqual(self.request(path, "POST", data=cards)[0], 303)
        with closing(admin.connect()) as db:
            self.assertEqual(economy.balance(db, "123"), economy.STARTER_GOLD + 150)
            self.assertEqual(db.execute("SELECT COUNT(*) FROM admin_grants").fetchone()[0], 2)
            self.assertEqual(db.execute("SELECT revision FROM room_edits WHERE xuid='123'").fetchone()[0], 0)
            self.assertEqual(db.execute("SELECT COUNT(*) FROM ledger WHERE xuid='123'").fetchone()[0], 3)
            self.assertEqual(db.execute("SELECT quantity FROM collection WHERE xuid='123' AND card=?", (card,)).fetchone()[0],
                             (before[0] if before else 0) + 2)
        detail = self.request("/usuarios/123")[2]
        self.assertIn(b"&lt;Repayment&gt;", detail)
        self.assertIn(b"admin-grant:", detail)
        self.assertIn(b"0 / 100", detail)
        self.assertIn("Gold passivo diário (renova às 21h de Brasília)".encode(), detail)
        self.assertIn(b"+150", self.request("/")[2])

    def test_brasilia_midnight_rollover_and_visit_precision(self):
        from datetime import datetime, timezone
        epoch = datetime(2026, 12, 5, 2, 59, 59, tzinfo=timezone.utc).timestamp()
        self.assertEqual(admin.timestamp(epoch), "04/12/2026 23:59:59")
        self.assertEqual(admin.visit_hour(epoch), "04/12/2026 às 23h (Brasília)")
        self.assertEqual(admin.visit_hour(epoch + 1), "05/12/2026 às 00h (Brasília)")

    def test_loft_timeline_and_daily_economy(self):
        day = 1800000000 // 86400 * 86400
        with closing(economy.open_db()) as db, db:
            for offset, screen in ((0,"dashboard"), (1,"loft"), (21,"loft"), (22,"dashboard"),
                                   (23,"loft"), (84,"loft"), (85,"dashboard")):
                economy.heartbeat(db, "123", "session", day+offset, {"screen":screen})
            self.assertEqual(db.execute("SELECT created FROM loft_events WHERE kind='visit' ORDER BY id").fetchall(),
                             [(day+1,),(day+23,),(day+84,)])
            economy.purchase(db, "123", "plant", "7"*32, now=day+90)
            economy.purchase(db, "123", "plant", "7"*32, now=day+91)
            self.assertEqual(db.execute("SELECT COUNT(*) FROM loft_events WHERE kind='purchase'").fetchone()[0],1)
            db.executemany("INSERT INTO ledger VALUES('123',?,?,?)", [
                ("uno:older",4,day-7*86400), ("uno:recent",8,day-6*86400),
                ("uno:outside",16,day-30*86400)])
            eco = admin.economy_periods(db, {}, day+100)
            self.assertIn("<h3>Entradas de Gold</h3>", eco)
            self.assertIn("<td>Vitória no PSBox Cards (UNO)</td><td>8</td><td>12</td><td>100.0%</td>", eco)
            self.assertIn("<h3>Saídas de Gold</h3>", eco)
            self.assertIn("<td>Compra na Loja do Loft</td><td>150</td><td>150</td><td>100.0%</td>", eco)
            self.assertNotIn("Pacote inicial", eco)
            for won in (True, False):
                economy.record_match_finish(db, "123", "uno", day, day+100, won, 0)
            timeline = admin.user_timeline(db, "123", {})
            self.assertIn("Ganhou a partida", timeline)
            self.assertIn("Perdeu a partida", timeline)
            self.assertNotIn("primeira vez", timeline)
            self.assertIn(admin.visit_hour(day+84), admin.user_timeline(db,"123",{}))
            self.assertNotIn("plant",admin.user_timeline(db,"456",{}))

    def test_behavior_tracks_paid_items_and_actual_client_screen(self):
        with closing(economy.open_db()) as db, db:
            economy.initial_state(db, "123")
            db.execute("INSERT INTO ledger VALUES('123','grant:test',2000,1200)")
            cart = [{"kind": kind, "key": key, "qty": qty} for kind, key, qty in (
                ("furn", "plant", 2), ("wall", "brick", 1), ("outfit", "tee", 1),
                ("hair_color", "#EC4899", 1))]
            payload = dict(request_id="e" * 32, revision=0, cart=cart)
            economy.edit_account(db, "123", payload)
            economy.edit_account(db, "123", payload)
            economy.purchase(db, "456", "plant", "a" * 32)
            economy.heartbeat(db, "123", "session", 1200, {"screen": "dashboard", "appVersion": "1.9.3"})
        code, _, overview = self.request("/comportamento")
        self.assertEqual(code, 200)
        self.assertNotIn(b"/usuarios/123", overview)
        self.assertIn(b">3 \xc2\xb7 2 compradores</a>", overview)
        buyers = self.request("/comportamento/usuarios", query="tipo=compradores&chave=plant")[2]
        self.assertIn(b'/usuarios/123', buyers)
        self.assertIn(b'/usuarios/456', buyers)
        self.assertIn(b'Investimento em Gold', overview)
        with closing(economy.open_db()) as db, db:
            state = {}
            pulls = economy.open_booster(db, "123", "b" * 32, state, now=1200)
            self.assertEqual(db.execute("SELECT SUM(quantity) FROM pack_card_counts").fetchone()[0], len(pulls))
        owners = self.request("/comportamento/usuarios", query=urlencode(dict(tipo="colecao", chave=pulls[0]["card"])))[2]
        self.assertIn(b'/usuarios/123', owners)
        self.assertIn(b"<strong>1</strong><span>Dashboard do PSBox", overview)
        profile = self.request("/usuarios/123", query="compra=furniture&item=plant")[2]
        self.assertIn(b"<td>plant</td><td>2</td>", profile)
        with closing(economy.open_db()) as db, db:
            economy.heartbeat(db, "123", "session", 1201, {"screen": "loft", "appVersion": "1.9.3"})
            db.execute("UPDATE admin_presence SET activity='uno',activity_since=1201 WHERE xuid='123'")
        self.assertIn(b"<strong>1</strong><span>UNO", self.request("/comportamento")[2])
        with patch.object(admin, "time", return_value=1262):
            self.assertIn(b"<strong>0</strong><span>UNO", self.request("/comportamento")[2])
        self.assertEqual(self.request("/comportamento", auth="")[0], 401)

    def test_booster_set_filter_uses_pack_origin_and_counts_packs(self):
        with closing(economy.open_db()) as db, db:
            db.execute("INSERT INTO booster_sets VALUES('S02','Segunda coleção')")
            db.executemany("INSERT INTO booster_sales VALUES(?,?,?)",
                           [('123','S01',3), ('123','S02',1), ('456','S01',2)])
            db.executemany("INSERT INTO pack_card_counts VALUES(?,?,?)",
                           [('S01','s01_001',9), ('S02','s01_001',2)])
        page = self.request("/comportamento", query="colecao=S02")[2]
        self.assertIn("2 cópias".encode(), page)
        self.assertNotIn("11 cópias".encode(), page)
        self.assertIn("11 cópias".encode(), self.request("/comportamento")[2])
        buyers = self.request("/comportamento/usuarios", query="tipo=booster&chave=S02")[2]
        self.assertIn(b'/usuarios/123', buyers)
        self.assertNotIn(b'/usuarios/456', buyers)
        profile = self.request("/usuarios/123")[2]
        self.assertIn("Crônicas do Reino</td><td>3".encode(), profile)

    def test_shop_pagination_search_and_edit_return(self):
        items = sorted(economy.CATALOG["prices"])
        shown = []
        pages = (len(items) + admin.SHOP_ITEMS_PER_PAGE - 1) // admin.SHOP_ITEMS_PER_PAGE
        for number in range(1, pages + 1):
            status, _, body = self.request("/loja", query=f"pagina={number}")
            self.assertEqual(status, 200)
            shown.extend(item.decode() for item in re.findall(rb'<article class="shop-card" id="item-([^"]+)"', body))
        self.assertEqual(shown, items)
        item = items[-1]
        self.assertIn(f'id="item-{item}"'.encode(), self.request("/loja", query="busca=" + item)[2])
        status, headers, _ = self.request("/loja/visibilidade", "POST", data=dict(
            item=item, action="hide", pagina=str(pages),
            csrf=admin.visibility_token(self.password.encode(), item, "hide")))
        self.assertEqual(status, 303)
        query = headers["Location"].split("?", 1)[1].split("#", 1)[0]
        self.assertIn(b"Mostrar na loja", self.request("/loja", query=query)[2])

    def test_shop_price_quotes_and_restore(self):
        self.assertEqual(self.request("/loja", auth="")[0], 401)
        self.assertEqual(self.request("/loja", app=economy.application)[0], 404)

        def form():
            status, _, page = self.request("/loja", query="busca=plant")
            self.assertEqual(status, 200)
            return {key: re.search(rb'name="' + key.encode() + rb'" value="([a-f0-9]+)"', page)[1].decode()
                    for key in ("request_id", "csrf", "version")}

        def change(values, price, action="save"):
            return dict(values, item="plant", price=str(price), action=action)

        stale = form()
        default = economy.CATALOG["prices"]["plant"]
        new_price = default + 50
        payload = change(form(), new_price)
        self.assertEqual(self.request("/loja", "POST", data=dict(payload, csrf="bad"))[0], 403)
        self.assertEqual(self.request("/loja", "POST", data=dict(payload, price="0"))[0], 400)
        self.assertEqual(self.request("/loja", "POST", data=payload)[0], 303)
        self.assertEqual(self.request("/loja", "POST", data=payload)[0], 303)
        self.assertEqual(self.request("/loja", "POST", data=change(stale, default))[0], 409)
        with closing(economy.open_db()) as db:
            with db:
                economy.initial_state(db, "123")
            before = economy.snapshot(db, "123")
            self.assertEqual(before["shopPrices"], {"plant": new_price})
            cart = dict(request_id="d" * 32, revision=before["revision"],
                        cart=[dict(kind="furn", key="plant", qty=1, expectedUnitPrice=default)])
            with self.assertRaises(economy.Conflict), db:
                economy.edit_account(db, "123", cart)
            cart["cart"][0]["expectedUnitPrice"] = new_price
            with db:
                economy.edit_account(db, "123", cart)
            after = economy.snapshot(db, "123")
            self.assertEqual(before["gold"] - after["gold"], new_price)
            self.assertEqual(after["paid_prices"]["plant"], new_price)
            self.assertEqual(db.execute("SELECT COUNT(*) FROM shop_price_changes").fetchone()[0], 1)
        self.assertEqual(self.request("/loja", "POST", data=change(form(), new_price, "reset"))[0], 303)
        with closing(economy.open_db()) as db:
            self.assertEqual(economy.snapshot(db, "123")["shopPrices"], {})
            self.assertEqual(economy.shop_base_price(db, "plant"), default)

    def test_shop_sprite_and_visibility(self):
        item = "plant"
        self.assertIn(b'/loja/sprite/plant.png', self.request("/loja", query="busca=plant")[2])
        self.assertEqual(self.request("/loja/sprite/plant.png", auth="")[0], 401)
        with TemporaryDirectory() as directory, patch.object(admin, "ROOT", Path(directory)):
            folder = Path(directory) / "admin-assets" / "shop-sprites"
            folder.mkdir(parents=True)
            (folder / "plant.png").write_bytes(b"test sprite")
            status, headers, sprite = self.request("/loja/sprite/plant.png")
            self.assertEqual((status, headers["Content-Type"], sprite), (200, "image/png", b"test sprite"))
            self.assertEqual(self.request("/loja/sprite/unknown.png")[0], 404)

        def visibility(action, csrf=None):
            return self.request("/loja/visibilidade", "POST", data=dict(
                item=item, action=action,
                csrf=csrf or admin.visibility_token(self.password.encode(), item, action)))[0]

        self.assertEqual(visibility("hide", csrf="bad"), 403)
        self.assertEqual(visibility("hide"), 303)
        self.assertEqual(visibility("hide"), 303)
        self.assertIn(b"Mostrar na loja", self.request("/loja", query="busca=plant")[2])
        with closing(economy.open_db()) as db:
            with db:
                economy.initial_state(db, "123")
            before = economy.snapshot(db, "123")
            self.assertEqual(before["shopHiddenItems"], {item: True})
            cart = dict(request_id="e" * 32, revision=before["revision"],
                        cart=[dict(kind="furn", key=item, qty=1)])
            with self.assertRaises(economy.Conflict), db:
                economy.edit_account(db, "123", cart)
            with self.assertRaises(economy.Conflict), db:
                economy.purchase(db, "123", item, "f" * 32)
            self.assertEqual(economy.snapshot(db, "123")["inventory"], before["inventory"])
            self.assertEqual(visibility("show"), 303)
            self.assertEqual(economy.snapshot(db, "123")["shopHiddenItems"], {})
            with db:
                economy.edit_account(db, "123", cart)
            self.assertEqual(economy.snapshot(db, "123")["inventory"].get(item, 0),
                             before["inventory"].get(item, 0) + 1)

    def test_activity_tracks_start_and_settlement(self):
        def submit(endpoint, when, payload):
            with patch.object(economy, "time", return_value=when):
                response = []
                data = json.dumps(payload).encode()
                content = b"".join(economy.application({
                    "PATH_INFO": "/v1/" + endpoint, "REQUEST_METHOD": "POST",
                    "CONTENT_LENGTH": str(len(data)), "wsgi.input": BytesIO(data),
                    "HTTP_AUTHORIZATION": "Bearer " + "game-test",
                }, lambda status, _: response.append(status)))
                self.assertEqual(response, ["200 OK"])
                return json.loads(content)

        with closing(economy.open_db()) as db, db:
            token = economy.digest("game-test")
            db.execute("INSERT INTO sessions VALUES(?,'123',3000)", (token,))
            db.execute("INSERT INTO session_presence VALUES(?,1180)", (token,))
        match = submit("uno", 1182, {"start": True})["unoMatch"]
        submit("presence", 1200, {})
        self.assertIn(b"UNO", self.request("/usuarios/123")[2])
        with patch.object(economy, "replay_uno", return_value=1):
            submit("uno", 1201, {"match": match, "moves": []})
        with closing(admin.connect()) as db:
            self.assertEqual(db.execute("SELECT activity,uno_seconds FROM admin_presence WHERE xuid='123'").fetchone()[:],
                             (None, 20))
            self.assertEqual(db.execute("SELECT starts FROM admin_activity WHERE xuid='123' AND game='uno'").fetchone()[0], 1)

    def test_admin_healthz_readonly_pragmas_and_stdlib_avatar_cache(self):
        import admin_avatar
        import sqlite3

        # Unauthenticated /healthz works for GET and HEAD.
        self.assertEqual(self.request("/healthz", auth="")[0::2], (200, b"ok"))
        self.assertEqual(self.request("/healthz", "HEAD", auth="")[0::2], (200, b""))

        # Read-only URI enforcement + low-memory PRAGMAs on admin.connect().
        with closing(admin.connect(write=False)) as ro_db:
            self.assertEqual(ro_db.execute("PRAGMA temp_store").fetchone()[0], 2)
            self.assertEqual(ro_db.execute("PRAGMA cache_size").fetchone()[0], -8000)
            self.assertEqual(ro_db.execute("PRAGMA busy_timeout").fetchone()[0], 2000)
            with self.assertRaises(sqlite3.OperationalError):
                ro_db.execute("DELETE FROM accounts")
        with closing(admin.connect(write=True)) as rw_db:
            self.assertEqual(rw_db.execute("PRAGMA busy_timeout").fetchone()[0], 0)
            self.assertEqual(rw_db.execute("PRAGMA synchronous").fetchone()[0], 1)

        # Every bundled frontal sprite decodes via stdlib PNG decoder (zero Pillow dependency) and LRU caches hits.
        self.assertNotIn("PIL", admin_avatar.__dict__)
        repo_avatar_dir = Path(__file__).resolve().parents[2] / "assets" / "loft" / "sprites" / "avatar"
        sprite_files = sorted(repo_avatar_dir.rglob("*_f_idle.png"))
        self.assertGreater(len(sprite_files), 0)
        with TemporaryDirectory() as flat_dir:
            flat_path = Path(flat_dir)
            for sprite_file in sprite_files:
                raw = sprite_file.read_bytes()
                size, rgba = admin_avatar._decode_png_rgba(raw)
                self.assertEqual((size, len(rgba)), ((64, 64), 64 * 64 * 4))
                (flat_path / sprite_file.name).write_bytes(raw)
            with patch.object(admin_avatar, "SPRITES", flat_path):
                admin_avatar.sprite.cache_clear()
                admin_avatar.render.cache_clear()
                cfg_cap = dict(economy.STARTER_AVATAR, accessoryStyle="cap", accessoryColor=0xFF2626DC)
                png1 = admin_avatar.portrait(cfg_cap)
                png2 = admin_avatar.portrait(cfg_cap)
                self.assertEqual(png1, png2)
                self.assertGreaterEqual(admin_avatar.render.cache_info().hits, 1)
                size, out_rgba = admin_avatar._decode_png_rgba(png1)
                self.assertEqual(size, (64, 64))
                self.assertTrue(any(out_rgba[3::4]))
            admin_avatar.sprite.cache_clear()
            admin_avatar.render.cache_clear()

        # Static asset LRU cache serves CSS/JS without re-reading disk on cache hit.
        admin._read_cached_bytes.cache_clear()
        self.assertEqual(self.request("/estilo.css")[0], 200)
        self.assertEqual(self.request("/estilo.css")[0], 200)
        self.assertGreaterEqual(admin._read_cached_bytes.cache_info().hits, 1)

    def test_dashboard_platforms_subscriptions_streaming_filters_and_i18n(self):
        with closing(economy.open_db()) as db, db:
            economy.provision(db, "789", 1000)
            db.execute("INSERT INTO sessions VALUES('sess-ps5','123',3000)")
            db.execute("INSERT INTO sessions VALUES('sess-deck','789',3000)")
            db.execute("INSERT INTO session_presence VALUES('sess-deck',1140)")
            economy.heartbeat(db, "123", "session", 1195, {
                "platform": "PS5",
                "subscription": "ultimate",
                "activity": "streaming",
                "streamGame": "Fortnite <Zero Build>",
            })
            economy.heartbeat(db, "789", "sess-deck", 1190, {
                "platform": "Steam Deck",
                "subscription": "free",
            })

        status, _, overview = self.request("/")
        self.assertEqual(status, 200)
        self.assertIn(b"plat-ps5\">PS5</span>", overview)
        self.assertIn(b"plat-deck\">Steam Deck</span>", overview)
        self.assertIn(b"sub-ultimate\">Ultimate</span>", overview)
        self.assertIn(b"sub-free\">Free</span>", overview)
        self.assertIn(b"Transmitindo: Fortnite &lt;Zero Build&gt;", overview)
        self.assertNotIn(b"Transmitindo agora", overview)
        self.assertNotIn(b"ao vivo", overview)
        self.assertIn("Usuários cadastrados".encode(), overview)
        self.assertIn("Plataforma com mais pessoas online agora".encode(), overview)
        self.assertIn(b"PS5 (1)", overview)
        self.assertIn(b"1 jogando", overview)
        self.assertIn(b"0 nos minigames", overview)
        self.assertIn(b"1 online", overview)

        # Platform, subscription, and live-streaming filters narrow down results accurately.
        ps5_only = self.request("/", query="plataforma=PS5")[2]
        self.assertIn(b"/usuarios/123", ps5_only)
        self.assertNotIn(b"/usuarios/789", ps5_only)
        self.assertNotIn(b"/usuarios/456", ps5_only)

        free_only = self.request("/", query="assinatura=free")[2]
        self.assertIn(b"/usuarios/789", free_only)
        self.assertNotIn(b"/usuarios/123", free_only)

        streaming_only = self.request("/", query="status=streaming")[2]
        self.assertIn(b"/usuarios/123", streaming_only)
        self.assertNotIn(b"/usuarios/789", streaming_only)

        unreported_plat = self.request("/", query="plataforma=sem-plataforma")[2]
        self.assertIn(b"/usuarios/456", unreported_plat)
        self.assertNotIn(b"/usuarios/123", unreported_plat)

        # Player detail page shows platform, subscription, live game, and streaming time.
        detail = self.request("/usuarios/123")[2]
        self.assertIn(b"plat-ps5\">PS5</span>", detail)
        self.assertIn(b"sub-ultimate\">Ultimate</span>", detail)
        self.assertIn(b"Transmitindo: Fortnite &lt;Zero Build&gt;", detail)
        self.assertIn(b"Tempo em transmiss\xc3\xa3o", detail)

        # Verify translations across all 6 supported dashboard languages.
        expected_i18n = {
            "pt-BR": ("Usuários cadastrados", "Plataforma com mais pessoas online agora", "1 jogando", "0 nos minigames", "Transmitindo: Fortnite"),
            "en": ("Registered users", "Top platform online now", "1 playing", "0 in minigames", "Streaming: Fortnite"),
            "es": ("Usuarios registrados", "Plataforma con más personas en línea ahora", "1 jugando", "0 en minijuegos", "Transmitiendo: Fortnite"),
            "fr": ("Utilisateurs inscrits", "Plateforme avec le plus de joueurs en ligne", "1 en jeu", "0 dans les mini-jeux", "En streaming: Fortnite"),
            "de": ("Registrierte Nutzer", "Plattform mit den meisten Nutzern online", "1 spielen", "0 in Minispielen", "Streamt: Fortnite"),
            "it": ("Utenti registrati", "Piattaforma con più persone online ora", "1 in gioco", "0 nei minigiochi", "In streaming: Fortnite"),
        }
        for lang_code, needles in expected_i18n.items():
            _, headers, localized = self.request("/", language=lang_code)
            self.assertEqual(headers["Content-Language"], lang_code)
            for needle in needles:
                self.assertIn(needle.encode(), localized)

    def test_minigame_duration_dashboard_metrics_legacy_db_and_i18n(self):
        with closing(economy.open_db()) as db, db:
            # Player 123: UNO 2 finishes (120s + 150s = 270s -> avg 2m 15s, 1 win, +5 Gold -> 2.5 Gold/partida, 66.7 Gold/h)
            economy.record_match_finish(db, "123", "uno", 1000, 1120, True, 5, 120)
            economy.record_match_finish(db, "123", "uno", 1200, 1350, False, 0, 150)
            db.execute("UPDATE admin_activity SET starts=3 WHERE xuid='123' AND game='uno'")
            db.execute("UPDATE admin_presence SET activity='uno', activity_since=1190 WHERE xuid='123'")
            # Player 456: Kart 1 finish (210s -> 3m 30s, +10 Gold), TCG 1 start & 0 finishes -> shows '—'
            economy.record_match_finish(db, "456", "kart", 1000, 1210, True, 10, 210)
            db.execute("INSERT INTO admin_activity(xuid, game, starts) VALUES('456', 'tcg', 1)")

        status, _, overview = self.request("/")
        self.assertEqual(status, 200)
        self.assertIn("média 2m 15s".encode(), overview)
        self.assertIn(b"<strong>2m 15s</strong><small>2m 00s \xe2\x80\x93 2m 30s</small>", overview)
        self.assertIn(b"<td>3</td>", overview)
        self.assertIn(b"<td>1</td>", overview)
        self.assertNotIn(b"2 / 3", overview)
        self.assertNotIn(b"0 / 1", overview)
        self.assertNotIn("Concluídas / iniciadas".encode(), overview)
        self.assertNotIn("Vitórias".encode(), overview)
        self.assertNotIn(b"1 (50%)", overview)
        self.assertIn(b"1 nos minigames", overview)
        self.assertIn(b"1 jogando", overview)
        self.assertIn(b"2.5 Gold", overview)
        self.assertIn(b"66.7 Gold/h", overview)
        self.assertIn(b"<strong>3m 30s</strong>", overview)

        # Individual player page (/usuarios/123) shows raw match count and omits Wins column.
        status_u, _, detail_123 = self.request("/usuarios/123")
        self.assertEqual(status_u, 200)
        self.assertIn(b'id="minigames"', detail_123)
        self.assertIn(b"<strong>2m 15s</strong><small>2m 00s \xe2\x80\x93 2m 30s</small>", detail_123)
        self.assertIn(b"<td>3</td>", detail_123)
        self.assertNotIn(b"2 / 3", detail_123)
        self.assertNotIn("Vitórias".encode(), detail_123)
        self.assertNotIn(b"<strong>3m 30s</strong>", detail_123)

        # Verify all 6 languages translate minigame telemetry headers cleanly.
        i18n_headers = {
            "pt-BR": ("Tempo médio de partida", "<th>Partidas</th>", "Gold/hora efetivo", "média 2m 15s"),
            "en": ("Avg. match duration", "<th>Matches</th>", "Effective Gold/h", "avg 2m 15s"),
            "es": ("Tiempo medio por partida", "<th>Partidas</th>", "Gold/h efectivo", "media 2m 15s"),
            "fr": ("Durée moyenne de partie", "<th>Parties</th>", "Gold/h effectif", "moy. 2m 15s"),
            "de": ("Ø Spieldauer", "<th>Partien</th>", "Effektiv Gold/Std.", "Ø 2m 15s"),
            "it": ("Durata media partita", "<th>Partite</th>", "Gold/h effettivo", "media 2m 15s"),
        }
        for lang_code, phrases in i18n_headers.items():
            _, hdrs, body = self.request("/", language=lang_code)
            self.assertEqual(hdrs["Content-Language"], lang_code)
            for phrase in phrases:
                self.assertIn(phrase.encode(), body)

        # Read-only legacy DB without new admin_activity columns OR room_edits still renders 200 OK with graceful fallback.
        import sqlite3
        with TemporaryDirectory() as legacy_dir:
            legacy_db = Path(legacy_dir) / "legacy_ro.sqlite"
            with closing(sqlite3.connect(legacy_db)) as db:
                db.executescript("""
                    CREATE TABLE accounts (xuid TEXT PRIMARY KEY, last_seen INTEGER NOT NULL, remainder INTEGER NOT NULL DEFAULT 0);
                    CREATE TABLE admin_presence (
                        xuid TEXT PRIMARY KEY, gamertag TEXT, last_seen INTEGER NOT NULL DEFAULT 0,
                        seconds INTEGER NOT NULL DEFAULT 0, activity TEXT, activity_since INTEGER, match_id TEXT,
                        chilling_seconds INTEGER NOT NULL DEFAULT 0, uno_seconds INTEGER NOT NULL DEFAULT 0,
                        poker_seconds INTEGER NOT NULL DEFAULT 0, kart_seconds INTEGER NOT NULL DEFAULT 0,
                        tcg_seconds INTEGER NOT NULL DEFAULT 0
                    );
                    CREATE TABLE admin_activity (xuid TEXT NOT NULL, game TEXT NOT NULL, starts INTEGER NOT NULL, PRIMARY KEY(xuid,game));
                    CREATE TABLE admin_grants (request_id TEXT PRIMARY KEY, xuid TEXT NOT NULL, kind TEXT NOT NULL, card TEXT, amount INTEGER NOT NULL, reason TEXT NOT NULL, created INTEGER NOT NULL);
                    CREATE TABLE ledger (xuid TEXT NOT NULL, ref TEXT NOT NULL, delta INTEGER NOT NULL, created INTEGER NOT NULL DEFAULT 0, PRIMARY KEY(xuid, ref));
                    CREATE TABLE collection (xuid TEXT NOT NULL, card TEXT NOT NULL, quantity INTEGER NOT NULL, PRIMARY KEY(xuid,card));
                """)
                db.execute("INSERT INTO accounts VALUES('123', 1000, 0)")
                db.execute("INSERT INTO admin_presence(xuid, gamertag, last_seen, seconds) VALUES('123', 'LegacyUser', 1190, 60)")
                db.execute("INSERT INTO admin_activity VALUES('123', 'uno', 4)")
                db.commit()
            with patch.dict(os.environ, {"PSBOX_ECONOMY_DB": str(legacy_db)}):
                s_ov, _, b_ov = self.request("/")
                s_dt, _, b_dt = self.request("/usuarios/123")
                s_av, h_av, _ = self.request("/usuarios/123/avatar.png")
                self.assertEqual((s_ov, s_dt, s_av, h_av["Content-Type"]), (200, 200, 200, "image/png"))
                self.assertIn(b"<td>4</td>", b_ov)
                self.assertIn(b"<td>4</td>", b_dt)
                self.assertIn(b"<strong>\xe2\x80\x94</strong><span>Plataforma com mais pessoas online agora</span>", b_ov)

    def test_clickable_account_cards_no_pagination_inline_avatars_and_o1_queries(self):
        import admin_avatar

        def count_overview_queries():
            statements = []
            orig_connect = admin.connect

            def traced_connect(write=False):
                conn = orig_connect(write=write)
                conn.set_trace_callback(statements.append)
                return conn

            with patch.object(admin, "connect", side_effect=traced_connect):
                status, headers, body = self.request("/")
            self.assertEqual(status, 200)
            return len(statements), headers, body

        # Baseline query count with small DB (2 accounts from setUp + 3 more = 5 accounts).
        with closing(economy.open_db()) as db, db:
            for idx in range(3):
                economy.provision(db, f"500{idx}", 1000)
        queries_5, _, _ = count_overview_queries()
        self.assertLessEqual(queries_5, 16)

        # Populate up to 120 accounts (> old PAGE_SIZE=50), 8 PS5 online, 3 minigame players, custom & shared avatars.
        custom_avatar = dict(economy.STARTER_AVATAR, accessoryStyle="cap", accessoryColor=0xFF2626DC)
        with closing(economy.open_db()) as db, db:
            for i in range(115):
                xuid = f"900{i:03d}"
                economy.provision(db, xuid, 1000)
                if i < 8:
                    act = ("tcg", "uno", "kart", "poker", "streaming", None, None, None)[i]
                    stream_game = "Halo Infinite" if act == "streaming" else None
                    db.execute(
                        """INSERT INTO admin_presence(xuid, gamertag, last_seen, seconds, activity, activity_since, platform, subscription, stream_game)
                           VALUES(?, ?, 1195, 300, ?, 1190, 'PS5', 'ultimate', ?)""",
                        (xuid, f"PS5Hero{i}", act, stream_game),
                    )
                elif i < 10:
                    db.execute(
                        """INSERT INTO admin_presence(xuid, gamertag, last_seen, seconds, platform, subscription)
                           VALUES(?, ?, 1192, 120, 'Steam Deck', 'pc')""",
                        (xuid, f"DeckPlayer{i}"),
                    )
                elif i < 20:
                    db.execute(
                        """INSERT INTO admin_presence(xuid, gamertag, last_seen, seconds, platform)
                           VALUES(?, ?, 900, 60, 'PS4')""",
                        (xuid, f"OfflineVet{i}"),
                    )
                if i % 40 == 0:
                    economy.initial_state(db, xuid)
                    db.execute(
                        "UPDATE room_edits SET state=? WHERE xuid=?",
                        (json.dumps({"avatarConfig": custom_avatar}), xuid),
                    )

        admin._layers_from_avatar_json.cache_clear()
        admin_avatar.render.cache_clear()
        queries_120, headers_120, body_120 = count_overview_queries()

        # O(1) SQL queries: query count does not scale with 120 accounts, and warm-cache hit uses even fewer queries!
        self.assertLessEqual(queries_120, queries_5 + 1)
        queries_warm, _, _ = count_overview_queries()
        self.assertLessEqual(queries_warm, queries_5)

        # CSP permits self & data: avatars; zero /usuarios/<xuid>/avatar.png N+1 storm URLs on overview; legacy route still works.
        self.assertIn("img-src 'self' data:", headers_120["Content-Security-Policy"])
        self.assertNotIn(b"/avatar.png", body_120)
        self.assertEqual(self.request("/usuarios/123/avatar.png")[0:2][0], 200)

        card_pattern = rb'<a class="account-card[^"]*" href="/usuarios/([0-9]+)">'
        cards = re.findall(card_pattern, body_120)
        self.assertEqual(len(cards), 50)
        self.assertIn("Próxima página".encode(), body_120)
        second = self.request("/", query="pagina=2")[2]
        third = self.request("/", query="pagina=3")[2]
        all_cards = cards + re.findall(card_pattern, second) + re.findall(card_pattern, third)
        self.assertEqual(len(all_cards), 120)
        self.assertEqual(len(set(all_cards)), 120)
        self.assertNotIn("Próxima página".encode(), third)
        self.assertEqual(re.findall(card_pattern, self.request("/", query="q=900114")[2]), [b"900114"])
        online = re.findall(rb'<a class="account-card is-online" href="/usuarios/([0-9]+)">', body_120)
        self.assertEqual(cards[:len(online)], online)
        self.assertGreater(len(online), 0)
        avatar_imgs = re.findall(rb'<img src="(/avatar/[a-f0-9]{16}\.png)" width="64" height="64" alt="" loading="lazy" decoding="async">', body_120)
        self.assertEqual(len(avatar_imgs), 50)
        unique_avatar_urls = set(avatar_imgs)
        self.assertEqual(len(unique_avatar_urls), 2)  # 117 starter + 3 custom cap avatars!
        for url_bytes in unique_avatar_urls:
            st_av, hdr_av, png_av = self.request(url_bytes.decode())
            self.assertEqual(st_av, 200)
            self.assertEqual(hdr_av["Content-Type"], "image/png")
            self.assertIn("immutable", hdr_av["Cache-Control"])
            self.assertTrue(png_av.startswith(b"\x89PNG\r\n\x1a\n"))

        # Verify top-row metrics and rich card activity indicators.
        self.assertIn(b"<strong>120</strong><span>Usu\xc3\xa1rios cadastrados</span>", body_120)
        self.assertIn(b"4 nos minigames", body_120)
        self.assertIn(b"<strong>PS5 (8)</strong><span>Plataforma com mais pessoas online agora</span>", body_120)
        self.assertIn("● Jogando TCG".encode(), body_120)
        self.assertIn("● Transmitindo: Halo Infinite".encode(), body_120)
        self.assertIn("● Tela não informada".encode(), body_120)
        self.assertIn("Offline · visto 31/12/1969 21:15:00".encode(), body_120)
        self.assertIn(f"{economy.STARTER_GOLD:,} Gold".encode(), body_120)

    def test_weekly_showcase_ledger_i18n_in_all_6_languages(self):
        with closing(economy.open_db()) as db, db:
            economy.provision(db, "123", 100)
            db.execute("INSERT INTO ledger(xuid, ref, delta, created) VALUES('123', 'admin-grant:seed', 300, 110)")
            res = economy.buy_weekly_card(db, "123", "f" * 32, 2, now=1764547200)
            self.assertEqual(res["price"], 250)

        expected_labels = {
            "pt-BR": "Carta da Vitrine Semanal TCG",
            "en": "Weekly TCG Showcase Card",
            "es": "Carta de la Vitrina Semanal TCG",
            "fr": "Carte de la Vitrine Hebdo TCG",
            "de": "Karte der TCG-Wochenvitrine",
            "it": "Carta della Vetrina Settimanale TCG",
        }
        for lang, label in expected_labels.items():
            status, _, body = self.request("/usuarios/123", language=lang)
            self.assertEqual(status, 200)
            self.assertIn(label.encode("utf-8"), body)

    def test_feedback_admin_listing_escaping_archiving_and_i18n(self):
        with closing(economy.open_db()) as db, db:
            db.execute("UPDATE admin_presence SET platform='PS5' WHERE xuid='123'")
            economy.submit_feedback(
                db, "123", "fb_admin_001",
                {"category": "bug", "message": "Erro <script>alert(1)</script> na TV", "release": "v1.9.3"},
                now=1190,
            )
            economy.submit_feedback(
                db, "456", "fb_admin_002",
                {"category": "suggestion", "message": "Mais tapetes neon no Loft!", "gamertag": "BetaTag", "platform": "Steam Deck"},
                now=1195,
            )

        # Overview shows open feedback counter without leaking offline user links on filtered views
        status_home, _, home_body = self.request("/", query="status=online")
        self.assertEqual(status_home, 200)
        self.assertIn("2 em aberto".encode(), home_body)
        self.assertNotIn(b"/usuarios/456", home_body)

        # Dedicated /feedback page shows both open feedbacks, escapes HTML, links to /usuarios/<xuid>, shows platform badges
        status_fb, _, fb_body = self.request("/feedback")
        self.assertEqual(status_fb, 200)
        self.assertIn(b"&lt;script&gt;alert(1)&lt;/script&gt;", fb_body)
        self.assertNotIn(b"<script>alert(1)</script>", fb_body)
        self.assertIn(b'href="/usuarios/123"', fb_body)
        self.assertIn(b'href="/usuarios/456"', fb_body)
        self.assertIn(b"Steam Deck", fb_body)
        self.assertIn(b"v1.9.3", fb_body)

        # User detail page /usuarios/123 shows that player's feedback and keeps grant form working
        status_u, _, user_body = self.request("/usuarios/123")
        self.assertEqual(status_u, 200)
        self.assertIn(b"Feedbacks enviados", user_body)
        self.assertIn(b"&lt;script&gt;alert(1)&lt;/script&gt;", user_body)
        self.assertNotIn(b"Mais tapetes neon", user_body)

        # Archive feedback #1 via POST /feedback with CSRF validation
        m = re.search(
            rb'<form method="post" action="/feedback" class="inline-form">'
            rb'<input type="hidden" name="id" value="1">'
            rb'<input type="hidden" name="action" value="archived">'
            rb'<input type="hidden" name="return_to" value="([^"]+)">'
            rb'<input type="hidden" name="csrf" value="([a-f0-9]+)">',
            fb_body,
        )
        self.assertIsNotNone(m)
        ret_to, csrf_tok = m[1].decode(), m[2].decode()
        self.assertEqual(
            self.request("/feedback", "POST", data={"id": "1", "action": "archived", "return_to": ret_to, "csrf": "bad"})[0],
            403,
        )
        st_post, hdr_post, _ = self.request(
            "/feedback", "POST", data={"id": "1", "action": "archived", "return_to": ret_to, "csrf": csrf_tok}
        )
        self.assertEqual(st_post, 303)
        self.assertTrue(hdr_post["Location"].startswith("/feedback?"))

        # Open filter now shows only #2; archived filter shows #1
        _, _, open_after = self.request("/feedback", query="estado=open")
        self.assertNotIn(b"alert(1)", open_after)
        self.assertIn(b"Mais tapetes neon", open_after)

        _, _, arch_after = self.request("/feedback", query="estado=archived")
        self.assertIn(b"alert(1)", arch_after)
        self.assertNotIn(b"Mais tapetes neon", arch_after)

        # Check all 6 languages on /feedback
        for lang, expected in {
            "pt-BR": "Feedbacks dos jogadores",
            "en": "Player feedback",
            "es": "Comentarios de jugadores",
            "fr": "Avis des joueurs",
            "de": "Spieler-Feedback",
            "it": "Feedback dei giocatori",
        }.items():
            st_l, _, body_l = self.request("/feedback", language=lang)
            self.assertEqual(st_l, 200)
            self.assertIn(expected.encode("utf-8"), body_l)

    def test_balance_cache_respects_concurrent_read_snapshots(self):
        from concurrent.futures import ThreadPoolExecutor

        def load_home():
            try:
                return self.request("/")
            finally:
                admin.connect()._real_close()

        with closing(admin.connect()) as reader, ThreadPoolExecutor(max_workers=1) as pool:
            reader.execute("BEGIN")
            old_balance = reader.execute("SELECT SUM(delta) FROM ledger WHERE xuid='123'").fetchone()[0]
            balances = admin._sync_incremental_cache(reader, True)[0]
            with closing(economy.open_db()) as writer, writer:
                writer.execute("INSERT INTO ledger VALUES('123', 'grant:test', 10, 1200)")
            status, _, home = pool.submit(load_home).result()
            self.assertEqual(status, 200)
            self.assertIn(f"{old_balance + 10} Gold".encode(), home)
            self.assertEqual(balances["123"], old_balance)
        self.assertIn(f"{old_balance + 10} Gold".encode(), self.request("/")[2])

    def test_consolidated_online_time_ledger_incremental_cache_etag_and_gzip(self):
        import sqlite3
        import zlib

        # 1. Warm incremental cache first on initial DB state.
        st0, hdr0, home0 = self.request("/")
        self.assertEqual((st0, hdr0["Cache-Control"]), (200, "no-store"))
        self.assertRegex(home0, rb'href="/estilo\.css\?v=[a-f0-9]{8}"')

        # 2. Simulate +400 Gold of passive online time across 4 UTC days via economy.heartbeat().
        with closing(economy.open_db()) as db:
            for day in range(4):
                base = day * 86400 + 2000
                with db:
                    db.execute("INSERT OR REPLACE INTO session_presence VALUES('session', ?)", (base,))
                for i in range(100):
                    for step in range(1, 6):
                        with db:
                            economy.heartbeat(db, "123", "session", base + i * 300 + step * 60)
            last_pres_ts = 3 * 86400 + 2000 + 99 * 300 + 300

        # Home page reflects 600 Gold immediately via incremental cache, WITHOUT polluting >=100 Gold alert table!
        _, _, home_after_400 = self.request("/")
        self.assertIn(b"600 Gold", home_after_400)
        self.assertNotIn(b"+400", home_after_400)
        self.assertNotIn(b"Tempo online", home_after_400)

        # User detail page shows 1 single 'Tempo online' row with +400, clean 'presence' ref, latest timestamp, and green 'positive' class!
        with patch.object(admin, "time", return_value=last_pres_ts + 10):
            _, _, detail_400 = self.request("/usuarios/123")
        self.assertEqual(detail_400.count(b"<code>presence</code>"), 1)
        self.assertIn(b'<strong class="positive">+400</strong>', detail_400)
        self.assertNotIn(b'<strong class="attention">+400</strong>', detail_400)
        self.assertIn(admin.timestamp(last_pres_ts).encode(), detail_400)
        self.assertIn(b"100 / 100", detail_400)

        # Non-presence grant >= 100 Gold STILL triggers red .attention on /usuarios/123 AND appears on Home!
        grant_data = dict(self.form(), card="", amount="175", reason="Torneio comunitário")
        self.assertEqual(self.request("/usuarios/123/ajuste", "POST", data=grant_data)[0], 303)
        _, _, home_with_grant = self.request("/")
        self.assertIn(b"775 Gold", home_with_grant)
        self.assertIn(b'<strong class="attention">+175</strong>', home_with_grant)
        _, _, detail_with_grant = self.request("/usuarios/123")
        self.assertIn(b'<strong class="attention">+175</strong>', detail_with_grant)

        # 3. Purchase & Avatar revision update immediately update Gold and immutable /avatar/<hash>.png URL!
        m_old = re.search(rb'<a class="account-card[^"]*" href="/usuarios/123"><img src="(/avatar/[a-f0-9]{16}\.png)"', home_with_grant)
        self.assertIsNotNone(m_old)
        old_avatar_url = m_old[1].decode()

        with closing(economy.open_db()) as db:
            with db:
                economy.initial_state(db, "123")
            snap = economy.snapshot(db, "123")
            new_cfg = dict(economy.STARTER_AVATAR, skinColor=0xFF80A0D0, eyeColor=0xFF40B040)
            with db:
                economy.edit_account(
                    db, "123",
                    dict(
                        request_id="c" * 32,
                        revision=snap["revision"],
                        cart=[dict(kind="furn", key="plant", qty=1)],
                        avatarConfig=new_cfg,
                    ),
                )
        plant_price = economy.CATALOG["prices"]["plant"]
        _, _, home_edited = self.request("/")
        self.assertIn(f"{775 - plant_price:,} Gold".encode(), home_edited)
        m_new = re.search(rb'<a class="account-card[^"]*" href="/usuarios/123"><img src="(/avatar/[a-f0-9]{16}\.png)"', home_edited)
        self.assertIsNotNone(m_new)
        new_avatar_url = m_new[1].decode()
        self.assertNotEqual(new_avatar_url, old_avatar_url)

        # 4. ETag + 304 Not Modified + Cache-Control + Gzip compression verification.
        st_av, hdr_av, body_av = self.request(new_avatar_url)
        self.assertEqual(st_av, 200)
        self.assertEqual(hdr_av["Cache-Control"], "private, max-age=31536000, immutable")
        self.assertIn("ETag", hdr_av)
        st_304, hdr_304, body_304 = self.request(new_avatar_url, extra_env={"HTTP_IF_NONE_MATCH": hdr_av["ETag"]})
        self.assertEqual((st_304, body_304, hdr_304["ETag"]), (304, b"", hdr_av["ETag"]))
        self.assertEqual(self.request("/avatar/deadbeefcafebabe.png")[0], 404)

        st_css, hdr_css, _ = self.request("/estilo.css")
        self.assertEqual((st_css, hdr_css["Cache-Control"]), (200, "private, max-age=86400"))
        self.assertEqual(self.request("/estilo.css", extra_env={"HTTP_IF_NONE_MATCH": hdr_css["ETag"]})[0], 304)

        st_js, hdr_js, _ = self.request("/loja.js")
        self.assertEqual((st_js, hdr_js["Cache-Control"]), (200, "private, max-age=86400"))
        self.assertEqual(self.request("/loja.js", extra_env={"HTTP_IF_NONE_MATCH": hdr_js["ETag"]})[0], 304)

        # Gzip compresses HTML >= 512 bytes and preserves no-store + Vary: Accept-Encoding.
        st_gz, hdr_gz, body_gz = self.request("/", extra_env={"HTTP_ACCEPT_ENCODING": "br, gzip;q=0.9"})
        self.assertEqual(st_gz, 200)
        self.assertEqual(hdr_gz["Content-Encoding"], "gzip")
        self.assertEqual(hdr_gz["Vary"], "Accept-Encoding")
        self.assertEqual(hdr_gz["Cache-Control"], "no-store")
        decompressed = zlib.decompress(body_gz, 31)
        self.assertIn(b"<!doctype html>", decompressed)
        self.assertLess(len(body_gz), len(decompressed))

        # 5. Legacy read-only DB with multiple uncompacted presence:<ts> rows consolidates cleanly on /usuarios/<xuid>.
        with TemporaryDirectory() as ro_dir:
            ro_path = Path(ro_dir) / "uncompacted_ro.sqlite"
            with closing(sqlite3.connect(ro_path)) as ldb, ldb:
                ldb.executescript(economy.SCHEMA)
                ldb.execute("INSERT INTO accounts(xuid, last_seen, remainder) VALUES('777', 5000, 0)")
                ldb.execute("INSERT INTO ledger VALUES('777', 'starter', 200, 100)")
                for idx in range(150):
                    ts = 1000 + idx * 300
                    ldb.execute("INSERT INTO ledger VALUES('777', ?, 1, ?)", (f"presence:{ts}", ts))
            with patch.dict(os.environ, {"PSBOX_ECONOMY_DB": str(ro_path)}):
                st_leg_h, _, b_leg_h = self.request("/")
                st_leg_d, _, b_leg_d = self.request("/usuarios/777")
                self.assertEqual((st_leg_h, st_leg_d), (200, 200))
                self.assertIn(b"350 Gold", b_leg_h)
                self.assertEqual(b_leg_d.count(b"<code>presence</code>"), 1)
                self.assertIn(b'<strong class="positive">+150</strong>', b_leg_d)

    def test_daily_spin_ledger_and_timeline_i18n_in_all_6_languages(self):
        with closing(economy.open_db()) as db, db:
            economy.provision(db, "123", 100)
            with patch.object(economy.secrets, "randbelow", return_value=400):
                res = economy.perform_daily_spin(db, "123", "e" * 32, now=1765069200)
            self.assertEqual((res["sliceIndex"], res["kind"], res["amount"]), (2, "gold", 50))

        expected_labels = {
            "pt-BR": ("Roleta diária", "Girou a roleta diária"),
            "en": ("Daily wheel", "Spun the daily wheel"),
            "es": ("Ruleta diaria", "Giró la ruleta diaria"),
            "fr": ("Roue quotidienne", "A tourné la roue quotidienne"),
            "de": ("Tägliches Glücksrad", "Hat am täglichen Glücksrad gedreht"),
            "it": ("Ruota giornaliera", "Ha girato la ruota giornaliera"),
        }
        for lang, (ledger_label, event_label) in expected_labels.items():
            status, _, body = self.request("/usuarios/123", language=lang)
            self.assertEqual(status, 200)
            self.assertIn(ledger_label.encode("utf-8"), body)
            self.assertIn(event_label.encode("utf-8"), body)


if __name__ == "__main__":
    unittest.main()
