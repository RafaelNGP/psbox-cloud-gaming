"""Private Loft operations UI. Run as a separate WSGI service."""
import base64
import binascii
from contextlib import closing
from datetime import datetime
from zoneinfo import ZoneInfo
from functools import lru_cache
import hashlib
from html import escape
from hmac import compare_digest, digest
import json
import os
from statistics import median
from pathlib import Path
import re
import secrets
import sqlite3
import threading
from time import time
from urllib.parse import parse_qs, urlencode
import zlib

from economy import (SURFACE_DEFAULT_COLORS, CATALOG, MAX_SHOP_PRICE, PASSIVE_DAILY_GOLD_CAP, STARTER_AVATAR,
                     balance, describe_ledger_ref, passive_gold_today, shop_hidden_items, shop_price_overrides)
import admin_avatar
from admin_avatar import portrait, portrait_layers, render_data_uri
from admin_i18n import language, select_language, tr

BRASILIA = ZoneInfo("America/Sao_Paulo")
ROOT = Path(__file__).parent
GAMES = {"uno": "UNO", "poker": "Poker", "kart": "Kart", "tcg": "TCG"}
PLATFORM_ORDER = ("PS5", "PS4", "Steam Deck", "Linux", "Windows", "Android")
PLATFORM_STYLES = {
    "PS5": "plat-ps5",
    "PS4": "plat-ps4",
    "Steam Deck": "plat-deck",
    "Linux": "plat-linux",
    "Windows": "plat-windows",
    "Android": "plat-android",
}
SUBSCRIPTION_ORDER = ("ultimate", "premium", "standard", "essential", "pc", "gamepass", "free")
SUBSCRIPTION_LABELS = {
    "free": ("Free", "sub-free"),
    "essential": ("Essential", "sub-essential"),
    "standard": ("Standard", "sub-standard"),
    "premium": ("Premium", "sub-premium"),
    "ultimate": ("Ultimate", "sub-ultimate"),
    "pc": ("PC", "sub-pc"),
    "gamepass": ("Game Pass", "sub-gamepass"),
    "console": ("Console", "sub-console"),
    "remote_play": ("Remote Play", "sub-console"),
}
PAGE_SIZE = 50
CARDS = {}
for card, _, _, fullart in CATALOG["booster"]["cards"]:
    CARDS.update({card: "", card + "@foil": "Foil"})
    if fullart:
        CARDS[card + "@fullart"] = "Full art"
card_file = ROOT / "admin-assets" / "cards.json"
shop_file = ROOT / "admin-assets" / "shop.json"
SHOP_NAMES = json.loads(shop_file.read_text()) if shop_file.exists() else {}
description_file = ROOT / "admin-assets" / "shop-descriptions.json"
SHOP_DESCRIPTIONS = json.loads(description_file.read_text()) if description_file.exists() else {}
CARD_NAMES = {item["id"]: item["name"] for item in json.loads(card_file.read_text())["cards"]} if card_file.exists() else {}


def _layers_hash(layers):
    return hashlib.sha1(repr(layers).encode("ascii")).hexdigest()[:16]


STARTER_LAYERS = portrait_layers(STARTER_AVATAR)
STARTER_AVATAR_HASH = _layers_hash(STARTER_LAYERS)
_AVATAR_LAYERS_BY_HASH = {STARTER_AVATAR_HASH: STARTER_LAYERS}
_RO_LOCAL = threading.local()
_STATE_LOCK = threading.Lock()
_SCHEMA_CAPS_CACHE = {}
_REPORT_SUMMARY_CACHE = None
REPORTS_PER_PAGE = 20


def _reset_admin_after_fork():
    global _RO_LOCAL, _STATE_LOCK
    _RO_LOCAL = threading.local()
    _STATE_LOCK = threading.Lock()


if hasattr(os, "register_at_fork"):
    os.register_at_fork(after_in_child=_reset_admin_after_fork)


class _ReusableRoConnection(sqlite3.Connection):
    _db_key = None
    _account_cache = None
    _synced_dv = -1

    def close(self):
        try:
            self.set_trace_callback(None)
            if self.in_transaction:
                self.rollback()
        except sqlite3.Error:
            pass

    def _real_close(self):
        try:
            self.set_trace_callback(None)
        except sqlite3.Error:
            pass
        super().close()


class _DbIncrementalCache:
    __slots__ = (
        "initialized",
        "schema_version",
        "has_rooms",
        "last_ledger_rowid",
        "non_presence_gold",
        "presence_gold",
        "large_credits",
        "room_revisions",
        "avatar_hash_by_xuid",
    )

    def __init__(self):
        self.initialized = False
        self.schema_version = -1
        self.has_rooms = False
        self.last_ledger_rowid = 0
        self.non_presence_gold = {}
        self.presence_gold = {}
        self.large_credits = ()
        self.room_revisions = {}
        self.avatar_hash_by_xuid = {}


def connect(write=False):
    resolved = Path(os.environ["PSBOX_ECONOMY_DB"]).resolve()
    uri_base = resolved.as_uri()
    if write:
        # Prefer the player API if a write transaction is already in progress.
        db = sqlite3.connect(uri_base + "?mode=rw", uri=True, timeout=0)
        try:
            db.row_factory = sqlite3.Row
            db.execute("PRAGMA foreign_keys=ON")
            db.execute("PRAGMA busy_timeout=0")
            db.execute("PRAGMA synchronous=NORMAL")
            db.execute("PRAGMA temp_store=MEMORY")
            db.execute("PRAGMA cache_size=-4000")
            return db
        except Exception:
            db.close()
            raise

    try:
        st = os.stat(resolved)
        db_key = (str(resolved), st.st_ino)
    except OSError:
        db_key = None

    cached = getattr(_RO_LOCAL, "ro_entry", None)
    if cached is not None:
        old_key, old_conn = cached
        if db_key is not None and old_key == db_key:
            try:
                if old_conn.in_transaction:
                    old_conn.rollback()
                return old_conn
            except sqlite3.Error:
                pass
        try:
            old_conn._real_close()
        except sqlite3.Error:
            pass
        _RO_LOCAL.ro_entry = None

    db = sqlite3.connect(uri_base + "?mode=ro", uri=True, timeout=2, factory=_ReusableRoConnection)
    try:
        db.row_factory = sqlite3.Row
        db.execute("PRAGMA foreign_keys=ON")
        db.execute("PRAGMA busy_timeout=2000")
        db.execute("PRAGMA temp_store=MEMORY")
        db.execute("PRAGMA cache_size=-8000")
        try:
            db.execute("PRAGMA mmap_size=67108864")
        except sqlite3.OperationalError:
            pass
        db._db_key = db_key
        if db_key is not None:
            _RO_LOCAL.ro_entry = (db_key, db)
        return db
    except Exception:
        db._real_close()
        raise


@lru_cache(maxsize=128)
def _read_cached_bytes(resolved_path):
    return Path(resolved_path).read_bytes()


@lru_cache(maxsize=128)
def _bytes_digest_meta(raw):
    hex16 = hashlib.blake2b(raw, digest_size=8).hexdigest()
    return f'"{hex16}"', hex16[:8]


def static_asset_bytes(path):
    if not path.is_file():
        raise LookupError
    return _read_cached_bytes(str(path.resolve()))


def static_asset_meta(path):
    raw = static_asset_bytes(path)
    etag, ver8 = _bytes_digest_meta(raw)
    return raw, etag, ver8


def _asset_url(route, path):
    try:
        _, _, ver8 = static_asset_meta(path)
        return f"{route}?v={ver8}"
    except LookupError:
        return route


@lru_cache(maxsize=8)
def _card_options_html(_lang):
    return "".join(f'<option value="{key}">{escape(label_card(key))} ({key})</option>' for key in CARDS)


def label_card(card):
    key = card.split("@", 1)[0]
    variant = CARDS.get(card, "")
    return tr(CARD_NAMES.get(key, key)) + (f" · {tr(variant)}" if variant else "")


def timestamp(value):
    return datetime.fromtimestamp(value, BRASILIA).strftime("%d/%m/%Y %H:%M:%S") if value else "—"


def duration(seconds):
    hours, remainder = divmod(seconds or 0, 3600)
    return f"{hours} h {remainder // 60:02d} min"


def match_duration(seconds):
    if seconds is None:
        return "—"
    seconds = max(0, int(round(seconds)))
    if seconds < 60:
        return f"{seconds}s"
    if seconds < 3600:
        return f"{seconds // 60}m {seconds % 60:02d}s"
    return f"{seconds // 3600}h {(seconds % 3600) // 60:02d}m"


def _db_key_for(db):
    key = getattr(db, "_db_key", None)
    if key is not None:
        return key
    row = db.execute("PRAGMA database_list").fetchone()
    db_file = row[2] if row and row[2] else ""
    if not db_file:
        return None
    try:
        st = os.stat(db_file)
        return (db_file, st.st_ino)
    except OSError:
        return (db_file, 0)


def _schema_caps_ext(db):
    db_key = _db_key_for(db)
    sv = db.execute("PRAGMA schema_version").fetchone()[0]
    if db_key is not None:
        cached = _SCHEMA_CAPS_CACHE.get((db_key, sv))
        if cached is not None:
            return cached
    has_pres, has_act, has_rooms, has_fb, has_triage, has_screen = db.execute(
        """SELECT
             (SELECT COUNT(*) FROM pragma_table_info('admin_presence') WHERE name='platform'),
             (SELECT COUNT(*) FROM pragma_table_info('admin_activity') WHERE name='finishes'),
             (SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name='room_edits'),
             (SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name='player_feedback'),
             (SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name='bug_report_triage'),
             (SELECT COUNT(*) FROM pragma_table_info('admin_presence') WHERE name='screen')"""
    ).fetchone()
    caps = (bool(has_pres), bool(has_act), bool(has_rooms), bool(has_fb), bool(has_triage), bool(has_screen), sv)
    if db_key is not None:
        with _STATE_LOCK:
            if len(_SCHEMA_CAPS_CACHE) >= 64:
                _SCHEMA_CAPS_CACHE.clear()
            _SCHEMA_CAPS_CACHE[(db_key, sv)] = caps
    return caps


def _schema_caps(db):
    return _schema_caps_ext(db)[:4]


def _has_table(db, name):
    if name in ("room_edits", "player_feedback", "bug_report_triage"):
        caps = _schema_caps_ext(db)
        return caps[{"room_edits": 2, "player_feedback": 3, "bug_report_triage": 4}[name]]
    return bool(db.execute("SELECT 1 FROM sqlite_master WHERE type='table' AND name=?", (name,)).fetchone())


@lru_cache(maxsize=2048)
def _layers_from_avatar_json(raw_json):
    if raw_json:
        try:
            parsed = json.loads(raw_json)
            if isinstance(parsed, dict):
                return portrait_layers({**STARTER_AVATAR, **parsed})
        except ValueError:
            pass
    return STARTER_LAYERS


def avatar_data_uri_from_json(raw_json):
    return render_data_uri(_layers_from_avatar_json(raw_json), str(admin_avatar.SPRITES))


def _sync_incremental_cache(db, has_rooms, *, sv=None):
    cur_dv = db.execute("PRAGMA data_version").fetchone()[0]
    if sv is None:
        sv = db.execute("PRAGMA schema_version").fetchone()[0]
    with _STATE_LOCK:
        # data_version and the transaction snapshot belong to this connection.
        entry = getattr(db, "_account_cache", None)
        if (entry is not None and entry.initialized and entry.schema_version == sv
                and entry.has_rooms == has_rooms and db._synced_dv == cur_dv):
            return entry.non_presence_gold, entry.presence_gold, entry.large_credits, entry.avatar_hash_by_xuid
        if entry is None:
            entry = _DbIncrementalCache()

        if not entry.initialized or entry.schema_version != sv:
            need_rebuild = True
            max_rowid = 0
        else:
            max_rowid = db.execute("SELECT COALESCE(MAX(rowid), 0) FROM ledger").fetchone()[0]
            need_rebuild = max_rowid < entry.last_ledger_rowid

        if need_rebuild:
            np_gold = {}
            p_gold = {}
            max_rowid = 0
            has_large = False
            for xuid, max_r, pres_sum, non_pres_sum, any_large in db.execute(
                """SELECT xuid,
                          MAX(rowid),
                          COALESCE(SUM(CASE WHEN ref='presence' OR ref LIKE 'presence:%' THEN delta ELSE 0 END), 0),
                          COALESCE(SUM(CASE WHEN ref!='presence' AND ref NOT LIKE 'presence:%' THEN delta ELSE 0 END), 0),
                          MAX(CASE WHEN delta>=100 AND ref!='starter' AND ref!='presence' AND ref NOT LIKE 'presence:%' THEN 1 ELSE 0 END)
                   FROM ledger GROUP BY xuid"""
            ):
                if max_r and max_r > max_rowid:
                    max_rowid = max_r
                if pres_sum:
                    p_gold[xuid] = pres_sum
                if non_pres_sum:
                    np_gold[xuid] = non_pres_sum
                if any_large:
                    has_large = True
            if has_large:
                lc_rows = db.execute(
                    """SELECT rowid, xuid, ref, delta, created FROM ledger
                       WHERE delta>=100 AND ref!='starter' AND ref!='presence' AND ref NOT LIKE 'presence:%'
                       ORDER BY created DESC, rowid DESC LIMIT 20"""
                ).fetchall()
                entry.large_credits = tuple((r[0], r[1], r[2], r[3], r[4]) for r in lc_rows)
            else:
                entry.large_credits = ()
            entry.non_presence_gold = np_gold
            entry.presence_gold = p_gold
            entry.last_ledger_rowid = max_rowid
            entry.room_revisions = {}
            entry.avatar_hash_by_xuid = {}
        elif max_rowid > entry.last_ledger_rowid:
            new_rows = db.execute(
                "SELECT rowid, xuid, ref, delta, created FROM ledger WHERE rowid > ? ORDER BY rowid ASC",
                (entry.last_ledger_rowid,),
            ).fetchall()
            lc_list = None
            for rid, xuid, ref, delta, created in new_rows:
                if ref == "presence" or ref.startswith("presence:"):
                    if ref.count(":") >= 2:
                        entry.presence_gold[xuid] = delta
                    else:
                        entry.presence_gold[xuid] = entry.presence_gold.get(xuid, 0) + delta
                else:
                    entry.non_presence_gold[xuid] = entry.non_presence_gold.get(xuid, 0) + delta
                    if delta >= 100 and ref != "starter":
                        if lc_list is None:
                            lc_list = list(entry.large_credits)
                        lc_list.append((rid, xuid, ref, delta, created))
            if lc_list is not None:
                lc_list.sort(key=lambda item: (item[4], item[0]), reverse=True)
                entry.large_credits = tuple(lc_list[:20])
            entry.last_ledger_rowid = max_rowid

        if has_rooms:
            rev_rows = db.execute("SELECT xuid, revision FROM room_edits").fetchall()
            changed = [xuid for xuid, rev in rev_rows if entry.room_revisions.get(xuid) != rev]
            if len(rev_rows) != len(entry.room_revisions) or changed:
                current_revs = dict(rev_rows)
                if entry.room_revisions.keys() - current_revs.keys():
                    stale = [x for x in entry.room_revisions if x not in current_revs]
                    for x in stale:
                        entry.avatar_hash_by_xuid.pop(x, None)
                if changed:
                    if len(_AVATAR_LAYERS_BY_HASH) > 16384:
                        _AVATAR_LAYERS_BY_HASH.clear()
                        _AVATAR_LAYERS_BY_HASH[STARTER_AVATAR_HASH] = STARTER_LAYERS
                    for i in range(0, len(changed), 500):
                        batch = changed[i:i + 500]
                        placeholders = ",".join("?" for _ in batch)
                        for xuid, raw_json in db.execute(
                            f"SELECT xuid, CASE WHEN json_valid(state) THEN json_extract(state, '$.avatarConfig') END "
                            f"FROM room_edits WHERE xuid IN ({placeholders})",
                            batch,
                        ):
                            layers = _layers_from_avatar_json(raw_json)
                            h = _layers_hash(layers)
                            _AVATAR_LAYERS_BY_HASH[h] = layers
                            entry.avatar_hash_by_xuid[xuid] = h
                entry.room_revisions = current_revs
        elif entry.avatar_hash_by_xuid:
            entry.room_revisions = {}
            entry.avatar_hash_by_xuid = {}

        entry.schema_version = sv
        entry.has_rooms = has_rooms
        entry.initialized = True
        if isinstance(db, _ReusableRoConnection):
            db._account_cache = entry
            db._synced_dv = cur_dv
        return entry.non_presence_gold, entry.presence_gold, entry.large_credits, entry.avatar_hash_by_xuid


def _page_avatars(db, xuids, has_rooms):
    if not xuids or not has_rooms:
        return {}
    marks = ",".join("?" for _ in xuids)
    rows = db.execute(f"""SELECT xuid, CASE WHEN json_valid(state) THEN json_extract(state,'$.avatarConfig') END
                          FROM room_edits WHERE xuid IN ({marks})""", xuids)
    hashes = {}
    with _STATE_LOCK:
        if len(_AVATAR_LAYERS_BY_HASH) > 16384:
            _AVATAR_LAYERS_BY_HASH.clear()
            _AVATAR_LAYERS_BY_HASH[STARTER_AVATAR_HASH] = STARTER_LAYERS
        for uid, raw in rows:
            layers = _layers_from_avatar_json(raw)
            key = _layers_hash(layers)
            _AVATAR_LAYERS_BY_HASH[key] = layers
            hashes[uid] = key
    return hashes


def _account_page_data(db, xuids, has_rooms):
    version = db.execute("PRAGMA data_version").fetchone()[0]
    key = (version, xuids, has_rooms)
    cached = getattr(db, "_last_page", None)
    if cached and cached[0] == key:
        return cached[1]
    avatar_hashes = _page_avatars(db, xuids, has_rooms)
    balances = {}
    if xuids:
        marks = ",".join("?" for _ in xuids)
        balances = dict(db.execute(f"SELECT xuid,SUM(delta) FROM ledger WHERE xuid IN ({marks}) GROUP BY xuid", xuids))
    large_credits = db.execute("""SELECT rowid,xuid,ref,delta,created FROM ledger WHERE delta>=100
            AND ref NOT IN ('starter','presence') AND ref NOT LIKE 'presence:%'
            ORDER BY created DESC,rowid DESC LIMIT 20""").fetchall()
    result = balances, avatar_hashes, large_credits
    if isinstance(db, _ReusableRoConnection):
        db._last_page = key, result
    return result


def _avatar_hash_for_xuid(db, xuid):
    has_rooms = _schema_caps(db)[2]
    if not has_rooms:
        return STARTER_AVATAR_HASH
    return _page_avatars(db, (xuid,), has_rooms).get(xuid, STARTER_AVATAR_HASH)


def _resolve_avatar_layers(avatar_hash):
    layers = _AVATAR_LAYERS_BY_HASH.get(avatar_hash)
    if layers is not None:
        return layers
    with closing(connect()) as db:
        db.execute("BEGIN")
        has_rooms = _schema_caps(db)[2]
        _sync_incremental_cache(db, has_rooms)
    layers = _AVATAR_LAYERS_BY_HASH.get(avatar_hash)
    if layers is None:
        raise LookupError
    return layers


def _minigame_stats(db, xuid=None, has_ext=None):
    if has_ext is None:
        has_ext = bool(db.execute("SELECT COUNT(*) FROM pragma_table_info('admin_activity') WHERE name='finishes'").fetchone()[0])
    if xuid is None:
        if has_ext:
            rows = db.execute(
                """SELECT game, COALESCE(SUM(starts),0), COALESCE(SUM(finishes),0),
                          COALESCE(SUM(wins),0), COALESCE(SUM(duration_seconds),0),
                          MIN(min_duration_seconds), MAX(max_duration_seconds),
                          COALESCE(SUM(reward_gold),0)
                   FROM admin_activity GROUP BY game"""
            ).fetchall()
        else:
            rows = [(r[0], r[1], 0, 0, 0, None, None, 0)
                    for r in db.execute("SELECT game, COALESCE(SUM(starts),0) FROM admin_activity GROUP BY game")]
    else:
        if has_ext:
            rows = db.execute(
                """SELECT game, starts, finishes, wins, duration_seconds,
                          min_duration_seconds, max_duration_seconds, reward_gold
                   FROM admin_activity WHERE xuid=?""",
                (xuid,),
            ).fetchall()
        else:
            rows = [(r[0], r[1], 0, 0, 0, None, None, 0)
                    for r in db.execute("SELECT game, starts FROM admin_activity WHERE xuid=?", (xuid,))]
    by_game = {r[0]: r[1:] for r in rows}
    return {
        game: dict(
            zip(
                ("starts", "finishes", "wins", "duration_seconds", "min_duration", "max_duration", "reward_gold"),
                by_game.get(game, (0, 0, 0, 0, None, None, 0)),
            )
        )
        for game in GAMES
    }


def minigame_telemetry_table(stats):
    rows = []
    for key, name in GAMES.items():
        s = stats[key]
        starts, finishes = s["starts"], s["finishes"]
        dur, gold = s["duration_seconds"], s["reward_gold"]
        if finishes > 0:
            avg_str = f'<strong>{match_duration(dur / finishes)}</strong>'
            if s["min_duration"] is not None and s["max_duration"] is not None:
                avg_str += f'<small>{match_duration(s["min_duration"])} – {match_duration(s["max_duration"])}</small>'
            gold_match = f"{gold / finishes:.1f} Gold"
            gold_hour = f"{gold * 3600 / dur:.1f} Gold/h" if dur > 0 else "—"
        else:
            avg_str = "—"
            gold_match = "—"
            gold_hour = "—"
        rows.append((f"<strong>{escape(name)}</strong>", avg_str, f"{starts:,}", gold_match, gold_hour))
    return table(
        ("Minigame", "Tempo médio de partida", "Partidas", "Gold/partida", "Gold/hora efetivo"),
        rows,
    )


def platform_badge(value):
    if not value:
        return '<span class="muted">—</span>'
    cls = PLATFORM_STYLES.get(value, "plat-other")
    return f'<span class="badge {cls}">{escape(value)}</span>'


def _has_user_platforms(db):
    return db.execute("SELECT 1 FROM sqlite_master WHERE type='table' AND name='admin_user_platforms'").fetchone() is not None


def user_platforms(db, xuids, has_table=None):
    """Every platform per account (most recent first), with the app version seen there."""
    if not xuids or not (has_table if has_table is not None else _has_user_platforms(db)):
        return {}
    marks = ",".join("?" * len(xuids))
    found = {}
    for xuid, plat, version, last_seen in db.execute(
            f"""SELECT xuid,platform,app_version,last_seen FROM admin_user_platforms
                WHERE xuid IN ({marks}) ORDER BY last_seen DESC""", tuple(xuids)):
        found.setdefault(xuid, []).append((plat, version, last_seen))
    return found


def platform_badges(current, history):
    """Current/last-seen platform first, then the others the account has used."""
    names = [current] if current else []
    names += [plat for plat, _version, _seen in history if plat and plat not in names]
    return " ".join(platform_badge(p) for p in names)


def subscription_badge(value):
    if not value:
        return '<span class="muted">—</span>'
    label, cls = SUBSCRIPTION_LABELS.get(value, (value, "sub-free"))
    return f'<span class="badge {cls}">{escape(label)}</span>'


def is_active_streaming(row, now):
    return (
        bool(row["last_seen"])
        and now - row["last_seen"] <= 60
        and row["activity"] == "streaming"
        and (row["activity_since"] or 0) >= now - 600
    )


def status(row, now):
    if not row["last_seen"] or now - row["last_seen"] > 60:
        return '<span class="state">Offline</span>', "—"
    screen = row["screen"] if "screen" in row.keys() else None
    if screen in ("dashboard", "other"):
        return '<span class="state online">Online</span>', tr(SCREEN_LABELS[screen])
    if is_active_streaming(row, now):
        stream_game = row["stream_game"] if "stream_game" in row.keys() else None
        label = f'{tr("Transmitindo")}: {escape(stream_game)}' if stream_game else escape(tr("Transmitindo"))
        return '<span class="state online">Online</span>', f'<span class="badge live">● {label}</span>'
    game = row["activity"]
    if game in GAMES and (row["activity_since"] or 0) >= now - 600:
        return '<span class="state online">Online</span>', GAMES[game] + " · " + tr("estimado")
    return '<span class="state online">Online</span>', tr(SCREEN_LABELS.get(screen, "Tela não informada"))


def table(headers, rows, empty="Nenhum registro."):
    if not rows:
        return f'<p class="muted">{tr(empty)}</p>'
    head = "".join(f"<th>{tr(value)}</th>" for value in headers)
    body = "".join("<tr>" + "".join(f"<td>{value}</td>" for value in row) + "</tr>" for row in rows)
    return f'<div class="table"><table><thead><tr>{head}</tr></thead><tbody>{body}</tbody></table></div>'


def page(title, content, *, refresh_seconds=None):
    title = tr(title)
    refresh = f'<meta http-equiv="refresh" content="{refresh_seconds}">' if refresh_seconds else ""
    css_href = _asset_url("/estilo.css", ROOT / "admin.css")
    return f'''<!doctype html><html lang="{language.get()}"><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">{refresh}
<title>{title} · PSBox Loft</title><link rel="stylesheet" href="{css_href}">
<header><a href="/">Home</a><nav><a href="/comportamento">{tr("Comportamento")}</a> · <a href="/feedback">{tr("Feedbacks")}</a> · <a href="/loja">{tr("Preços da loja")}</a> · <a href="/relatorios">{tr("Relatórios de falha")}</a></nav></header>
<main><h1>{title}</h1>{content}</main></html>'''


def card_activity(row, now):
    last_seen = row["last_seen"]
    if not last_seen or now - last_seen > 60:
        seen = f' · {escape(tr("visto %1").replace("%1", timestamp(last_seen)))}' if last_seen else ""
        return False, f'<span class="state">Offline{seen}</span>'
    screen = row["screen"] if "screen" in row.keys() else None
    if screen in ("dashboard", "other"):
        return True, f'<span class="online account-live">● {tr(SCREEN_LABELS[screen])}</span>'
    if is_active_streaming(row, now):
        stream_game = row["stream_game"] if "stream_game" in row.keys() else None
        label = f'{tr("Transmitindo")}: {escape(stream_game)}' if stream_game else escape(tr("Transmitindo"))
        return True, f'<span class="badge live">● {label}</span>'
    game = row["activity"]
    if game in GAMES and (row["activity_since"] or 0) >= now - 600:
        playing = escape(tr("Jogando %1").replace("%1", GAMES[game]))
        return True, f'<span class="online account-live">● {playing}</span>'
    return True, f'<span class="online account-live">● {escape(tr(SCREEN_LABELS.get(screen, "Tela não informada")))}</span>'


def account_list(db, query, now):
    search = query.get("q", [""])[0][:64].strip()
    view = query.get("status", ["todos"])[0]
    plat_filter = query.get("plataforma", ["todos"])[0]
    sub_filter = query.get("assinatura", ["todas"])[0]
    if view not in ("todos", "online", "streaming", "offline"):
        view = "todos"
    if plat_filter not in ("todos", "sem-plataforma", *PLATFORM_ORDER):
        plat_filter = "todos"
    if sub_filter not in ("todas", "sem-assinatura", *SUBSCRIPTION_LABELS):
        sub_filter = "todas"
    has_telemetry, has_act_telemetry, has_rooms, has_feedback, _has_triage, has_screen, sv = _schema_caps_ext(db)
    stream_sec_expr = "COALESCE(SUM(streaming_seconds),0)" if has_telemetry else "0"
    open_fb_expr = "(SELECT COUNT(*) FROM player_feedback WHERE status='open')" if has_feedback else "0"
    agg = db.execute(
        f"""SELECT
              (SELECT COUNT(*) FROM accounts),
              COUNT(CASE WHEN last_seen>=? THEN 1 END),
              COUNT(CASE WHEN last_seen>=? AND activity='streaming' AND activity_since>=? THEN 1 END),
              COUNT(CASE WHEN last_seen>=? AND activity='uno' AND activity_since>=? THEN 1 END),
              COUNT(CASE WHEN last_seen>=? AND activity='poker' AND activity_since>=? THEN 1 END),
              COUNT(CASE WHEN last_seen>=? AND activity='kart' AND activity_since>=? THEN 1 END),
              COUNT(CASE WHEN last_seen>=? AND activity='tcg' AND activity_since>=? THEN 1 END),
              COALESCE(SUM(chilling_seconds),0),
              {stream_sec_expr},
              COALESCE(SUM(uno_seconds),0),
              COALESCE(SUM(poker_seconds),0),
              COALESCE(SUM(kart_seconds),0),
              COALESCE(SUM(tcg_seconds),0),
              {open_fb_expr}
            FROM admin_presence""",
        (
            now - 60,
            now - 60, now - 600,
            now - 60, now - 600,
            now - 60, now - 600,
            now - 60, now - 600,
            now - 60, now - 600,
        ),
    ).fetchone()
    total_users, online_users = agg[0], agg[1]
    offline_users = max(0, total_users - online_users)
    live_streaming, live_uno, live_poker, live_kart, live_tcg = agg[2:7]
    minigames_online = live_uno + live_poker + live_kart + live_tcg
    live_chilling = max(0, online_users - live_streaming - minigames_online)
    live_by_activity = {
        "chilling": live_chilling,
        "streaming": live_streaming,
        "uno": live_uno,
        "poker": live_poker,
        "kart": live_kart,
        "tcg": live_tcg,
    }
    activity_time = agg[7:13]
    game_stats = _minigame_stats(db, has_ext=has_act_telemetry)
    games = {k: v["starts"] for k, v in game_stats.items()}
    if has_telemetry:
        plat_rows = db.execute(
            """SELECT platform, COUNT(*),
                      SUM(CASE WHEN last_seen>=? THEN 1 ELSE 0 END)
               FROM admin_presence WHERE platform IS NOT NULL AND platform!=''
               GROUP BY platform""",
            (now - 60,),
        ).fetchall()
    else:
        plat_rows = []
    plat_totals = {row[0]: (row[1], row[2] or 0) for row in plat_rows}
    top_plat_html = "—"
    online_plats = [(p, on, tot) for p, (tot, on) in plat_totals.items() if on > 0]
    if online_plats:
        order_idx = {p: idx for idx, p in enumerate(PLATFORM_ORDER)}
        best_p, best_on, _ = max(online_plats, key=lambda item: (item[1], item[2], -order_idx.get(item[0], 999)))
        top_plat_html = f"{escape(best_p)} ({best_on:,})"
    plat_cards = "".join(
        f'<div><strong>{plat_totals.get(p, (0, 0))[0]:,}</strong>'
        f'<span><a href="/?{escape(urlencode({"plataforma": p}))}">{platform_badge(p)}</a>'
        + (f' · <em class="online">{escape(tr("%1 online").replace("%1", str(plat_totals[p][1])))}</em>'
           if plat_totals.get(p, (0, 0))[1] else "")
        + "</span></div>"
        for p in PLATFORM_ORDER
    )
    activities = {"chilling": tr("Chilling"), "streaming": tr("Transmissão"), **GAMES}
    def match_count(game):
        count = games.get(game, 0)
        return tr("%1 partida" if count == 1 else "%1 partidas").replace("%1", f"{count:,}")

    def activity_suffix(key):
        parts = []
        if key in GAMES:
            parts.append(escape(match_count(key)))
            if game_stats[key]["finishes"] > 0:
                avg_lbl = match_duration(game_stats[key]["duration_seconds"] / game_stats[key]["finishes"])
                parts.append(escape(tr("média %1").replace("%1", avg_lbl)))
        live_n = live_by_activity.get(key, 0)
        if live_n > 0:
            parts.append(f'<em class="live-inline">{escape(tr("%1 jogando").replace("%1", f"{live_n:,}"))}</em>')
        return (" · " + " · ".join(parts)) if parts else ""

    activity = "".join(f"<div><strong>{duration(total)}</strong><span>{escape(name)}{activity_suffix(key)}</span></div>"
                       for (key, name), total in zip(activities.items(), activity_time))
    telemetry_cols = ("p.platform,p.subscription,p.stream_game,p.streaming_seconds"
                      if has_telemetry else "NULL AS platform,NULL AS subscription,NULL AS stream_game,0 AS streaming_seconds")
    telemetry_cols += ",p.screen" if has_screen else ",NULL AS screen"
    plat_expr = "COALESCE(p.platform,'')" if has_telemetry else "''"
    sub_expr = "COALESCE(p.subscription,'')" if has_telemetry else "''"
    # Filtering searches every platform the account has used; the summary cards above
    # keep counting only the current/last-seen one so each account adds +1.
    has_plat_history = _has_user_platforms(db)
    if has_plat_history:
        plat_any = "EXISTS(SELECT 1 FROM admin_user_platforms u WHERE u.xuid=a.xuid AND u.platform=?)"
        plat_none = "NOT EXISTS(SELECT 1 FROM admin_user_platforms u WHERE u.xuid=a.xuid)"
    else:
        plat_any, plat_none = "0 AND ?=''", "1"
    filtered_accounts = f"""FROM accounts a
            LEFT JOIN admin_presence p USING (xuid)
            WHERE (?='' OR instr(lower(COALESCE(p.gamertag,'')), lower(?))>0
                        OR instr(a.xuid,?)>0)
              AND (?='todos'
                   OR (?='online' AND COALESCE(p.last_seen,0)>=?)
                   OR (?='streaming' AND COALESCE(p.last_seen,0)>=? AND p.activity='streaming' AND COALESCE(p.activity_since,0)>=?)
                   OR (?='offline' AND COALESCE(p.last_seen,0)<?))
              AND (?='todos'
                   OR (?='sem-plataforma' AND {plat_expr}='' AND {plat_none})
                   OR {plat_expr}=? OR {plat_any})
              AND (?='todas'
                   OR (?='sem-assinatura' AND {sub_expr}='')
                   OR {sub_expr}=?)"""
    params = (search, search, search,
              view, view, now - 60, view, now - 60, now - 600, view, now - 60,
              plat_filter, plat_filter, plat_filter, plat_filter, sub_filter, sub_filter, sub_filter)
    matched = total_users
    if search or view != "todos" or plat_filter != "todos" or sub_filter != "todas":
        matched = db.execute(f"SELECT COUNT(*) {filtered_accounts}", params).fetchone()[0]
    pages = max(1, (matched + PAGE_SIZE - 1) // PAGE_SIZE)
    number = max(1, min(pages, int(query.get("pagina", ["1"])[0])))
    rows = db.execute(
        f"""SELECT a.xuid,p.gamertag,p.last_seen,p.seconds,p.activity,p.activity_since,
                   {telemetry_cols}
            {filtered_accounts}
            ORDER BY COALESCE(p.last_seen,0) DESC, a.xuid
            LIMIT ? OFFSET ?""",
        (*params, PAGE_SIZE, (number - 1) * PAGE_SIZE),
    ).fetchall()
    links = []
    for target, caption in ((number - 1, "Página anterior"), (number + 1, "Próxima página")):
        if 1 <= target <= pages:
            link_params = urlencode(dict(q=search, status=view, plataforma=plat_filter,
                                        assinatura=sub_filter, pagina=target))
            links.append(f'<a href="/?{escape(link_params)}#contas">{tr(caption)}</a>')
    navigation = f'<p>{number} / {pages} · {" · ".join(links)}</p>' if links else ""
    xuids = tuple(row["xuid"] for row in rows)
    balances, avatar_hashes, cached_large_credits = _account_page_data(db, xuids, has_rooms)
    plat_history = user_platforms(db, xuids, has_plat_history)
    gamertags_seen = {}
    cards_html = []
    for row in rows:
        xuid = row["xuid"]
        if row["gamertag"]:
            gamertags_seen[xuid] = row["gamertag"]
        is_online, activity_html = card_activity(row, now)
        avatar_hash = avatar_hashes.get(xuid, STARTER_AVATAR_HASH)
        gamertag = escape(row["gamertag"] or xuid)
        plat_html = (
            platform_badges(row["platform"], plat_history.get(xuid, ()))
            if row["platform"] or plat_history.get(xuid)
            else f'<span class="badge">{escape(tr("Sem plataforma"))}</span>'
        )
        sub_html = f' {subscription_badge(row["subscription"])}' if row["subscription"] else ""
        gold = balances.get(xuid, 0)
        gold_val = f"{gold:+,}" if gold < 0 else f"{gold:,}"
        online_cls = " is-online" if is_online else ""
        cards_html.append(
            f'<a class="account-card{online_cls}" href="/usuarios/{xuid}">'
            f'<img src="/avatar/{avatar_hash}.png" width="64" height="64" alt="" loading="lazy" decoding="async">'
            f'<div class="account-info">'
            f'<div class="account-top"><strong class="account-name">{gamertag}</strong>'
            f'<span class="account-gold">{gold_val} Gold</span></div>'
            f'<div class="account-meta">{plat_html}{sub_html}</div>'
            f'<div class="account-status">{activity_html}</div>'
            f'</div></a>'
        )
    accounts_block = (
        f'<div class="account-grid">{"".join(cards_html)}</div>'
        if cards_html else f'<p class="muted">{escape(tr("Nenhum registro."))}</p>'
    )
    options = "".join(f'<option value="{value}" {"selected" if value == view else ""}>{tr(name)}</option>'
                      for value, name in (("todos", "Todos"), ("online", "Online"),
                                          ("streaming", "Transmitindo"), ("offline", "Offline")))
    plat_options = "".join(
        f'<option value="{escape(value)}" {"selected" if value == plat_filter else ""}>{escape(label)}</option>'
        for value, label in (("todos", tr("Todos")), *((p, p) for p in PLATFORM_ORDER), ("sem-plataforma", tr("Não informada")))
    )
    sub_options = "".join(
        f'<option value="{escape(value)}" {"selected" if value == sub_filter else ""}>{escape(label)}</option>'
        for value, label in (("todas", tr("Todas")),
                             *((k, SUBSCRIPTION_LABELS[k][0]) for k in SUBSCRIPTION_ORDER),
                             ("sem-assinatura", tr("Não informada")))
    )
    if cached_large_credits:
        missing_gt = list({c[1] for c in cached_large_credits if c[1] not in gamertags_seen})
        if missing_gt:
            placeholders = ",".join("?" for _ in missing_gt)
            for gx, gt in db.execute(
                f"SELECT xuid, gamertag FROM admin_presence WHERE xuid IN ({placeholders})",
                missing_gt,
            ):
                if gt:
                    gamertags_seen[gx] = gt
    large_credits = [
        (
            timestamp(created),
            f'<a href="/usuarios/{cxuid}#gold">{escape(gamertags_seen.get(cxuid) or cxuid)}</a>',
            escape(tr(describe_ledger_ref(ref))),
            f'<strong class="attention">+{delta:,}</strong>',
        )
        for _rid, cxuid, ref, delta, created in cached_large_credits
    ]
    minigames_live_lbl = escape(tr("%1 nos minigames").replace("%1", f"{minigames_online:,}"))
    open_feedback = agg[13]
    feedback_banner = (
        f'<p class="feedback-callout"><a href="/feedback">{escape(tr("Feedbacks dos jogadores"))}</a> · '
        f'<strong class="{"attention" if open_feedback else "muted"}">'
        f'{escape(tr("%1 em aberto").replace("%1", f"{open_feedback:,}"))}</strong></p>'
    )
    return page("Usuários do Loft", f"""{feedback_banner}
<div class="metrics top-metrics"><div><strong>{total_users:,}</strong><span>{tr("Usuários cadastrados")}</span></div>
<div><strong>{online_users:,}</strong><span>Online</span><small class="online">{minigames_live_lbl}</small></div>
<div><strong>{offline_users:,}</strong><span>Offline</span></div>
<div><strong>{top_plat_html}</strong><span>{tr("Plataforma com mais pessoas online agora")}</span></div></div>
<section><h2>{tr("Plataformas")}</h2><div class="metrics">{plat_cards}</div></section>
<section><h2>{tr("Atividade observada")}</h2><div class="metrics">{activity}</div>
<h3 class="subhead">{tr("Minigames")} · <span class="online">{minigames_live_lbl}</span></h3>{minigame_telemetry_table(game_stats)}</section>
<section id="contas"><h2>{tr("Contas")}</h2>
<form class="filters" method="get" action="/"><label>{tr("Gamertag ou XUID")} <input name="q" value="{escape(search)}" maxlength="64"></label>
<label>{tr("Plataforma")} <select name="plataforma">{plat_options}</select></label>
<label>{tr("Assinatura")} <select name="assinatura">{sub_options}</select></label>
<label>{tr("Presença")} <select name="status">{options}</select></label><button>{tr("Buscar")}</button></form>
<p class="muted">{tr("A presença do PSBox expira após 60 s. Chilling indica ausência de partida recente (até 10 min). Horários de Brasília.")}</p>
{accounts_block}{navigation}</section>
<section><h2>{tr("Créditos recentes de 100 Gold ou mais")}</h2>
{table(("Data (Brasília)", "Conta", "Origem", "Variação"), large_credits)}</section>""", refresh_seconds=60)


def avatar_config(db, xuid):
    if not _has_table(db, "room_edits"):
        return STARTER_AVATAR
    row = db.execute(
        "SELECT CASE WHEN json_valid(state) THEN json_extract(state, '$.avatarConfig') END FROM room_edits WHERE xuid=?",
        (xuid,),
    ).fetchone()
    parsed = json.loads(row[0]) if row and row[0] else None
    return {**STARTER_AVATAR, **parsed} if isinstance(parsed, dict) else STARTER_AVATAR


def account_detail(db, xuid, query, now, password):
    row = db.execute("""SELECT a.xuid,p.* FROM accounts a LEFT JOIN admin_presence p USING (xuid)
                        WHERE a.xuid=?""", (xuid,)).fetchone()
    if row is None:
        raise LookupError
    presence, game = status(row, now)
    name = escape(row["gamertag"] or xuid)
    has_rooms = _schema_caps(db)[2]
    avatar_hashes = _page_avatars(db, (xuid,), has_rooms)
    gold = balance(db, xuid)
    avatar_hash = avatar_hashes.get(xuid, STARTER_AVATAR_HASH)
    passive_today = passive_gold_today(db, xuid, now)
    antes = int(query.get("antes", [str(1 << 62)])[0])
    pres_agg = db.execute(
        """SELECT COUNT(*), COALESCE(MAX(rowid), 0), COALESCE(SUM(delta), 0), COALESCE(MAX(created), 0)
           FROM ledger WHERE xuid=? AND delta!=0 AND (ref='presence' OR ref LIKE 'presence:%')""",
        (xuid,),
    ).fetchone()
    if pres_agg[0] <= 1:
        ledger = [
            (item["rowid"], item["ref"], item["delta"], item["created"])
            for item in db.execute(
                """SELECT rowid,ref,delta,created FROM ledger
                   WHERE xuid=? AND delta!=0 AND rowid<?
                   ORDER BY rowid DESC LIMIT ?""",
                (xuid, antes, PAGE_SIZE + 1),
            )
        ]
    else:
        non_pres = [
            (item["rowid"], item["ref"], item["delta"], item["created"])
            for item in db.execute(
                """SELECT rowid,ref,delta,created FROM ledger
                   WHERE xuid=? AND delta!=0 AND rowid<? AND ref!='presence' AND ref NOT LIKE 'presence:%'
                   ORDER BY rowid DESC LIMIT ?""",
                (xuid, antes, PAGE_SIZE + 1),
            )
        ]
        if pres_agg[2] != 0 and pres_agg[1] < antes:
            non_pres.append((pres_agg[1], "presence", pres_agg[2], pres_agg[3]))
            non_pres.sort(key=lambda r: r[0], reverse=True)
        ledger = non_pres[:PAGE_SIZE + 1]
    ledger_rows = []
    for _rid, ref, delta, created in ledger[:PAGE_SIZE]:
        is_presence = ref == "presence" or ref.startswith("presence:")
        source = tr("Tempo online") if is_presence else tr(describe_ledger_ref(ref))
        ref_label = "presence" if is_presence else ref
        delta_class = (
            "positive" if is_presence and delta > 0
            else "attention" if delta >= 100
            else "positive" if delta > 0
            else ""
        )
        ledger_rows.append((timestamp(created), escape(source), f'<code>{escape(ref_label)}</code>',
                            f'<strong class="{delta_class}">{delta:+,}</strong>'))
    more = f'<p><a href="?antes={ledger[PAGE_SIZE-1][0]}#gold">Transações anteriores →</a></p>' if len(ledger) > PAGE_SIZE else ""
    cards = db.execute("SELECT card,quantity FROM collection WHERE xuid=? ORDER BY card", (xuid,)).fetchall()
    options = _card_options_html(language.get())
    audit = db.execute("""SELECT kind, card, amount, reason, created FROM admin_grants
                          WHERE xuid=? ORDER BY created DESC,rowid DESC LIMIT 50""", (xuid,)).fetchall()
    audit_rows = [(timestamp(item["created"]), f'+{item["amount"]:,} Gold' if item["kind"] == "gold"
                   else f'+{item["amount"]} × {escape(label_card(item["card"]))}', escape(item["reason"])) for item in audit]
    request_id = secrets.token_hex(16)
    csrf = grant_token(password, xuid, request_id)
    result = f'<p class="positive" role="status">{tr("Ajuste registrado.")}</p>' if query.get("ajuste") == ["ok"] else ""
    row_keys = row.keys()
    user_plat = row["platform"] if "platform" in row_keys else None
    user_sub = row["subscription"] if "subscription" in row_keys else None
    user_plat_history = user_platforms(db, (xuid,)).get(xuid, [])
    if user_plat_history:
        user_plat_html = " · ".join(
            platform_badge(plat) + (f' <span class="muted">v{escape(version)}</span>' if version else "")
            for plat, version, _seen in sorted(user_plat_history, key=lambda h: h[0] != user_plat)
        )
    else:
        user_plat_html = platform_badge(user_plat)
    streaming_secs = row["streaming_seconds"] if "streaming_seconds" in row_keys else 0
    user_game_stats = _minigame_stats(db, xuid)
    user_feedback_html = user_feedback_section(db, xuid, password)
    return page(name, f"""
<p><a href="/">{tr("← Todas as contas")}</a></p>
<section class="profile"><img src="/avatar/{avatar_hash}.png" alt="{tr('Avatar do Loft')}" width="128" height="128" decoding="async">
<div><p>{presence} · {game}</p>
<p class="profile-meta">{tr("Plataforma")}: {user_plat_html} · {tr("Assinatura")}: {subscription_badge(user_sub)}</p>
<p><a href="#comportamento">{tr("Comportamento")}</a> · {tr("Última versão")}: {escape((row["app_version"] if "app_version" in row_keys else None) or "—")}</p>
<p class="muted">XUID {xuid} · {tr("Último sinal")} {timestamp(row["last_seen"])} (Brasília)</p>
<div class="metrics"><div><strong>{gold:,}</strong><span>Gold</span></div>
<div><strong>{passive_today:,} / {PASSIVE_DAILY_GOLD_CAP:,}</strong><span>{tr("Gold passivo diário (renova às 21h de Brasília)")}</span></div>
<div><strong>{duration(row["seconds"])}</strong><span>{tr("Tempo online observado")}</span></div>
<div><strong>{duration(streaming_secs)}</strong><span>{tr("Tempo em transmissão")}</span></div>
<div><strong>{len(cards)}</strong><span>{tr("Cartas e variantes distintas")}</span></div></div></div></section>
{user_timeline(db, xuid, query)}
{account_behavior(db, xuid, query)}
<section id="minigames"><h2>{tr("Minigames")}</h2>{minigame_telemetry_table(user_game_stats)}</section>
<section id="ajustes"><h2>{tr("Ajuste de suporte")}</h2>{result}
<form method="post" action="/usuarios/{xuid}/ajuste" class="adjust">
<input type="hidden" name="request_id" value="{request_id}"><input type="hidden" name="csrf" value="{csrf}">
<label>{tr("Crédito")} <select name="card"><option value="">Gold</option>{options}</select></label>
<label>{tr("Quantidade")} <input required type="number" name="amount" min="1" max="1000000"></label>
<label>{tr("Motivo")} <input required name="reason" minlength="3" maxlength="240"></label>
<button>{tr("Aplicar ajuste positivo")}</button></form>
{table(("Data (Brasília)", "Ajuste", "Motivo"), audit_rows, "Nenhum ajuste manual registrado.")}</section>
{user_feedback_html}
<section id="gold"><h2>{tr("Histórico de Gold")}</h2><p class="muted">{tr("Créditos individuais de pelo menos 100 Gold aparecem destacados para revisão.")}</p>
{table(("Data (Brasília)", "Origem", "Referência", "Variação"), ledger_rows)}{more}</section>
<section><h2>{tr("Coleção TCG")}</h2>{table(("Carta", "ID e variante", "Quantidade"),
    [(escape(label_card(item["card"])), escape(item["card"]), item["quantity"]) for item in cards])}</section>""")


def grant_token(password, xuid, request_id):
    return digest(password, f"grant:{xuid}:{request_id}".encode(), "sha256").hex()


def grant(db, xuid, request_id, card, amount, reason, now):
    with db:
        db.execute("BEGIN IMMEDIATE")
        previous = db.execute("SELECT xuid,card,amount,reason FROM admin_grants WHERE request_id=?",
                              (request_id,)).fetchone()
        if previous:
            if tuple(previous) != (xuid, card, amount, reason):
                raise ValueError
            return
        if not db.execute("SELECT 1 FROM accounts WHERE xuid=?", (xuid,)).fetchone():
            raise LookupError
        db.execute("INSERT INTO admin_grants VALUES(?,?,?,?,?,?,?)",
                   (request_id, xuid, "card" if card else "gold", card, amount, reason, now))
        if card:
            db.execute("""INSERT INTO collection VALUES(?,?,?) ON CONFLICT(xuid,card)
                          DO UPDATE SET quantity=quantity+excluded.quantity""", (xuid, card, amount))
        # Advance the snapshot version without causing a conflict in an open room editor.
        db.execute("INSERT INTO ledger(xuid,ref,delta,created) VALUES(?,?,?,?)",
                   (xuid, "admin-grant:" + request_id, 0 if card else amount, now))


SCREEN_LABELS = {"loft": "No Loft", "dashboard": "Dashboard do PSBox", "streaming": "Transmitindo",
                 "other": "Outra tela", "unknown": "Tela não informada", "offline": "Offline"}


SALE_GROUPS = {"avatar": "Itens de avatar", "furniture": "Móveis",
               "room": "Personalizações do Loft", "consumable": "Consumíveis"}


def sale_rows(db, xuid=None):
    consumables = tuple(CATALOG["consumables"])
    marks = ",".join("?" for _ in consumables)
    where = "WHERE xuid=?" if xuid is not None else ""
    account = (xuid,) if xuid is not None else ()
    return db.execute(f"""WITH sales AS (
        SELECT xuid,category,item,quantity FROM cart_sales {where}
        UNION ALL SELECT xuid,CASE WHEN item IN ({marks}) THEN 'consumable' ELSE 'furniture' END,
                         item,COUNT(*) FROM purchases {where} GROUP BY xuid,item)
        SELECT CASE WHEN category IN ('wear','color') THEN 'avatar' ELSE category END AS section,
               item,SUM(quantity) AS units,COUNT(DISTINCT xuid) AS buyers FROM sales
        GROUP BY section,item ORDER BY units DESC,item""", (*account, *consumables, *account))


def sale_label(item):
    kinds = {"outfit": "Roupa", "hair_color": "Cor de cabelo", "wall": "Parede",
             "floor": "Piso", "winDecor": "Janela", "accessory": "Acessório",
             "pants": "Calça", "shoe": "Calçado", "surface_color": "Cor de superfície"}
    kind, sep, name = item.partition(":")
    if sep:
        return escape(f"{tr(kinds.get(kind, kind))} · {name}")
    return escape(tr(SHOP_NAMES.get(item.partition("@")[0], item)))


def account_behavior(db, xuid, query):
    if not _has_table(db, "cart_sales"):
        return ""
    selected = query.get("compra", ["all"])[0]
    term = query.get("item", [""])[0].strip()[:80]
    rows = []
    for group, item, qty, _ in sale_rows(db, xuid):
        label = sale_label(item)
        if selected in ("all", group) and term.casefold() in f"{item} {label}".casefold():
            rows.append((tr(SALE_GROUPS[group]), label, str(qty)))
    packs = ""
    if _has_table(db, "booster_sales"):
        purchases = [(escape(name), str(qty)) for name,qty in db.execute(
            """SELECT b.name,s.quantity FROM booster_sales s JOIN booster_sets b ON b.code=s.set_code
               WHERE s.xuid=? ORDER BY s.quantity DESC,b.code""", (xuid,))]
        if purchases:
            packs = "<h3>Boosters comprados</h3>" + table(("Coleção", "Pacotes"), purchases)
    options = select_options({"all": "Todas", **SALE_GROUPS}, selected)
    return f'''<section id="comportamento"><h2>Comportamento da conta</h2>
<form class="filters" method="get" action="/usuarios/{xuid}#comportamento">
<label>Categoria <select name="compra">{options}</select></label>
<label>Item <input name="item" maxlength="80" value="{escape(term)}"></label><button>{tr("Buscar")}</button></form>
{table(("Categoria", "Item", "Unidades compradas"), rows, "Nenhuma compra registrada para esta seleção.")}{packs}</section>'''


ACTIVITY_LABELS = {"loft": "Loft sem minigame", "streaming": "Transmitindo",
                   "dashboard": "Dashboard do PSBox", **GAMES, "other": "Outra tela", "unknown": "Tela não informada"}
LIVE_USERS_SQL = """SELECT xuid,CASE WHEN screen='dashboard' THEN 'dashboard'
    WHEN screen='streaming' OR (screen IS NULL AND activity='streaming' AND activity_since>=?) THEN 'streaming'
    WHEN screen='other' THEN 'other'
    WHEN activity IN ('uno','poker','kart','tcg') AND activity_since>=? THEN activity
    ELSE COALESCE(screen,'unknown') END AS location FROM admin_presence WHERE last_seen>=?"""


def people_url(kind, key, number=1):
    return "/comportamento/usuarios?" + escape(urlencode(dict(tipo=kind, chave=key, pagina=number)))


def behavior_people(db, query, now):
    kind = query.get("tipo", [""])[0]
    key = query.get("chave", [""])[0]
    if kind == "atividade" and key in ACTIVITY_LABELS:
        source = f"SELECT xuid,NULL AS qty FROM ({LIVE_USERS_SQL}) WHERE location=?"
        params = (now-600, now-600, now-60, key)
        title = ACTIVITY_LABELS[key]
    elif kind == "booster":
        collection = db.execute("SELECT name FROM booster_sets WHERE code=?", (key,)).fetchone()
        if not collection:
            raise LookupError
        source = "SELECT xuid,quantity AS qty FROM booster_sales WHERE set_code=?"
        params = (key,)
        title = "Compradores de boosters"
    elif kind == "compradores":
        source = """SELECT xuid,SUM(qty) AS qty FROM (
                    SELECT xuid,quantity AS qty FROM cart_sales WHERE item=?
                    UNION ALL SELECT xuid,1 FROM purchases WHERE item=?) GROUP BY xuid"""
        params = (key, key)
        title = "Compradores"
    elif kind == "colecao" and key in CARDS:
        source = "SELECT xuid,quantity AS qty FROM collection WHERE card=? AND quantity>0"
        params = (key,)
        title = "Donos da carta"
    else:
        raise LookupError
    total = db.execute(f"SELECT COUNT(*) FROM ({source})", params).fetchone()[0]
    pages = max(1, (total + PAGE_SIZE - 1) // PAGE_SIZE)
    number = max(1, min(pages, int(query.get("pagina", ["1"])[0])))
    rows = db.execute(f"""SELECT u.xuid,p.gamertag,u.qty FROM ({source}) u
                       LEFT JOIN admin_presence p USING(xuid) ORDER BY u.qty DESC,p.gamertag,u.xuid LIMIT ? OFFSET ?""",
                      (*params, PAGE_SIZE, (number-1)*PAGE_SIZE))
    rows = rows.fetchall()
    hashes = _page_avatars(db, tuple(row["xuid"] for row in rows), _has_table(db, "room_edits"))
    cards = []
    for uid, name, qty in rows:
        detail = f' · {qty} un.' if qty is not None else ""
        cards.append(f'<a class="account-card" href="/usuarios/{escape(uid)}"><img width="64" height="64" '
                     f'loading="lazy" alt="" src="/avatar/{hashes.get(uid, STARTER_AVATAR_HASH)}.png">'
                     f'<div><strong>{escape(name or uid)}</strong><br><small>XUID {escape(uid)}{detail}</small></div></a>')
    navigation = " · ".join(f'<a href="{people_url(kind,key,n)}">{tr(label)}</a>' for n,label in
                            ((number-1,"Página anterior"),(number+1,"Próxima página")) if 1 <= n <= pages)
    item = sale_label(key) if kind == "compradores" else escape(label_card(key)) if kind == "colecao" else ""
    if kind == "booster":
        item = escape(collection[0])
    return page(title, f'<p><a href="/comportamento">← Comportamento</a></p><h2>{item}</h2>'
                f'<p>{total} usuário(s) · {number} / {pages}</p><div class="account-grid">{"".join(cards)}</div>{navigation}')


def swatch(color):
    return f'<svg width="16" height="16" aria-hidden="true"><circle cx="8" cy="8" r="7" fill="{color}" stroke="#aaa"/></svg>'


@lru_cache(maxsize=1024)
def item_preview(group, item):
    parts = item.split(":")
    colors = re.findall(r"#[0-9A-Fa-f]{6}", item)
    if group == "furniture":
        src = "/loja/sprite/" + escape(item.partition("@")[0]) + ".png"
        image = f'<img src="{src}" width="48" height="44" alt="" loading="lazy">'
    elif group == "avatar":
        cfg = dict(STARTER_AVATAR)
        piece = parts[0].split("_")[0]
        if piece in ("outfit","hair","eye","mouth","pants","shoe","accessory"):
            if len(parts)>1 and not parts[1].startswith("#") and parts[1] != "all":
                cfg[piece+"Style"] = parts[1]
            field = piece+"Color"
            if colors:
                rgb = bytes.fromhex(colors[0][1:])
                cfg[field] = int.from_bytes(rgb + b"\xff", "little")
            elif field in cfg and not parts[0].endswith("_all"):
                colors = ["#" + cfg[field].to_bytes(4,"little")[:3].hex().upper()]
        image = f'<img src="{admin_avatar.portrait_data_uri(cfg)}" width="48" height="48" alt="">'
        if piece == "emote":
            image += {"wave":"👋","heart":"♥","dance":"♫","cool":"😎"}.get(parts[-1],"")
    else:
        surface = parts[1] if parts[0].startswith("surface_") else parts[0]
        color = colors[0] if colors else SURFACE_DEFAULT_COLORS.get(surface, "#808080")
        patterns = {"brick":"M0 12h48M0 24h48M12 0v12m24 0v12m-24 0v12",
                    "curtains":"M0 0q8 22 20 0m8 0q12 22 20 0M6 0v32m36-32v32",
                    "blinds":"M0 6h48m-48 7h48m-48 7h48m-48 7h48",
                    "fairy":"M0 3q24 22 48 0m-40 7v5m9-2v5m12-5v5m9-9v5",
                    "checker":"M0 16h48M16 0v32m16-32v32","cyberGrid":"M0 10h48M0 22h48M12 0v32m24-32v32",
                    "woodSlat":"M8 0v32m8-32v32m8-32v32m8-32v32m8-32v32",
                    "stripes":"M8 0v32m12-32v32m12-32v32","herringbone":"M0 0l12 12 12-12 12 12 12-12M0 16l12 12 12-12 12 12 12-12",
                    "tatami":"M0 16h48M20 0v16m12 0v16","planks":"M0 10h48m-48 11h48m-32-21v10m16 0v11",
                    "slate":"M0 14l48-3M12 0l4 13m12 0l4 19"}
        pattern = patterns.get(parts[-1], "")
        image = f'<svg width="48" height="32" aria-label="Amostra"><rect width="48" height="32" rx="3" fill="{color}"/><path d="{pattern}" stroke="#fff" opacity=".6" fill="none"/></svg>'
        if not colors and not parts[0].endswith("_all"):
            colors = [color]
    chips = " ".join(swatch(c) + " " + c for c in colors)
    if parts[0].endswith("_all"):
        chips = "Todas as cores"
    return f'<div class="sale-preview">{image}<span>{sale_label(item)}<small>{chips}</small></span></div>'


INVESTMENT_JS = b"""document.addEventListener('click',function(e){
var b=e.target.closest('button[data-inv-days]');if(!b)return;
var s=b.closest('#investimento');if(!s)return;var d=b.dataset.invDays;
s.querySelectorAll('button[data-inv-days]').forEach(function(x){
var on=x.dataset.invDays===d;x.setAttribute('aria-pressed',on?'true':'false');x.disabled=on;});
s.querySelectorAll('[data-inv-panel]').forEach(function(p){p.hidden=p.dataset.invPanel!==d;});
});
"""


def investment_chart(db, query=None, now=None):
    now = int(time()) if now is None else now
    today = now // 86400 * 86400
    rows = (
        db.execute(
            "SELECT day, category, gold FROM gold_spending_daily WHERE day>=?",
            (today - 29 * 86400,),
        ).fetchall()
        if _has_table(db, "gold_spending_daily")
        else []
    )
    palette = {
        "avatar": "#b99cff",
        "furniture": "#55c9ab",
        "room": "#f1b35d",
        "consumable": "#ff8fa0",
        "tcg_booster": "#76a9ff",
        "tcg_weekly": "#ffd166",
    }
    labels = {
        "avatar": "Itens de avatar",
        "furniture": "Móveis",
        "room": "Personalizações do Loft",
        "consumable": "Consumíveis",
        "tcg_booster": "Boosters TCG",
        "tcg_weekly": "Carta da semana TCG",
    }
    default_days = 7
    buttons = []
    panels = []
    for d, label in ((1, "1 dia"), (7, "7 dias"), (30, "30 dias")):
        active = d == default_days
        buttons.append(
            f'<button type="button" data-inv-days="{d}" aria-pressed="{"true" if active else "false"}"'
            + (" disabled" if active else "")
            + f">{label}</button>"
        )
        start = today - (d - 1) * 86400
        amounts = {}
        for day, cat, gold in rows:
            if day >= start and gold > 0:
                group = "avatar" if cat in ("wear", "color", "avatar") else cat
                amounts[group] = amounts.get(group, 0) + gold
        total = sum(amounts.values())
        if not total:
            body = "<p class=\"muted\">Nenhum gasto registrado neste período.</p>"
        else:
            offset, arcs, legend = 0, [], []
            for group, gold in sorted(amounts.items(), key=lambda pair: -pair[1]):
                color = palette.get(group, "#8b9bb4")
                share = 100 * gold / total
                arcs.append(
                    f'<circle cx="50" cy="50" r="25" fill="none" stroke="{color}" stroke-width="50" '
                    f'pathLength="100" stroke-dasharray="{share} {100-share}" stroke-dashoffset="{-offset}"/>'
                )
                offset += share
                legend.append(f'<li>{swatch(color)} {labels.get(group, group)} · {gold:,} Gold ({share:.1f}%)</li>')
            body = (
                '<div class="investment"><svg viewBox="0 0 100 100" width="140" height="140" role="img" aria-label="Gastos em Gold">'
                + '<g transform="rotate(-90 50 50)">' + "".join(arcs) + '</g></svg><ul>' + "".join(legend) + '</ul></div>'
            )
        panels.append(f'<div data-inv-panel="{d}"{"" if active else " hidden"}>{body}</div>')
    return (
        f'<div class="filters">{"".join(buttons)}</div>'
        + "".join(panels)
        + '<script src="/comportamento.js" defer></script>'
    )


TCG_PAGE_SIZE = 20
CARD_RARITIES = {row[0]: row[1] for row in CATALOG["booster"]["cards"]}
ENERGY_CARDS = {card for card, _, energy, _ in CATALOG["booster"]["cards"] if energy}
RARITY_FILTERS = {"": "Todas", "common": "Comum", "uncommon": "Incomum", "rare": "Rara",
                  "epic": "Épica", "legendary": "Lendária"}
VARIANT_FILTERS = {"": "Todas", "normal": "Normal", "foil": "Foil", "fullart": "Full art"}


def tcg_pack_section(db, query):
    search = query.get("carta", [""])[0].strip()[:100]
    rarity = query.get("raridade", [""])[0]
    variant_filter = query.get("variante", [""])[0]
    if rarity not in RARITY_FILTERS or variant_filter not in VARIANT_FILTERS:
        raise ValueError
    selected = query.get("colecao", [""])[0]
    sets = list(db.execute("""SELECT b.code,b.name,COALESCE(SUM(s.quantity),0),COUNT(s.xuid)
                FROM booster_sets b LEFT JOIN booster_sales s ON s.set_code=b.code
                GROUP BY b.code,b.name ORDER BY 3 DESC,b.code"""))
    choices = {"": "Todas", **{code: name for code,name,_,_ in sets}}
    if selected not in choices:
        raise ValueError
    term = search.casefold()
    matches = []
    for card, pulls in db.execute("""SELECT card,SUM(quantity) AS pulls FROM pack_card_counts
                                  WHERE (?='' OR set_code=?) GROUP BY card ORDER BY pulls DESC,card""", (selected, selected)):
        base, _, variant = card.partition("@")
        if rarity and CARD_RARITIES.get(base) != rarity:
            continue
        if variant_filter and (variant or "normal") != variant_filter:
            continue
        if term in label_card(card).casefold() or term in card.casefold():
            matches.append((card, pulls, base, variant))
    # Stable partition preserves pull count and card ID ordering within each group.
    matches.sort(key=lambda entry: entry[2] in ENERGY_CARDS)
    pages = max(1, (len(matches) + TCG_PAGE_SIZE - 1) // TCG_PAGE_SIZE)
    number = max(1, min(pages, int(query.get("pagina", ["1"])[0])))
    start = (number - 1) * TCG_PAGE_SIZE
    cards = []
    for card, pulls, base, variant in matches[start:start + TCG_PAGE_SIZE]:
        folder = "fullart" if variant == "fullart" else "cards"
        name = escape(label_card(card))
        copies = f'{pulls} {"cópia" if pulls == 1 else "cópias"}'
        cards.append(f'<a class="tcg-card" href="{people_url("colecao", card)}" '
                     f'aria-label="{name}, {copies}. Ver quem tem esta carta">'
                     f'<strong>{name}</strong><img loading="lazy" alt="" '
                     f'src="/tcg/mini/{folder}/{escape(base)}.png"><span>{copies}</span></a>')

    params = dict(carta=search, raridade=rarity, variante=variant_filter, colecao=selected)

    def url(**changes):
        return "/comportamento?" + escape(urlencode({**params, **changes})) + "#tcg"

    controls = (f'<form class="filters" action="/comportamento#tcg"><label>Nome da carta '
                f'<input name="carta" maxlength="100" value="{escape(search)}" type="search"></label>'
                f'<input type="hidden" name="colecao" value="{escape(selected)}">'
                f'<input type="hidden" name="raridade" value="{rarity}">'
                f'<input type="hidden" name="variante" value="{variant_filter}"><button>Buscar</button></form>')
    for title, key, choices in (("Coleção do booster", "colecao", choices), ("Raridade", "raridade", RARITY_FILTERS), ("Variante", "variante", VARIANT_FILTERS)):
        links = []
        for value, label in choices.items():
            current = ' aria-current="true"' if params[key] == value else ""
            links.append(f'<a href="{url(**{key: value})}"{current}>{escape(label)}</a>')
        controls += f'<div class="tcg-filters" role="group" aria-label="{title}"><strong>{title}</strong>{"".join(links)}</div>'
    navigation = " · ".join(f'<a href="{url(pagina=target)}">{label}</a>' for target,label in
                            ((number-1,"Página anterior"),(number+1,"Próxima página")) if 1 <= target <= pages)
    grid = f'<div class="tcg-grid">{"".join(cards)}</div>' if cards else '<p>Nenhuma carta encontrada.</p>'
    sales = [(escape(name), str(qty), f'<a href="{people_url("booster",code)}">{buyers}</a>')
             for code,name,qty,buyers in sets if not selected or selected == code]
    return ('<section id="tcg"><h2>TCG · cartas abertas em pacotes</h2>'
            + table(("Coleção do booster", "Pacotes comprados", "Compradores"), sales) + controls
            + f'<p>Página {number} de {pages} · {len(matches)} resultados</p>' + grid + navigation
            + '<p class="muted">Inclui os recibos antigos ainda disponíveis e as aberturas registradas após a atualização.</p></section>')


EVENT_LABELS = {"visit": "Entrou no Loft", "purchase": "Fez uma compra",
                "win": "Ganhou a partida", "loss": "Perdeu a partida",
                "daily_spin": "Girou a roleta diária"}


def visit_hour(value):
    return datetime.fromtimestamp(value, BRASILIA).strftime("%d/%m/%Y às %Hh (Brasília)")


def user_timeline(db, xuid, query):
    if not _has_table(db, "loft_events"):
        return ""
    latest = db.execute("SELECT MAX(created) FROM loft_events WHERE xuid=? AND kind='visit'", (xuid,)).fetchone()[0]
    last = visit_hour(latest) if latest is not None else "Ainda sem entrada confirmada"
    before = int(query.get("evento_antes", [str(1 << 62)])[0])
    events = db.execute("""SELECT id,kind,detail,created FROM loft_events WHERE xuid=? AND id<?
                           AND kind IN ('visit','purchase','win','loss','daily_spin')
                           ORDER BY id DESC LIMIT 21""", (xuid, before)).fetchall()
    rows = []
    for _, kind, detail, at in events[:20]:
        label = tr(EVENT_LABELS[kind])
        rows.append((visit_hour(at) if kind == "visit" else timestamp(at) + " (Brasília)", label,
                     escape(GAMES.get(detail, SHOP_NAMES.get(detail, detail)))))
    more = f'<a href="?evento_antes={events[19][0]}#linha-do-tempo">Eventos anteriores</a>' if len(events)>20 else ""
    return ('<section id="linha-do-tempo"><h2>Linha do tempo</h2>'
            + f'<p><strong>Última entrada no Loft</strong> · {last}</p>'
            + table(("Quando", "Ação", "Detalhe"), rows, "Nenhuma atividade registrada desde a atualização.")
            + more + '</section>')


def economy_periods(db, query, now):
    today = now // 86400 * 86400
    sources = db.execute("""SELECT source,SUM(CASE WHEN day>=? THEN incoming ELSE 0 END),
                      SUM(CASE WHEN day>=? THEN outgoing ELSE 0 END),SUM(incoming),SUM(outgoing)
                      FROM gold_daily WHERE source!='starter' AND day BETWEEN ? AND ? GROUP BY source""",
                         (today-6*86400, today-6*86400, today-29*86400, today))
    incoming = {}
    outgoing = {}
    for source, in7, out7, in30, out30 in sources:
        label = describe_ledger_ref(source + ":")
        if in7 or in30:
            cur = incoming.setdefault(label, [0, 0])
            cur[0] += in7
            cur[1] += in30
        if out7 or out30:
            cur = outgoing.setdefault(label, [0, 0])
            cur[0] += out7
            cur[1] += out30

    def build_rows(bucket):
        if not bucket:
            return []
        tot7 = sum(v[0] for v in bucket.values())
        tot30 = sum(v[1] for v in bucket.values())
        rows = []
        for name, (v7, v30) in sorted(bucket.items(), key=lambda pair: (-pair[1][1], -pair[1][0], pair[0])):
            pct = f"{100 * v30 / tot30:.1f}%" if tot30 else "—"
            rows.append((escape(name), f"{v7:,}" if v7 else "—", f"{v30:,}" if v30 else "—", pct))
        rows.append(("<strong>Total</strong>", f"<strong>{tot7:,}</strong>", f"<strong>{tot30:,}</strong>",
                     "<strong>100%</strong>" if tot30 else "—"))
        return rows

    in_table = table(("Origem", "7 dias", "30 dias", "% (30d)"), build_rows(incoming), "Nenhuma entrada registrada.")
    out_table = table(("Destino", "7 dias", "30 dias", "% (30d)"), build_rows(outgoing), "Nenhuma saída registrada.")
    return (f'<section id="economia"><h2>{tr("Economia")}</h2>'
            f'<h3>{tr("Entradas de Gold")}</h3>{in_table}'
            f'<h3>{tr("Saídas de Gold")}</h3>{out_table}</section>')


def visit_summary(db, now):
    today = now // 86400 * 86400
    rows = []
    for days in (1, 7, 30):
        start = today - (days-1)*86400
        visits, people = db.execute("""SELECT COUNT(*),COUNT(DISTINCT xuid)
                             FROM loft_events WHERE kind='visit' AND created BETWEEN ? AND ?""",(start,now)).fetchone()
        rows.append((str(days), str(visits), str(people)))
    actions = db.execute("""WITH visitors AS (SELECT xuid,MIN(id) AS entry FROM loft_events
                WHERE kind='visit' AND created BETWEEN ? AND ? GROUP BY xuid)
                SELECT e.kind,COUNT(DISTINCT e.xuid)
                FROM visitors v JOIN loft_events e ON e.xuid=v.xuid AND e.id>=v.entry
                WHERE e.kind!='visit' AND e.created BETWEEN ? AND ? GROUP BY e.kind""",
                (today-6*86400, now, today-6*86400, now))
    action_counts = dict(actions)
    action_rows = [(label, str(action_counts.get(k,0))) for k,label in EVENT_LABELS.items() if k!="visit"]
    retention = []
    for days in (1,7):
        cohort, returned = db.execute("""SELECT COUNT(*), COALESCE(SUM(EXISTS(
            SELECT 1 FROM loft_events v WHERE v.xuid=f.xuid AND v.kind='visit'
            AND v.created >= (f.created/86400+?)*86400 AND v.created < (f.created/86400+?+1)*86400)),0)
            FROM (SELECT xuid,MIN(created) AS created FROM loft_events WHERE kind='visit' GROUP BY xuid) f
            WHERE f.created>=? AND f.created<?""",
            (days,days,today-29*86400,today-days*86400)).fetchone()
        retention.append((f"D+{days}",str(cohort),str(returned),f"{100*returned/cohort:.1f}%" if cohort else "—"))
    return ('<section id="visitas"><h2>Visitas confirmadas ao Loft</h2>'
            + table(("Dias", "Entradas no Loft", "Visitantes únicos"),rows)
            + '<h3>Ações dos visitantes · últimos 7 dias</h3>'
            + table(("Após entrar no Loft", "Usuários"),action_rows)
            + '<h3>Retorno após a primeira visita registrada</h3>'
            + table(("Dia do retorno", "Visitantes elegíveis", "Voltaram", "Taxa"),retention)
            + '<p class="muted">Coorte dos últimos 30 dias. O dia do retorno precisa ter terminado (virada às 21h de Brasília).</p></section>')


def behavior_page(db, query, now):
    if not _has_table(db, "cart_sales"):
        return page("Comportamento", "<p>Aguardando a atualização do serviço de economia.</p>")
    counts = dict(db.execute(f"SELECT location,COUNT(*) FROM ({LIVE_USERS_SQL}) GROUP BY location",
                             (now-600, now-600, now-60)))
    metrics = "".join(f'<div><a href="{people_url("atividade",key)}"><strong>{counts.get(key,0)}</strong>'
                      f'<span>{tr(label)}</span></a></div>' for key,label in ACTIVITY_LABELS.items())
    sections = [f'<section><h2>Presença agora</h2><p>{sum(counts.values())} online · sinais dos últimos 60 s</p>'
                f'<div class="metrics">{metrics}</div></section>']
    if _has_table(db, "gold_daily"):
        sections.append(economy_periods(db, query, now))
        sections.append(visit_summary(db, now))
    if _has_table(db, "cart_spending"):
        sections.append('<section id="investimento"><h2>Investimento em Gold</h2>' + investment_chart(db, query, now) + "</section>")
    rankings = {"avatar": [], "furniture": [], "room": []}
    for group, item, qty, buyers in sale_rows(db):
        if group in rankings:
            link = (f'<a href="{people_url("compradores", item)}" title="Ver quem comprou">'
                    f'{qty} · {buyers} {"comprador" if buyers == 1 else "compradores"}</a>')
            rankings[group].append((item_preview(group, item), link))
    titles = {"avatar": "Itens de avatar mais vendidos", "furniture": "Móveis mais vendidos",
              "room": "Personalizações do Loft mais vendidas"}
    for group, rows in rankings.items():
        sections.append(f'<section id="{group}"><h2>{titles[group]}</h2>'
                        + table(("Item", "Unidades compradas"), rows, "Nenhuma venda registrada.")
                        + "</section>")
    if _has_table(db, "booster_sets"):
        sections.append(tcg_pack_section(db, query))
    sections.append('<p class="muted">Vendas confirmadas em Gold. O detalhamento dos carrinhos começa '
                    'com a atualização do serviço.</p>')
    return page("Comportamento", "".join(sections), refresh_seconds=60)


def shop_token(password, request_id, version):
    return digest(password, f"shop-price:{request_id}:{version}".encode(), "sha256").hex()


def visibility_token(password, item, action):
    return digest(password, f"shop-visibility:{item}:{action}".encode(), "sha256").hex()


SHOP_ITEMS_PER_PAGE = 12


def shop_page(db, query, password):
    search = query.get("busca", [""])[0].strip()[:80]
    prices = shop_price_overrides(db)
    hidden_items = shop_hidden_items(db)
    versions = dict(db.execute("SELECT item, MAX(id) FROM shop_price_changes GROUP BY item"))
    columns = {False: [], True: []}
    matches = []
    term = search.casefold()
    for item, default in sorted(CATALOG["prices"].items()):
        original = SHOP_NAMES.get(item, item)
        label = tr(original)
        if term in f"{item} {label} {original}".casefold():
            matches.append((item, default, label))

    pages = max(1, (len(matches) + SHOP_ITEMS_PER_PAGE - 1) // SHOP_ITEMS_PER_PAGE)
    number = max(1, min(pages, int(query.get("pagina", ["1"])[0])))
    offset = (number - 1) * SHOP_ITEMS_PER_PAGE
    search_field = (f'<input type="hidden" name="busca" value="{escape(search)}">'
                    f'<input type="hidden" name="pagina" value="{number}">')
    links = []
    for target, caption in ((number - 1, "Página anterior"), (number + 1, "Próxima página")):
        if 1 <= target <= pages:
            params = urlencode(dict(busca=search, pagina=target))
            links.append(f'<a href="/loja?{escape(params)}">{tr(caption)}</a>')
    navigation = f'<p>{number} / {pages} · {" · ".join(links)}</p>' if links else ""
    for item, default, label in matches[offset:offset + SHOP_ITEMS_PER_PAGE]:
        description = tr(SHOP_DESCRIPTIONS.get(item, ""))
        current = prices.get(item, default)
        request_id = secrets.token_hex(16)
        version = versions.get(item, 0)
        csrf = shop_token(password, request_id, version)
        form = f'''<form action="/loja" method="post" class="price-form">{search_field}
<input type="hidden" name="item" value="{escape(item)}">
<input type="hidden" name="request_id" value="{request_id}">
<input type="hidden" name="version" value="{version}">
<input type="hidden" name="csrf" value="{csrf}">
<input type="number" name="price" min="1" max="{MAX_SHOP_PRICE}" value="{current}" required aria-label="{tr('Novo preço')}">
<button name="action" value="save">{tr("Salvar")}</button>
{(f'<button name="action" value="reset">{tr("Restaurar padrão")}</button>' if item in prices else '')}
</form>'''
        hidden = item in hidden_items
        action = "show" if hidden else "hide"
        visibility = f'''<form action="/loja/visibilidade" method="post" class="price-form">{search_field}
<input type="hidden" name="item" value="{escape(item)}">
<input type="hidden" name="action" value="{action}">
<input type="hidden" name="csrf" value="{visibility_token(password, item, action)}">
<span>{tr("Oculto" if hidden else "Visível")}</span>
<button>{tr("Mostrar na loja" if hidden else "Esconder da loja")}</button>
</form>'''
        picture = f'<img src="/loja/sprite/{escape(item)}.png" width="72" height="60" loading="lazy" alt="">'
        columns[hidden].append(f'''<article class="shop-card" id="item-{escape(item)}">
<div class="shop-item">{picture}<div><strong>{escape(label)}</strong><small>{escape(item)}</small>
<span>{current} Gold · {tr("Padrão")} {default} Gold</span><small>{escape(description)}</small></div></div>
{form}{visibility}</article>''')
    history = db.execute("""SELECT item, previous_price, price, created
                            FROM shop_price_changes ORDER BY id DESC LIMIT 30""")
    log = [(timestamp(row["created"]), escape(tr(SHOP_NAMES.get(row["item"], row["item"]))),
            str(row["previous_price"]), str(row["price"]) if row["price"] is not None else tr("Padrão")) for row in history]
    notices = {"1": "Preço atualizado.", "hide": "Item escondido da loja.", "show": "Item visível na loja."}
    message = notices.get(query.get("salvo", [""])[0])
    notice = f'<p class="notice">{tr(message)}</p>' if message else ""
    return page("Preços da loja", notice + f'''<form action="/loja" class="filters">
<input name="busca" value="{escape(search)}" placeholder="{tr('Buscar item')}" aria-label="{tr('Buscar item')}">
<button>{tr("Buscar")}</button></form>
<p id="shop-feedback" role="status" aria-live="polite"
data-updated="{escape(tr('Item atualizado.'))}"
data-failed="{escape(tr('Não foi possível salvar. Tente novamente.'))}"
data-refresh-failed="{escape(tr('Não foi possível atualizar a tela. Confira o catálogo antes de reenviar.'))}"
data-conflict="{escape(tr('O preço mudou em outra sessão. Atualize o catálogo antes de tentar novamente.'))}"></p>
<div class="shop-columns">
<section><h2>{tr("Em exibição")}</h2><div id="shop-visible" class="shop-list" data-empty="{tr('Nenhum item')}">{''.join(columns[False])}</div></section>
<section><h2>{tr("Ocultos")}</h2><div id="shop-hidden" class="shop-list" data-empty="{tr('Nenhum item')}">{''.join(columns[True])}</div></section>
</div>
{navigation}
<script src="{_asset_url('/loja.js', ROOT / 'admin_shop.js')}" defer></script>
<p><a href="/comportamento#furniture">Móveis mais vendidos</a></p>
<section id="shop-history"><h2>{tr("Histórico de alterações")}</h2>
{table(("Data (Brasília)", "Item", "Anterior", "Novo"), log)}</section>''')


def change_shop_price(db, item, request_id, version, price, now):
    with db:
        db.execute("BEGIN IMMEDIATE")
        previous = db.execute("SELECT item, price FROM shop_price_changes WHERE request_id=?",
                              (request_id,)).fetchone()
        if previous:
            if tuple(previous) != (item, price):
                raise ValueError
            return True
        current = db.execute("SELECT id, price FROM shop_price_changes WHERE item=? ORDER BY id DESC LIMIT 1",
                             (item,)).fetchone()
        if version != (current["id"] if current else 0):
            return False
        default = CATALOG["prices"][item]
        before = current["price"] if current and current["price"] is not None else default
        db.execute("INSERT INTO shop_price_changes(request_id,item,previous_price,price,reason,created) VALUES(?,?,?,?,?,?)",
                   (request_id, item, before, price, "", now))
        return True


REPORT_STATES = {"open": "Em aberto", "resolved": "Resolvido", "archived": "Arquivado"}
REPORT_CATEGORIES = {"": "Sem classificação", "crash": "Travamento ou crash", "network": "Rede",
                     "stream": "Streaming", "ui": "Interface", "other": "Outro"}
REPORT_ORDER = {"recent": "Mais recentes", "count": "Mais ocorrências", "oldest": "Mais antigos"}


def report_snapshot():
    global _REPORT_SUMMARY_CACHE
    path = (Path(os.environ["PSBOX_ECONOMY_DB"]).parent / "bug-reports" / "summary.json").resolve()
    st = path.stat()
    key = (str(path), st.st_mtime_ns, st.st_size)
    with _STATE_LOCK:
        cached = _REPORT_SUMMARY_CACHE
        if cached is not None and cached[:3] == key:
            return cached[3]
    if st.st_size > 768 * 1024:
        raise ValueError
    with path.open("rb") as source:
        raw = source.read(768 * 1024 + 1)
    if len(raw) > 768 * 1024:
        raise ValueError
    summary = json.loads(raw)
    if not isinstance(summary["generated_at"], int) or not isinstance(summary["groups"], list) or len(summary["groups"]) > 200:
        raise ValueError
    for group in summary["groups"]:
        group["_group_id"] = report_group_id(group)
    with _STATE_LOCK:
        _REPORT_SUMMARY_CACHE = (*key, summary)
    return summary


def report_group_id(group):
    cached = group.get("_group_id")
    if cached:
        return cached
    fields = ("platform", "release", "kind", "stage", "context")
    return hashlib.sha256(json.dumps([group[key] for key in fields]).encode()).hexdigest()


def report_token(password, group_id):
    return digest(password, f"report-triage:{group_id}".encode(), "sha256").hex()


def select_options(choices, selected):
    return "".join(f'<option value="{escape(key)}"{" selected" if key == selected else ""}>{escape(tr(label))}</option>'
                   for key, label in choices.items())


def report_log_directory(group_id):
    return Path(os.environ["PSBOX_ECONOMY_DB"]).parent / "report-attachments" / group_id


def report_log_page(group_id, occurrence, path, query):
    term = query.get("q", [""])[0][:160].strip()
    requested_page = max(1, int(query.get("pagina", ["1"])[0]))
    matched, shown = 0, []
    offset = (requested_page - 1) * 250
    with path.open("r", encoding="utf-8", errors="replace") as source:
        for number, line in enumerate(source, 1):
            if term and term.casefold() not in line.casefold():
                continue
            if offset <= matched < offset + 250:
                shown.append(f"{number:>6}  {escape(line.rstrip())}")
            matched += 1
    base = f"/relatorios/log/{group_id}/{occurrence}"
    navigation = []
    if requested_page > 1:
        navigation.append(f'<a href="{base}?{escape(urlencode({"q":term,"pagina":requested_page-1}))}">Página anterior</a>')
    if offset + len(shown) < matched and shown:
        navigation.append(f'<a href="{base}?{escape(urlencode({"q":term,"pagina":requested_page+1}))}">Próxima página</a>')
    lines = "\n".join(shown)
    return page("xcloud.log", f"""
<p><a href="/relatorios">Voltar aos relatórios</a> ·
<a href="{base}/baixar">Baixar xcloud.log completo</a></p>
<p class="muted">Ocorrência <code>{occurrence}</code></p>
<form class="filters" action="{base}">
<label>Buscar no log <input name="q" maxlength="160" value="{escape(term)}"></label>
<button>Buscar</button> <a href="{base}">Limpar</a>
</form>
<p>{matched} linhas encontradas · Página {requested_page} · {' · '.join(navigation)}</p>
<div class="table"><pre>{lines}</pre></div>""")


def report_detail(group_id, password):
    group = next((g for g in report_snapshot()["groups"] if report_group_id(g) == group_id), None)
    if group is None:
        raise LookupError
    with closing(connect()) as db:
        meta = (db.execute("SELECT state,category,title,note FROM bug_report_triage WHERE group_id=?",
                           (group_id,)).fetchone() if _has_table(db, "bug_report_triage") else None)
    current_state, current_category, custom_title, note = meta or ("open", "", "", "")
    edit = f'''<details><summary>{tr("Editar triagem")}</summary>
<form class="filters" action="/relatorios" method="post">
<input type="hidden" name="id" value="{group_id}">
<input type="hidden" name="csrf" value="{report_token(password, group_id)}">
<label>{tr("Título")} <input name="title" maxlength="100" value="{escape(custom_title)}"></label>
<label>{tr("Classificação")} <select name="category">{select_options(REPORT_CATEGORIES, current_category)}</select></label>
<label>{tr("Notas")} <textarea name="note" maxlength="800">{escape(note)}</textarea></label>
<button name="action" value="save">{tr("Salvar")}</button>
<button name="action" value="{'open' if current_state == 'resolved' else 'resolved'}">{tr("Reabrir" if current_state == "resolved" else "Marcar como resolvido")}</button>
<button name="action" value="{'open' if current_state == 'archived' else 'archived'}">{tr("Restaurar" if current_state == "archived" else "Arquivar")}</button>
<button name="action" value="deleted">{tr("Excluir")}</button>
</form></details>'''
    event_names = {
        "device-code-used": "Microsoft recusou o código de login já utilizado (AADSTS70000)",
        "invalid-grant": "Microsoft recusou a autorização (invalid_grant)",
        "device-code-timeout": "Tempo esgotado ao consultar o código de login",
        "login-invalid-country": "Login recusado por região (InvalidCountry)",
        "login-http-429": "Limite de tentativas de login (HTTP 429)",
        "dns-failed": "Falha de resolução DNS",
        "server-stop": "Xbox encerrou a transmissão (KickForStopCommand)",
        "session-stopped": "Sessão encerrada",
        "catalog-entered": "O app voltou ao catálogo",
        "catalog-presented": "Primeiro quadro do catálogo exibido",
        "watchdog-stall": "Watchdog detectou travamento",
    }
    events = group.get("events", [])
    diagnostics = ''.join(f"<li>{escape(tr(event_names[event]))}</li>" for event in events if event in event_names)
    trace = (f'<details><summary>{tr("Log de diagnóstico")}</summary><ol>{diagnostics}</ol></details>'
             if diagnostics else f'<p class="muted">{tr("Sem log de diagnóstico")}</p>')
    excerpt = group.get("log") or ""
    original_log = (f'<details open><summary>xcloud.log</summary><pre>{escape(excerpt)}</pre></details>'
                    if excerpt else "")
    logs = []
    for path in sorted(report_log_directory(group_id).glob("*.log"), reverse=True):
        if not re.fullmatch(r"[a-f0-9]{32}", path.stem):
            continue
        try:
            date_label = timestamp(int(path.stat().st_mtime))
        except FileNotFoundError:
            continue
        logs.append(f'<li><a href="/relatorios/log/{group_id}/{path.stem}">Abrir xcloud.log completo</a> · {date_label} (Brasília)</li>')
    attachments = "<ul>" + "".join(logs) + "</ul>" if logs else ""
    caption = " · ".join(escape(group[key]) for key in ("platform", "release", "kind", "stage", "context"))
    return page("Relatórios de falha", f'<p><a href="/relatorios">{tr("Voltar aos relatórios")}</a></p>'
                + f'<h2>{escape(custom_title) or caption}</h2>' + (f'<p>{caption}</p>' if custom_title else "")
                + f'<p>{tr(REPORT_STATES[current_state])} · {tr(REPORT_CATEGORIES[current_category])}</p>'
                + attachments + original_log + trace + edit)


def reports_page(now, query, password):
    title = "Relatórios de falha"
    try:
        summary = report_snapshot()
        date = summary["generated_at"]
        updated = timestamp(date)
    except (OSError, ValueError, OverflowError, TypeError, KeyError):
        return page(title, f'<p class="muted">{tr("Resumo dos relatórios indisponível.")}</p>')
    with closing(connect()) as db:
        overrides = {}
        if _has_table(db, "bug_report_triage"):
            ids = [report_group_id(group) for group in summary["groups"]]
            if ids:
                placeholders = ",".join("?" for _ in ids)
                overrides = {row["group_id"]: row for row in db.execute(
                    f"SELECT group_id,state,category,title FROM bug_report_triage WHERE group_id IN ({placeholders})", ids)}
    state = query.get("estado", ["open"])[0]
    category = query.get("categoria", ["all"])[0]
    order = query.get("ordem", ["recent"])[0]
    if state not in REPORT_STATES and state != "all":
        state = "open"
    if category not in REPORT_CATEGORIES and category != "all":
        category = "all"
    if order not in REPORT_ORDER:
        order = "recent"
    keys = {
        "recent": lambda group: -group["last_seen"],
        "count": lambda group: (-group["occurrences"], -group["last_seen"]),
        "oldest": lambda group: group["first_seen"],
    }
    matches = []
    closed_count = 0
    for group in sorted(summary["groups"], key=keys[order]):
        group_id = report_group_id(group)
        meta = overrides.get(group_id)
        current_state, current_category, custom_title = (
            (meta["state"], meta["category"], meta["title"]) if meta else ("open", "", ""))
        if current_state == "deleted":
            continue
        if current_state in ("resolved", "archived"):
            closed_count += 1
        if state != "all" and current_state != state or category != "all" and current_category != category:
            continue
        matches.append((group, group_id, current_state, current_category, custom_title))
    pages = max(1, (len(matches) + REPORTS_PER_PAGE - 1) // REPORTS_PER_PAGE)
    number = max(1, min(pages, int(query.get("pagina", ["1"])[0])))
    offset = (number - 1) * REPORTS_PER_PAGE
    rows = []
    for group, group_id, current_state, current_category, custom_title in matches[offset:offset + REPORTS_PER_PAGE]:
        caption = f"<strong>{escape(custom_title)}</strong><br>" if custom_title else ""
        rows.append((
            caption + escape(group["platform"]) + " · " + escape(group["release"]),
            " · ".join(escape(group[key]) for key in ("kind", "stage", "context")),
            str(group["occurrences"]), timestamp(group["first_seen"]), timestamp(group["last_seen"]),
            tr(REPORT_STATES[current_state]) + "<br>" + tr(REPORT_CATEGORIES[current_category]) +
            f'<br><a href="/relatorios/grupo/{group_id}">{tr("Ver detalhes")}</a>',
        ))
    filters = f'''<form class="filters" action="/relatorios">
<label>{tr("Estado")} <select name="estado">{select_options({"all": "Todos", **REPORT_STATES}, state)}</select></label>
<label>{tr("Classificação")} <select name="categoria">{select_options({"all": "Todas", **REPORT_CATEGORIES}, category)}</select></label>
<label>{tr("Ordenar por")} <select name="ordem">{select_options(REPORT_ORDER, order)}</select></label>
<button>{tr("Aplicar filtros")}</button></form>'''
    purge_btn = (
        f'''<form class="filters" action="/relatorios/limpar" method="post">
<input type="hidden" name="csrf" value="{report_token(password, 'purge-closed')}">
<button>{tr("Excluir resolvidos e arquivados")} ({closed_count})</button></form>'''
        if closed_count else ""
    )
    stale = f'<p class="muted">{tr("Resumo desatualizado.")}</p>' if now - date > 60 else ""
    limit = f'<p class="muted">{tr("Exibindo os 200 grupos mais recentes.")}</p>' if summary.get("truncated") else ""
    headers = ("Plataforma", "Diagnóstico", "Ocorrências", "Primeiro registro", "Último registro", "Triagem")
    links = []
    for target, label in ((number - 1, "Página anterior"), (number + 1, "Próxima página")):
        if 1 <= target <= pages:
            params = urlencode(dict(estado=state, categoria=category, ordem=order, pagina=target))
            links.append(f'<a href="/relatorios?{escape(params)}">{tr(label)}</a>')
    navigation = f'<p>{number} / {pages} · {" · ".join(links)}</p>' if links else ""
    return page(title, f'<p class="muted">{tr("Últimos 30 dias")} · {updated} (Brasília)</p>' + stale + limit + filters + purge_btn +
                table(headers, rows, "Nenhum relatório para os filtros selecionados.") + navigation)


def update_report_triage(form, password):
    group_id = form["id"]
    if not re.fullmatch(r"[a-f0-9]{64}", group_id) or not compare_digest(form["csrf"], report_token(password, group_id)):
        return False
    if (form["action"] not in {"save", "deleted", *REPORT_STATES} or form["category"] not in REPORT_CATEGORIES or
            len(form["title"]) > 100 or len(form["note"]) > 800):
        raise ValueError
    initial_state = "open" if form["action"] == "save" else form["action"]
    with closing(connect(write=True)) as db, db:
        db.execute("""CREATE TABLE IF NOT EXISTS bug_report_triage (
            group_id TEXT PRIMARY KEY, state TEXT NOT NULL, category TEXT NOT NULL, title TEXT NOT NULL, note TEXT NOT NULL
        )""")
        db.execute("""INSERT INTO bug_report_triage VALUES (?, ?, ?, ?, ?)
                      ON CONFLICT(group_id) DO UPDATE SET
                        state=CASE WHEN ?='save' THEN bug_report_triage.state ELSE excluded.state END,
                        category=excluded.category, title=excluded.title, note=excluded.note""",
                   (group_id, initial_state, form["category"], form["title"].strip(), form["note"].strip(), form["action"]))
    return True


def purge_closed_reports(csrf, password):
    if not compare_digest(csrf, report_token(password, "purge-closed")):
        return False
    with closing(connect(write=True)) as db, db:
        if _has_table(db, "bug_report_triage"):
            db.execute("UPDATE bug_report_triage SET state='deleted' WHERE state IN ('resolved', 'archived')")
    return True


FEEDBACK_CATEGORIES = {
    "suggestion": ("Sugestão", "fb-suggestion"),
    "bug": ("Problema / Bug", "fb-bug"),
    "balance": ("Economia / Jogos", "fb-balance"),
    "other": ("Elogio / Outro", "fb-other"),
}
FEEDBACK_STATES = {"open": "Abertos", "archived": "Arquivados", "all": "Todos"}


def feedback_token(password, feedback_id, action):
    return digest(password, f"feedback:{feedback_id}:{action}".encode(), "sha256").hex()


def feedback_category_badge(category):
    label, cls = FEEDBACK_CATEGORIES.get(category, ("Elogio / Outro", "fb-other"))
    return f'<span class="badge {cls}">{escape(tr(label))}</span>'


def feedback_action_form(row, password, return_to):
    fid = int(row["id"])
    is_open = row["status"] == "open"
    target = "archived" if is_open else "open"
    btn_label = tr("Arquivar") if is_open else tr("Reabrir")
    state_html = (
        f'<span class="attention">{escape(tr("Em aberto"))}</span>'
        if is_open else f'<span class="muted">{escape(tr("Arquivado"))}</span>'
    )
    return (
        f'{state_html}<form method="post" action="/feedback" class="inline-form">'
        f'<input type="hidden" name="id" value="{fid}">'
        f'<input type="hidden" name="action" value="{target}">'
        f'<input type="hidden" name="return_to" value="{escape(return_to)}">'
        f'<input type="hidden" name="csrf" value="{feedback_token(password, fid, target)}">'
        f'<button>{escape(btn_label)}</button></form>'
    )


def user_feedback_section(db, xuid, password):
    rows = []
    if _has_table(db, "player_feedback"):
        fetched = db.execute(
            """SELECT id, platform, category, message, release, status, created
               FROM player_feedback WHERE xuid=? ORDER BY created DESC, id DESC LIMIT 100""",
            (xuid,),
        ).fetchall()
        for row in fetched:
            plat = platform_badge(row["platform"])
            if row["release"]:
                plat += f' <small class="muted">{escape(row["release"])}</small>'
            rows.append((
                timestamp(row["created"]),
                plat,
                feedback_category_badge(row["category"]),
                f'<div class="feedback-msg">{escape(row["message"])}</div>',
                feedback_action_form(row, password, f"user:{xuid}"),
            ))
    return (
        f'<section id="feedback"><h2>{tr("Feedbacks enviados")}</h2>'
        + table(("Data (Brasília)", "Plataforma", "Categoria", "Mensagem", "Estado"), rows, "Nenhum feedback enviado.")
        + "</section>"
    )


def feedback_page(db, query, password):
    state = query.get("estado", ["open"])[0]
    category = query.get("categoria", ["all"])[0]
    if state not in FEEDBACK_STATES:
        state = "open"
    if category not in FEEDBACK_CATEGORIES and category != "all":
        category = "all"
    open_count = archived_count = 0
    rows = []
    if _has_table(db, "player_feedback"):
        counts = dict(db.execute("SELECT status, COUNT(*) FROM player_feedback GROUP BY status").fetchall())
        open_count = counts.get("open", 0)
        archived_count = counts.get("archived", 0)
        fetched = db.execute(
            """SELECT f.id, f.xuid, COALESCE(p.gamertag, f.gamertag) AS gamertag,
                      COALESCE(f.platform, p.platform) AS platform,
                      f.category, f.message, f.release, f.status, f.created
               FROM player_feedback f
               LEFT JOIN admin_presence p USING (xuid)
               WHERE (?='all' OR f.status=?)
                 AND (?='all' OR f.category=?)
               ORDER BY f.created DESC, f.id DESC LIMIT 200""",
            (state, state, category, category),
        ).fetchall()
        ret_query = f"list:{state}:{category}"
        for row in fetched:
            xuid = row["xuid"]
            player_html = (
                f'<a href="/usuarios/{xuid}">{escape(row["gamertag"] or xuid)}</a>'
                f'<small class="muted">XUID {escape(xuid)}</small>'
            )
            plat_html = platform_badge(row["platform"])
            if row["release"]:
                plat_html += f'<small class="muted">{escape(row["release"])}</small>'
            rows.append((
                timestamp(row["created"]),
                player_html,
                plat_html,
                feedback_category_badge(row["category"]),
                f'<div class="feedback-msg">{escape(row["message"])}</div>',
                feedback_action_form(row, password, ret_query),
            ))
    total_count = open_count + archived_count
    cat_choices = {"all": "Todas", **{k: v[0] for k, v in FEEDBACK_CATEGORIES.items()}}
    filters = f'''<form class="filters" method="get" action="/feedback">
<label>{tr("Estado")} <select name="estado">{select_options(FEEDBACK_STATES, state)}</select></label>
<label>{tr("Categoria")} <select name="categoria">{select_options(cat_choices, category)}</select></label>
<button>{tr("Aplicar filtros")}</button></form>'''
    metrics = (
        f'<div class="metrics">'
        f'<div><strong class="{"attention" if open_count else ""}">{open_count:,}</strong><span>{tr("Em aberto")}</span></div>'
        f'<div><strong>{archived_count:,}</strong><span>{tr("Arquivados")}</span></div>'
        f'<div><strong>{total_count:,}</strong><span>{tr("Total recebidos")}</span></div>'
        f'</div>'
    )
    return page(
        "Feedbacks dos jogadores",
        metrics
        + f'<section>{filters}'
        + table(
            ("Data (Brasília)", "Conta", "Plataforma", "Categoria", "Mensagem", "Estado"),
            rows,
            "Nenhum feedback para os filtros selecionados.",
        )
        + "</section>",
    )


def update_feedback_status(form, password):
    raw_id = form["id"]
    action = form["action"]
    if not re.fullmatch(r"[1-9][0-9]{0,12}", raw_id) or action not in ("open", "archived"):
        raise ValueError
    fid = int(raw_id)
    if not compare_digest(form["csrf"], feedback_token(password, fid, action)):
        return None
    ret = form["return_to"]
    user_ret = re.fullmatch(r"user:([1-9][0-9]{0,19})", ret)
    list_ret = re.fullmatch(r"list:(open|archived|all):(all|suggestion|bug|balance|other)", ret)
    if not user_ret and not list_ret:
        raise ValueError
    with closing(connect(write=True)) as db, db:
        if not _has_table(db, "player_feedback"):
            raise LookupError
        cur = db.execute("UPDATE player_feedback SET status=? WHERE id=?", (action, fid))
        if cur.rowcount == 0:
            raise LookupError
    if user_ret:
        return f"/usuarios/{user_ret[1]}#feedback"
    return "/feedback?" + urlencode({"estado": list_ret[1], "categoria": list_ret[2]})


def authorized(header, password):
    if not header.startswith("Basic ") or len(header) > 1024:
        return False
    try:
        return compare_digest(base64.b64decode(header[6:], validate=True), b"loft-admin:" + password)
    except (ValueError, binascii.Error):
        return False


def application(env, respond):
    token = language.set(select_language(env.get("HTTP_ACCEPT_LANGUAGE", "")))
    try:
        return handle_request(env, respond)
    finally:
        language.reset(token)


def _etag_matches(header, etag):
    if not header:
        return False
    raw = header.strip()
    if raw == "*":
        return True
    for token in raw.split(","):
        t = token.strip()
        if t.startswith("W/"):
            t = t[2:].strip()
        if t == etag:
            return True
    return False


def _accepts_gzip(header):
    if not header or "gzip" not in header.lower():
        return False
    for part in header.lower().split(","):
        item, _, params = part.strip().partition(";")
        if item.strip() in ("gzip", "x-gzip"):
            for p in params.split(";"):
                k, sep, v = p.strip().partition("=")
                if sep and k.strip() == "q":
                    try:
                        if float(v.strip()) <= 0:
                            return False
                    except ValueError:
                        pass
            return True
    return False


def handle_request(env, respond):
    path, method = env["PATH_INFO"], env["REQUEST_METHOD"]

    def reply(status, body=b"", kind="text/html; charset=utf-8", extra=(), *, cache_control="no-store", etag=None):
        if etag and method in ("GET", "HEAD") and status == "200 OK" and _etag_matches(env.get("HTTP_IF_NONE_MATCH", ""), etag):
            respond("304 Not Modified", [
                ("Cache-Control", cache_control),
                ("ETag", etag),
                ("X-Content-Type-Options", "nosniff"),
                *extra,
            ])
            return [b""]
        raw = body.encode() if isinstance(body, str) else body
        is_text = kind.startswith(("text/", "application/javascript", "application/json"))
        headers = [
            ("Content-Type", kind), ("Cache-Control", cache_control), ("Content-Language", language.get()),
            ("X-Content-Type-Options", "nosniff"), ("Referrer-Policy", "no-referrer"),
            ("Content-Security-Policy", "default-src 'none'; style-src 'self'; script-src 'self'; connect-src 'self'; img-src 'self' data:; form-action 'self'; base-uri 'none'; frame-ancestors 'none'"),
        ]
        if etag:
            headers.append(("ETag", etag))
        if is_text:
            headers.append(("Vary", "Accept-Encoding"))
            if status == "200 OK" and len(raw) >= 512 and _accepts_gzip(env.get("HTTP_ACCEPT_ENCODING", "")):
                raw = zlib.compress(raw, level=3, wbits=31)
                headers.append(("Content-Encoding", "gzip"))
        headers.extend(extra)
        respond(status, headers)
        return [b"" if method == "HEAD" else raw]

    if path == "/healthz" and method in ("GET", "HEAD"):
        respond("200 OK", [("Content-Type", "text/plain; charset=utf-8"), ("Cache-Control", "no-store")])
        return [b"" if method == "HEAD" else b"ok"]
    password = os.environ.get("PSBOX_LOFT_ADMIN_PASSWORD", "").encode()
    if len(password) < 24:
        return reply("503 Service Unavailable", tr("Configure a credencial do painel."))
    if not authorized(env.get("HTTP_AUTHORIZATION", ""), password):
        return reply("401 Unauthorized", tr("Acesso administrativo."),
                     extra=(("WWW-Authenticate", 'Basic realm="PSBox Loft Admin", charset="UTF-8"'),))
    match = re.fullmatch(r"/usuarios/([1-9][0-9]{0,19})(?:/(ajuste|avatar\.png))?", path)
    now = int(time())
    try:
        detail = re.fullmatch(r"/relatorios/grupo/([a-f0-9]{64})", path)
        if method == "GET" and detail:
            return reply("200 OK", report_detail(detail[1], password))
        attached = re.fullmatch(r"/relatorios/log/([a-f0-9]{64})/([a-f0-9]{32})(/baixar)?", path)
        if method == "GET" and attached:
            group_id, occurrence, download = attached.groups()
            attached_path = report_log_directory(group_id) / (occurrence + ".log")
            if not attached_path.is_file():
                raise LookupError
            if download:
                respond("200 OK", [
                    ("Content-Type", "text/plain; charset=utf-8"),
                    ("Content-Disposition", 'attachment; filename="xcloud.log"'),
                    ("Content-Length", str(attached_path.stat().st_size)),
                    ("Cache-Control", "no-store"),
                    ("X-Content-Type-Options", "nosniff"),
                ])
                def chunks():
                    with attached_path.open("rb") as source:
                        yield from iter(lambda: source.read(65536), b"")
                return chunks()
            return reply("200 OK", report_log_page(group_id, occurrence, attached_path,
                                                   parse_qs(env.get("QUERY_STRING", ""), max_num_fields=4)))
        if method == "GET" and path == "/relatorios":
            return reply("200 OK", reports_page(now, parse_qs(env.get("QUERY_STRING", ""), max_num_fields=8), password))
        if method == "POST" and path == "/relatorios":
            size = int(env.get("CONTENT_LENGTH") or 0)
            if not 0 < size <= 8192 or env.get("CONTENT_TYPE", "").partition(";")[0].strip().lower() != "application/x-www-form-urlencoded":
                raise ValueError
            data = parse_qs(env["wsgi.input"].read(size).decode(), keep_blank_values=True, max_num_fields=6)
            if set(data) != {"id", "csrf", "title", "category", "note", "action"} or any(len(v) != 1 for v in data.values()):
                raise ValueError
            if not update_report_triage({key: value[0] for key, value in data.items()}, password):
                return reply("403 Forbidden", tr("Formulário inválido."))
            return reply("303 See Other", extra=(("Location", "/relatorios"),))
        if method == "POST" and path == "/relatorios/limpar":
            size = int(env.get("CONTENT_LENGTH") or 0)
            if not 0 < size <= 1024 or env.get("CONTENT_TYPE", "").partition(";")[0].strip().lower() != "application/x-www-form-urlencoded":
                raise ValueError
            data = parse_qs(env["wsgi.input"].read(size).decode(), keep_blank_values=True, max_num_fields=2)
            if set(data) != {"csrf"} or len(data["csrf"]) != 1:
                raise ValueError
            if not purge_closed_reports(data["csrf"][0], password):
                return reply("403 Forbidden", tr("Formulário inválido."))
            return reply("303 See Other", extra=(("Location", "/relatorios"),))
        if method == "POST" and path == "/feedback":
            size = int(env.get("CONTENT_LENGTH") or 0)
            if not 0 < size <= 2048 or env.get("CONTENT_TYPE", "").partition(";")[0].strip().lower() != "application/x-www-form-urlencoded":
                raise ValueError
            data = parse_qs(env["wsgi.input"].read(size).decode(), keep_blank_values=True, max_num_fields=4)
            if set(data) != {"id", "action", "return_to", "csrf"} or any(len(v) != 1 for v in data.values()):
                raise ValueError
            location = update_feedback_status({k: v[0] for k, v in data.items()}, password)
            if location is None:
                return reply("403 Forbidden", tr("Formulário inválido."))
            return reply("303 See Other", extra=(("Location", location),))
        mini = re.fullmatch(r"/tcg/mini/(cards|fullart)/(s01_[0-9]{3})\.png", path)
        if method in ("GET", "HEAD") and mini:
            raw, etag, _ = static_asset_meta(ROOT / "admin-assets" / "tcg" / mini[1] / (mini[2]+".png"))
            return reply("200 OK", raw, "image/png", cache_control="private, max-age=86400", etag=etag)
        if method in ("GET", "HEAD") and path == "/estilo.css":
            raw, etag, _ = static_asset_meta(ROOT / "admin.css")
            return reply("200 OK", raw, "text/css; charset=utf-8", cache_control="private, max-age=86400", etag=etag)
        if method in ("GET", "HEAD") and path == "/loja.js":
            raw, etag, _ = static_asset_meta(ROOT / "admin_shop.js")
            return reply("200 OK", raw, "text/javascript; charset=utf-8", cache_control="private, max-age=86400", etag=etag)
        if method in ("GET", "HEAD") and path == "/comportamento.js":
            return reply("200 OK", INVESTMENT_JS, "text/javascript; charset=utf-8", cache_control="private, max-age=3600")
        sprite = re.fullmatch(r"/loja/sprite/([a-z0-9_]+)\.png", path)
        if method in ("GET", "HEAD") and sprite and sprite[1] in CATALOG["prices"]:
            thumbnail = ROOT / "admin-assets" / "shop-sprites" / f"{sprite[1]}.png"
            raw, etag, _ = static_asset_meta(thumbnail)
            return reply("200 OK", raw, "image/png", cache_control="private, max-age=86400", etag=etag)
        avatar_route = re.fullmatch(r"/avatar/([a-f0-9]{16,40})\.png", path)
        if method in ("GET", "HEAD") and avatar_route:
            avatar_hash = avatar_route[1]
            etag = f'"{avatar_hash}"'
            cache_ctl = "private, max-age=31536000, immutable"
            if _etag_matches(env.get("HTTP_IF_NONE_MATCH", ""), etag):
                return reply("200 OK", b"", "image/png", cache_control=cache_ctl, etag=etag)
            layers = _resolve_avatar_layers(avatar_hash)
            return reply("200 OK", admin_avatar.render(layers), "image/png", cache_control=cache_ctl, etag=etag)
        if method == "GET":
            query = parse_qs(env.get("QUERY_STRING", ""), max_num_fields=8)
            with closing(connect()) as db:
                # Keep each page internally consistent while the player API writes to WAL.
                db.execute("BEGIN")
                if path == "/comportamento/usuarios":
                    return reply("200 OK", behavior_people(db, query, now))
                if path == "/comportamento":
                    return reply("200 OK", behavior_page(db, query, now))
                if path == "/loja":
                    return reply("200 OK", shop_page(db, query, password))
                if path == "/feedback":
                    return reply("200 OK", feedback_page(db, query, password))
                if path == "/":
                    return reply("200 OK", account_list(db, query, now))
                if match and match[2] is None:
                    return reply("200 OK", account_detail(db, match[1], query, now, password))
                if match and match[2] == "avatar.png":
                    if not db.execute("SELECT 1 FROM accounts WHERE xuid=?", (match[1],)).fetchone():
                        raise LookupError
                    avatar_hash = _avatar_hash_for_xuid(db, match[1])
                    layers = _AVATAR_LAYERS_BY_HASH.get(avatar_hash, STARTER_LAYERS)
                else:
                    raise LookupError
            return reply(
                "200 OK",
                admin_avatar.render(layers),
                "image/png",
                cache_control="private, max-age=60",
                etag=f'"{avatar_hash}"',
            )
        if method == "POST" and path == "/loja/visibilidade":
            size = int(env.get("CONTENT_LENGTH") or 0)
            if not 0 < size <= 1024 or env.get("CONTENT_TYPE", "").partition(";")[0].strip().lower() != "application/x-www-form-urlencoded":
                raise ValueError
            data = parse_qs(env["wsgi.input"].read(size).decode(), max_num_fields=5)
            if set(data) - {"busca", "pagina"} != {"item", "action", "csrf"} or any(len(value) != 1 for value in data.values()):
                raise ValueError
            item, action, csrf = (data[key][0] for key in ("item", "action", "csrf"))
            if item not in CATALOG["prices"] or action not in ("hide", "show"):
                raise ValueError
            if not compare_digest(csrf, visibility_token(password, item, action)):
                return reply("403 Forbidden", tr("Formulário inválido. Abra a loja novamente."))
            with closing(connect(write=True)) as db, db:
                if action == "hide":
                    db.execute("INSERT OR IGNORE INTO shop_hidden_items VALUES(?)", (item,))
                else:
                    db.execute("DELETE FROM shop_hidden_items WHERE item=?", (item,))
            return reply("303 See Other", extra=(("Location", "/loja?" + urlencode({"salvo": action, "pagina": data.get("pagina", ["1"])[0], "busca": data.get("busca", [""])[0][:80]}) + "#item-" + item),))
        if method == "POST" and path == "/loja":
            size = int(env.get("CONTENT_LENGTH") or 0)
            if not 0 < size <= 4096 or env.get("CONTENT_TYPE", "").partition(";")[0].strip().lower() != "application/x-www-form-urlencoded":
                raise ValueError
            data = parse_qs(env["wsgi.input"].read(size).decode(), keep_blank_values=True, max_num_fields=8)
            fields = {"item", "request_id", "version", "csrf", "price", "action"}
            if set(data) - {"busca", "pagina"} != fields or any(len(value) != 1 for value in data.values()):
                raise ValueError
            form = {key: value[0] for key, value in data.items()}
            item, request_id = form["item"], form["request_id"]
            version = int(form["version"])
            if not re.fullmatch(r"[a-f0-9]{32}", request_id) or not compare_digest(
                    form["csrf"], shop_token(password, request_id, version)):
                return reply("403 Forbidden", tr("Formulário inválido. Abra a loja novamente."))
            price = None if form["action"] == "reset" else int(form["price"])
            if (item not in CATALOG["prices"] or
                    form["action"] not in ("save", "reset") or (price is not None and not 1 <= price <= MAX_SHOP_PRICE)):
                raise ValueError
            with closing(connect(write=True)) as db:
                if not change_shop_price(db, item, request_id, version, price, now):
                    return reply("409 Conflict", page("Preço alterado", f'<p>{tr("O preço mudou desde que você abriu esta página.")} <a href="/loja">{tr("Reabra a loja")}</a>.</p>'))
            return reply("303 See Other", extra=(("Location", "/loja?" + urlencode({"salvo": 1, "pagina": form.get("pagina", "1"), "busca": form.get("busca", "")[:80]}) + "#item-" + item),))
        if method != "POST" or not match or match[2] != "ajuste":
            raise LookupError
        size = int(env.get("CONTENT_LENGTH") or 0)
        if not 0 < size <= 4096 or env.get("CONTENT_TYPE", "").partition(";")[0].strip().lower() != "application/x-www-form-urlencoded":
            raise ValueError
        data = parse_qs(env["wsgi.input"].read(size).decode(), keep_blank_values=True, max_num_fields=5)
        if set(data) != {"csrf", "request_id", "card", "amount", "reason"} or any(len(value) != 1 for value in data.values()):
            raise ValueError
        xuid = match[1]
        request_id = data["request_id"][0]
        csrf = data["csrf"][0]
        if (not re.fullmatch(r"[a-f0-9]{32}", request_id) or not re.fullmatch(r"[a-f0-9]{64}", csrf)
                or not compare_digest(csrf, grant_token(password, xuid, request_id))):
            return reply("403 Forbidden", tr("Formulário inválido. Abra a conta novamente."))
        amount, reason, card = int(data["amount"][0]), data["reason"][0].strip(), data["card"][0] or None
        if not 3 <= len(reason) <= 240 or not 1 <= amount <= (1000 if card else 1000000) or (card and card not in CARDS):
            raise ValueError
        with closing(connect(write=True)) as db:
            grant(db, xuid, request_id, card, amount, reason, now)
        return reply("303 See Other", extra=(("Location", f"/usuarios/{xuid}?ajuste=ok#ajustes"),))
    except LookupError:
        return reply("404 Not Found", tr("Página ou conta não encontrada."))
    except (ValueError, OverflowError):
        if path == "/relatorios":
            return reply("400 Bad Request", tr("Dados inválidos para a triagem."))
        if path == "/feedback":
            return reply("400 Bad Request", tr("Formulário inválido."))
        return reply("400 Bad Request", tr("Dados inválidos. Confira o preço.") if path.startswith("/loja")
                     else tr("Dados inválidos. Confira a quantidade, a carta e o motivo."))
    except sqlite3.OperationalError as error:
        if error.sqlite_errorcode & 0xFF in (sqlite3.SQLITE_BUSY, sqlite3.SQLITE_LOCKED):
            return reply("503 Service Unavailable", tr("Banco ocupado. Aguarde um instante e reenvie o mesmo formulário."),
                         extra=(("Retry-After", "1"),))
        raise
