"""PSBox Loft account economy. Serve application behind HTTPS with a WSGI server."""
from collections import Counter
from contextlib import closing
from dataclasses import dataclass
from datetime import datetime, timezone
import hashlib
from hmac import compare_digest, digest as hmac_digest
import http.client
import json
import os
from pathlib import Path
import random
import re
import secrets
import shutil
import sqlite3
import struct
import subprocess
import sys
import tempfile
import threading
from time import time
from urllib.parse import parse_qs, urlencode, urlsplit

CATALOG = json.loads(Path(__file__).with_name("catalog.json").read_text())
XBOX_SEMAPHORE = threading.BoundedSemaphore(3)
REPLAY_SEMAPHORE = threading.BoundedSemaphore(2)
MINIGAME_MIN_SECONDS = {"uno": 8, "poker": 8, "tcg": 10, "kart": 25}
MINIGAME_MAX_DURATION_SECONDS = 1800
MINIGAME_HOURLY_CAP = 60
MINIGAME_DAILY_CAP = 120
PASSIVE_SECONDS_PER_GOLD = 300
PASSIVE_DAILY_GOLD_CAP = 100
UNO_WIN_GOLD = 2
POKER_WIN_GOLD = 3
KART_REWARDS_BY_DIFFICULTY = ((0, 1, 2), (0, 2, 3, 4), (0, 5, 7, 9))
TCG_REWARDS_BY_TIER = (1, 3, 5, 8)
TCG_OPPONENTS_PER_TIER = 3
TCG_OPPONENT_COUNT = len(TCG_REWARDS_BY_TIER) * TCG_OPPONENTS_PER_TIER
TCG_ONLINE_CASUAL_WIN_GOLD = 20
TCG_ONLINE_CASUAL_LOSS_GOLD = 5
TCG_ONLINE_QUEUE_WINDOW_SEC = 45
TCG_ONLINE_TURN_BASE_SEC = 45
TCG_ONLINE_OPENING_IDLE_SEC = 30
TCG_ONLINE_ROPE_ESCALATED_SEC = 15
TCG_ONLINE_ACTION_BONUS_SEC = 5
TCG_ONLINE_MATCH_BANK_SEC = 150
TCG_ONLINE_TRAP_WINDOW_SEC = 15
TCG_ONLINE_READY_CHECK_SEC = 10
TCG_ONLINE_RECONNECT_WARN_SEC = 6
TCG_ONLINE_DISCONNECT_TIMEOUT_SEC = 20
TCG_ONLINE_REMATCH_WINDOW_SEC = 30
TCG_ONLINE_INVITE_TTL_SEC = 45
TCG_ONLINE_TURN_TIMEOUT_SEC = TCG_ONLINE_TURN_BASE_SEC
TCG_ONLINE_PAIR_HOURLY_WIN_CAP = 2
TCG_ONLINE_ROOM_ALPHABET = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789"
_PVP_REPLAY_LOCK = threading.Lock()
_CACHED_PVP_REPLAY_BIN = None
TCG_ONLINE_ACTION_KINDS = frozenset({
    "energy_free", "energy_attach", "summon", "equip", "field",
    "trap_set", "spell", "ability", "attack", "advance_stage",
    "end_turn", "trap_resp", "concede",
})
TCG_CARD_META = {c[0]: (bool(c[2]), bool(c[3])) for c in CATALOG["booster"]["cards"]}
_INITIALIZED_DBS = set()
_INIT_LOCK = threading.Lock()
_GC_LAST_RUN = {}
_GC_LOCK = threading.Lock()
GC_INTERVAL_SECONDS = 300
SESSION_REFRESH_SECONDS = 60


def _reset_locks_after_fork():
    global XBOX_SEMAPHORE, REPLAY_SEMAPHORE, _INIT_LOCK, _GC_LOCK, _PVP_REPLAY_LOCK
    XBOX_SEMAPHORE = threading.BoundedSemaphore(3)
    REPLAY_SEMAPHORE = threading.BoundedSemaphore(2)
    _INIT_LOCK = threading.Lock()
    _GC_LOCK = threading.Lock()
    _PVP_REPLAY_LOCK = threading.Lock()


if hasattr(os, "register_at_fork"):
    os.register_at_fork(after_in_child=_reset_locks_after_fork)
STARTER_GOLD = 200
# IDs are stable so the playmat can refer to the table it sits on.
STARTER_LAYOUT = (
    ("sofa", 10, 7, None),
    ("tv_wall", 10, 1, None),
    ("tv_rack", 10, 2, None),
    ("window_city", 18, 1, None),
    ("table_wood", 19, 6, None),
    ("chair_cafe", 18, 7, None),
    ("game_tcg", 19, 6, "table_wood"),
)
STARTER_FURNITURE = {
    "sofa": 1,
    "tv_wall": 1,
    "tv_rack": 1,
    "window_city": 1,
    "table_wood": 1,
    "chair_cafe": 1,
    "game_tcg": 1,
}
STARTER_STYLE = dict(floorPattern="planks", floorColor=0xFF30476B, wallPattern="solid",
                     wallColor=0xFF463228, windowDecor="none", curtainColor=0xFFF6823B,
                     roomLightOn=False)
STARTER_AVATAR = dict(
    bodyType="male",
    skinColor=0xFFA0BFF0,
    hairStyle="short",
    hairColor=0xFF223352,
    eyeStyle="classic",
    eyeColor=0xFFA8643A,
    mouthStyle="calm",
    outfitStyle="hoodie",
    outfitColor=0xFF463228,
    pantsStyle="jeans",
    pantsColor=0xFF684B3A,
    shoeStyle="none",
    shoeColor=0xFFF0E8E2,
    accessoryStyle="none",
    accessoryColor=0xFF3B2B24,
)
SURFACE_DEFAULT_COLORS = {
    "floor": "#6B4730",
    "wall": "#283246",
    "winDecor": "#3B82F6",
}
HAIR_FREE_COLORS = ("#523322", "#241914")
PIECE_BASE_COLORS = {
    "outfit": ("#283246",),
    "pants": ("#3A4B68", "#283246"),
    "shoe": ("#E2E8F0",),
    "accessory": ("#242B3B", "#1E293B"),
}
COLOR_OPTION_PRICE = 100
ALL_COLORS_BUNDLE_PRICE = 1000
MAX_SHOP_PRICE = 100_000
FEEDBACK_CATEGORIES = ("suggestion", "bug", "balance", "other")
FEEDBACK_MIN_LENGTH = 5
FEEDBACK_MAX_LENGTH = 500
FEEDBACK_HOURLY_LIMIT = 3
FEEDBACK_DAILY_LIMIT = 10
DAILY_SPIN_SLICES = (
    (0, "gold", 25, 340),
    (1, "item", 1, 35),
    (2, "gold", 50, 220),
    (3, "item", 1, 35),
    (4, "booster", 1, 200),
    (5, "item", 1, 20),
    (6, "gold", 75, 140),
    (7, "card", 1, 10),
)
DAILY_SPIN_SLICE_ITEMS = {
    1: "game_uno",
    3: "game_poker",
    5: "table_tcg",
}
DAILY_SPIN_RARE_CARD = "s01_080@fullart"


class RateLimited(Exception):
    pass


SCHEMA = """
CREATE TABLE IF NOT EXISTS accounts (
    xuid TEXT PRIMARY KEY, last_seen INTEGER NOT NULL, remainder INTEGER NOT NULL DEFAULT 0,
    passive_day INTEGER NOT NULL DEFAULT 0, passive_today INTEGER NOT NULL DEFAULT 0
);
CREATE TABLE IF NOT EXISTS admin_presence (
    xuid TEXT PRIMARY KEY REFERENCES accounts, gamertag TEXT,
    last_seen INTEGER NOT NULL DEFAULT 0, seconds INTEGER NOT NULL DEFAULT 0,
    activity TEXT, activity_since INTEGER, match_id TEXT,
    chilling_seconds INTEGER NOT NULL DEFAULT 0,
    uno_seconds INTEGER NOT NULL DEFAULT 0, poker_seconds INTEGER NOT NULL DEFAULT 0,
    kart_seconds INTEGER NOT NULL DEFAULT 0, tcg_seconds INTEGER NOT NULL DEFAULT 0,
    platform TEXT, subscription TEXT, stream_game TEXT,
    streaming_seconds INTEGER NOT NULL DEFAULT 0
);
-- Every platform an account has used, with the last app version seen there.
-- admin_presence.platform stays the current/last-seen one (one count per user).
CREATE TABLE IF NOT EXISTS admin_user_platforms (
    xuid TEXT NOT NULL REFERENCES accounts, platform TEXT NOT NULL, app_version TEXT,
    first_seen INTEGER NOT NULL, last_seen INTEGER NOT NULL,
    PRIMARY KEY(xuid, platform)
) WITHOUT ROWID;
CREATE INDEX IF NOT EXISTS idx_admin_user_platforms_platform ON admin_user_platforms(platform, xuid);
CREATE TABLE IF NOT EXISTS admin_activity (
    xuid TEXT NOT NULL REFERENCES accounts, game TEXT NOT NULL, starts INTEGER NOT NULL,
    finishes INTEGER NOT NULL DEFAULT 0, wins INTEGER NOT NULL DEFAULT 0,
    duration_seconds INTEGER NOT NULL DEFAULT 0,
    min_duration_seconds INTEGER, max_duration_seconds INTEGER,
    reward_gold INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY(xuid,game)
);
CREATE TABLE IF NOT EXISTS admin_grants (
    request_id TEXT PRIMARY KEY, xuid TEXT NOT NULL REFERENCES accounts,
    kind TEXT NOT NULL, card TEXT, amount INTEGER NOT NULL, reason TEXT NOT NULL, created INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_admin_grants_account ON admin_grants(xuid, created);
CREATE TABLE IF NOT EXISTS shop_hidden_items (
    item TEXT PRIMARY KEY
);
CREATE TABLE IF NOT EXISTS shop_price_changes (
    id INTEGER PRIMARY KEY, request_id TEXT NOT NULL UNIQUE,
    item TEXT NOT NULL, previous_price INTEGER NOT NULL,
    price INTEGER CHECK(price BETWEEN 1 AND 100000),
    reason TEXT NOT NULL, created INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_shop_prices_item ON shop_price_changes(item, id DESC);
CREATE TABLE IF NOT EXISTS tcg_matches (
    xuid TEXT NOT NULL REFERENCES accounts, id TEXT NOT NULL, seed INTEGER NOT NULL,
    tier INTEGER NOT NULL, deck TEXT NOT NULL, expires INTEGER NOT NULL, finished INTEGER NOT NULL,
    started INTEGER NOT NULL DEFAULT 0, opponent INTEGER NOT NULL DEFAULT -1,
    PRIMARY KEY(xuid,id)
);
CREATE TABLE IF NOT EXISTS kart_matches (
    xuid TEXT NOT NULL REFERENCES accounts, id TEXT NOT NULL, seed INTEGER NOT NULL,
    difficulty INTEGER NOT NULL, expires INTEGER NOT NULL, finished INTEGER NOT NULL,
    started INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY(xuid,id)
);
CREATE TABLE IF NOT EXISTS poker_matches (
    xuid TEXT NOT NULL REFERENCES accounts, id TEXT NOT NULL, seed INTEGER NOT NULL,
    expires INTEGER NOT NULL, finished INTEGER NOT NULL,
    started INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY(xuid,id)
);
CREATE TABLE IF NOT EXISTS uno_matches (
    xuid TEXT NOT NULL REFERENCES accounts, id TEXT NOT NULL, seed INTEGER NOT NULL,
    expires INTEGER NOT NULL, finished INTEGER NOT NULL,
    started INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY(xuid,id)
);
CREATE TABLE IF NOT EXISTS ledger (
    xuid TEXT NOT NULL REFERENCES accounts, ref TEXT NOT NULL, delta INTEGER NOT NULL,
    created INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY(xuid, ref)
);
CREATE TABLE IF NOT EXISTS inventory (
    xuid TEXT NOT NULL REFERENCES accounts, item TEXT NOT NULL, quantity INTEGER NOT NULL,
    PRIMARY KEY(xuid,item)
);
CREATE TABLE IF NOT EXISTS placements (
    xuid TEXT NOT NULL REFERENCES accounts, instance TEXT NOT NULL, item TEXT NOT NULL,
    x INTEGER NOT NULL, y INTEGER NOT NULL, surface TEXT, PRIMARY KEY(xuid,instance),
    FOREIGN KEY(xuid,surface) REFERENCES placements(xuid,instance)
);
CREATE TABLE IF NOT EXISTS collection (
    xuid TEXT NOT NULL REFERENCES accounts, card TEXT NOT NULL, quantity INTEGER NOT NULL,
    PRIMARY KEY(xuid,card)
);
CREATE TABLE IF NOT EXISTS decks (
    xuid TEXT NOT NULL REFERENCES accounts, slot INTEGER NOT NULL, name TEXT NOT NULL, cards TEXT NOT NULL,
    PRIMARY KEY(xuid,slot)
);
CREATE TABLE IF NOT EXISTS room_edits (
    xuid TEXT PRIMARY KEY REFERENCES accounts, revision INTEGER NOT NULL, state TEXT NOT NULL
);
CREATE TABLE IF NOT EXISTS edit_receipts (
    xuid TEXT NOT NULL REFERENCES accounts, request_id TEXT NOT NULL, digest TEXT NOT NULL,
    created INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY(xuid,request_id)
);
CREATE TABLE IF NOT EXISTS legacy_loft_imports (
    xuid TEXT PRIMARY KEY REFERENCES accounts, source_digest TEXT NOT NULL, previous_state TEXT NOT NULL
);
CREATE TABLE IF NOT EXISTS stripe_test_refunds (
    payment_intent TEXT PRIMARY KEY, refunded_minor INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS stripe_test_payments (
    payment_intent TEXT PRIMARY KEY, reference TEXT UNIQUE NOT NULL REFERENCES stripe_test_orders,
    reversed_minor INTEGER NOT NULL DEFAULT 0
);
CREATE TABLE IF NOT EXISTS stripe_test_orders (
    reference TEXT PRIMARY KEY, xuid TEXT NOT NULL REFERENCES accounts,
    amount_minor INTEGER NOT NULL, credited_session TEXT UNIQUE
);
CREATE TABLE IF NOT EXISTS stripe_live_refunds (
    payment_intent TEXT PRIMARY KEY, refunded_minor INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS stripe_live_payments (
    payment_intent TEXT PRIMARY KEY, reference TEXT UNIQUE NOT NULL REFERENCES stripe_live_orders,
    reversed_minor INTEGER NOT NULL DEFAULT 0
);
CREATE TABLE IF NOT EXISTS stripe_live_orders (
    reference TEXT PRIMARY KEY, xuid TEXT NOT NULL REFERENCES accounts,
    amount_minor INTEGER NOT NULL, credited_session TEXT UNIQUE
);
CREATE TABLE IF NOT EXISTS kofi_links (
    xuid TEXT PRIMARY KEY REFERENCES accounts, code TEXT UNIQUE NOT NULL
);
CREATE TABLE IF NOT EXISTS kofi_payments (
    transaction_id TEXT PRIMARY KEY, xuid TEXT NOT NULL REFERENCES accounts,
    currency TEXT NOT NULL, amount_minor INTEGER NOT NULL, gold INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS kofi_test_links (
    digest TEXT PRIMARY KEY, xuid TEXT NOT NULL REFERENCES accounts,
    expires INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS kofi_test_events (
    event_id TEXT PRIMARY KEY, link_digest TEXT NOT NULL,
    xuid TEXT NOT NULL REFERENCES accounts
);
CREATE TABLE IF NOT EXISTS sessions (
    digest TEXT PRIMARY KEY, xuid TEXT NOT NULL REFERENCES accounts, expires INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS booster_receipts (
    xuid TEXT NOT NULL, request_id TEXT NOT NULL, pulls TEXT NOT NULL,
    PRIMARY KEY(xuid,request_id),
    FOREIGN KEY(xuid,request_id) REFERENCES edit_receipts(xuid,request_id)
);
CREATE TABLE IF NOT EXISTS tcg_weekly_purchases (
    xuid TEXT NOT NULL REFERENCES accounts,
    week_key TEXT NOT NULL,
    slot INTEGER NOT NULL CHECK(slot BETWEEN 0 AND 2),
    card TEXT NOT NULL,
    price INTEGER NOT NULL,
    request_id TEXT NOT NULL,
    created INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY(xuid, week_key, slot),
    UNIQUE(xuid, request_id)
);
CREATE TABLE IF NOT EXISTS session_presence (
    digest TEXT PRIMARY KEY REFERENCES sessions(digest) ON DELETE CASCADE,
    last_seen INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS cart_spending (
    category TEXT PRIMARY KEY, gold INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS gold_spending_daily (
    day INTEGER NOT NULL, category TEXT NOT NULL, gold INTEGER NOT NULL,
    PRIMARY KEY(day, category)
) WITHOUT ROWID;
CREATE TABLE IF NOT EXISTS loft_events (
    id INTEGER PRIMARY KEY, xuid TEXT NOT NULL REFERENCES accounts, kind TEXT NOT NULL,
    detail TEXT NOT NULL, created INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_loft_event_profile ON loft_events(xuid,id DESC);
CREATE INDEX IF NOT EXISTS idx_loft_visit_user ON loft_events(xuid,created) WHERE kind='visit';
CREATE INDEX IF NOT EXISTS idx_loft_event_date ON loft_events(kind,created,xuid);
CREATE TABLE IF NOT EXISTS loft_signals (
    xuid TEXT NOT NULL, session TEXT NOT NULL, seen INTEGER NOT NULL, PRIMARY KEY(xuid,session)
);
CREATE TABLE IF NOT EXISTS cart_sales (
    xuid TEXT NOT NULL REFERENCES accounts, category TEXT NOT NULL, item TEXT NOT NULL,
    quantity INTEGER NOT NULL, PRIMARY KEY(xuid,category,item)
);
CREATE TABLE IF NOT EXISTS purchases (
    xuid TEXT NOT NULL REFERENCES accounts, request_id TEXT NOT NULL, item TEXT NOT NULL,
    PRIMARY KEY(xuid, request_id)
);
CREATE TABLE IF NOT EXISTS player_feedback (
    id INTEGER PRIMARY KEY,
    request_id TEXT NOT NULL UNIQUE,
    xuid TEXT NOT NULL REFERENCES accounts,
    gamertag TEXT,
    platform TEXT,
    category TEXT NOT NULL,
    message TEXT NOT NULL,
    release TEXT,
    status TEXT NOT NULL DEFAULT 'open',
    created INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_player_feedback_status_created ON player_feedback(status, created DESC);
CREATE INDEX IF NOT EXISTS idx_player_feedback_xuid_created ON player_feedback(xuid, created DESC);
CREATE TABLE IF NOT EXISTS daily_spins (
    xuid TEXT NOT NULL REFERENCES accounts,
    spin_day TEXT NOT NULL,
    streak INTEGER NOT NULL,
    slice_index INTEGER NOT NULL,
    reward_kind TEXT NOT NULL,
    reward_id TEXT NOT NULL,
    reward_amount INTEGER NOT NULL,
    reward_json TEXT NOT NULL,
    request_id TEXT NOT NULL DEFAULT '',
    created_at INTEGER NOT NULL,
    PRIMARY KEY(xuid, spin_day)
);
CREATE INDEX IF NOT EXISTS idx_daily_spins_xuid_request ON daily_spins(xuid, request_id) WHERE request_id != '';
CREATE INDEX IF NOT EXISTS idx_sessions_expires ON sessions(expires);
CREATE INDEX IF NOT EXISTS idx_uno_matches_expires ON uno_matches(expires);
CREATE INDEX IF NOT EXISTS idx_poker_matches_expires ON poker_matches(expires);
CREATE INDEX IF NOT EXISTS idx_kart_matches_expires ON kart_matches(expires);
CREATE INDEX IF NOT EXISTS idx_tcg_matches_expires ON tcg_matches(expires);
CREATE TABLE IF NOT EXISTS tcg_online_queue (
    xuid TEXT PRIMARY KEY REFERENCES accounts,
    gamertag TEXT NOT NULL,
    mode TEXT NOT NULL,
    deck TEXT NOT NULL,
    created_at INTEGER NOT NULL,
    updated_at INTEGER NOT NULL,
    matched_id TEXT,
    loft_room TEXT,
    want_ready_check INTEGER NOT NULL DEFAULT 0
);
CREATE TABLE IF NOT EXISTS tcg_online_matches (
    id TEXT PRIMARY KEY,
    mode TEXT NOT NULL,
    room_code TEXT,
    seed INTEGER NOT NULL,
    p0_xuid TEXT NOT NULL REFERENCES accounts,
    p0_gamertag TEXT NOT NULL,
    p0_deck TEXT NOT NULL,
    p1_xuid TEXT REFERENCES accounts,
    p1_gamertag TEXT,
    p1_deck TEXT,
    status TEXT NOT NULL,
    actions TEXT NOT NULL DEFAULT '[]',
    expected_actor INTEGER NOT NULL DEFAULT 0,
    turns_played INTEGER NOT NULL DEFAULT 1,
    winner_seat INTEGER NOT NULL DEFAULT -1,
    finish_reason TEXT,
    p0_settled INTEGER NOT NULL DEFAULT 0,
    p1_settled INTEGER NOT NULL DEFAULT 0,
    p0_reward INTEGER NOT NULL DEFAULT 0,
    p1_reward INTEGER NOT NULL DEFAULT 0,
    created_at INTEGER NOT NULL,
    started_at INTEGER NOT NULL DEFAULT 0,
    last_action_at INTEGER NOT NULL,
    finished_at INTEGER NOT NULL DEFAULT 0,
    in_trap_prompt INTEGER NOT NULL DEFAULT 0,
    turn_stage INTEGER NOT NULL DEFAULT 0,
    turn_budget_sec INTEGER NOT NULL DEFAULT 45,
    turn_actions_taken INTEGER NOT NULL DEFAULT 0,
    p0_bank_sec INTEGER NOT NULL DEFAULT 150,
    p1_bank_sec INTEGER NOT NULL DEFAULT 150,
    p0_timeouts INTEGER NOT NULL DEFAULT 0,
    p1_timeouts INTEGER NOT NULL DEFAULT 0,
    p0_mute_traps INTEGER NOT NULL DEFAULT 0,
    p1_mute_traps INTEGER NOT NULL DEFAULT 0,
    p0_last_poll_at INTEGER NOT NULL DEFAULT 0,
    p1_last_poll_at INTEGER NOT NULL DEFAULT 0,
    p0_ready INTEGER NOT NULL DEFAULT 0,
    p1_ready INTEGER NOT NULL DEFAULT 0,
    ready_deadline INTEGER NOT NULL DEFAULT 0,
    p0_init_hand TEXT NOT NULL DEFAULT '[]',
    p1_init_hand TEXT NOT NULL DEFAULT '[]',
    p0_rematch INTEGER NOT NULL DEFAULT 0,
    p1_rematch INTEGER NOT NULL DEFAULT 0,
    rematch_match_id TEXT
);
CREATE INDEX IF NOT EXISTS idx_tcg_online_room ON tcg_online_matches(room_code, status);
CREATE INDEX IF NOT EXISTS idx_tcg_online_p0 ON tcg_online_matches(p0_xuid, created_at DESC);
CREATE INDEX IF NOT EXISTS idx_tcg_online_p1 ON tcg_online_matches(p1_xuid, created_at DESC);
CREATE TABLE IF NOT EXISTS tcg_online_invites (
    id TEXT PRIMARY KEY,
    from_xuid TEXT NOT NULL REFERENCES accounts,
    from_gamertag TEXT NOT NULL,
    to_xuid TEXT NOT NULL REFERENCES accounts,
    match_id TEXT NOT NULL,
    room_code TEXT NOT NULL,
    loft_room TEXT,
    created_at INTEGER NOT NULL,
    expires_at INTEGER NOT NULL,
    status TEXT NOT NULL DEFAULT 'pending'
);
CREATE INDEX IF NOT EXISTS idx_tcg_invites_to ON tcg_online_invites(to_xuid, status, expires_at DESC);
"""


def init_db(db):
    db.execute("PRAGMA journal_mode=WAL")
    db.execute("PRAGMA synchronous=NORMAL")
    db.execute("PRAGMA wal_autocheckpoint=1000")
    db.executescript(SCHEMA)
    migrations = (
        ("accounts", "passive_day", "INTEGER NOT NULL DEFAULT 0"),
        ("accounts", "passive_today", "INTEGER NOT NULL DEFAULT 0"),
        ("ledger", "created", "INTEGER NOT NULL DEFAULT 0"),
        ("edit_receipts", "created", "INTEGER NOT NULL DEFAULT 0"),
        ("uno_matches", "started", "INTEGER NOT NULL DEFAULT 0"),
        ("poker_matches", "started", "INTEGER NOT NULL DEFAULT 0"),
        ("kart_matches", "started", "INTEGER NOT NULL DEFAULT 0"),
        ("tcg_matches", "started", "INTEGER NOT NULL DEFAULT 0"),
        ("tcg_matches", "opponent", "INTEGER NOT NULL DEFAULT -1"),
        ("admin_presence", "screen", "TEXT"),
        ("admin_presence", "app_version", "TEXT"),
        ("admin_presence", "platform", "TEXT"),
        ("admin_presence", "subscription", "TEXT"),
        ("admin_presence", "stream_game", "TEXT"),
        ("admin_presence", "streaming_seconds", "INTEGER NOT NULL DEFAULT 0"),
        ("admin_activity", "finishes", "INTEGER NOT NULL DEFAULT 0"),
        ("admin_activity", "wins", "INTEGER NOT NULL DEFAULT 0"),
        ("admin_activity", "duration_seconds", "INTEGER NOT NULL DEFAULT 0"),
        ("admin_activity", "min_duration_seconds", "INTEGER"),
        ("admin_activity", "max_duration_seconds", "INTEGER"),
        ("admin_activity", "reward_gold", "INTEGER NOT NULL DEFAULT 0"),
        ("daily_spins", "request_id", "TEXT NOT NULL DEFAULT ''"),
        ("tcg_online_queue", "loft_room", "TEXT"),
        ("tcg_online_queue", "want_ready_check", "INTEGER NOT NULL DEFAULT 0"),
        ("tcg_online_matches", "in_trap_prompt", "INTEGER NOT NULL DEFAULT 0"),
        ("tcg_online_matches", "turn_stage", "INTEGER NOT NULL DEFAULT 0"),
        ("tcg_online_matches", "turn_budget_sec", "INTEGER NOT NULL DEFAULT 45"),
        ("tcg_online_matches", "turn_actions_taken", "INTEGER NOT NULL DEFAULT 0"),
        ("tcg_online_matches", "p0_bank_sec", "INTEGER NOT NULL DEFAULT 150"),
        ("tcg_online_matches", "p1_bank_sec", "INTEGER NOT NULL DEFAULT 150"),
        ("tcg_online_matches", "p0_timeouts", "INTEGER NOT NULL DEFAULT 0"),
        ("tcg_online_matches", "p1_timeouts", "INTEGER NOT NULL DEFAULT 0"),
        ("tcg_online_matches", "p0_mute_traps", "INTEGER NOT NULL DEFAULT 0"),
        ("tcg_online_matches", "p1_mute_traps", "INTEGER NOT NULL DEFAULT 0"),
        ("tcg_online_matches", "p0_last_poll_at", "INTEGER NOT NULL DEFAULT 0"),
        ("tcg_online_matches", "p1_last_poll_at", "INTEGER NOT NULL DEFAULT 0"),
        ("tcg_online_matches", "p0_ready", "INTEGER NOT NULL DEFAULT 0"),
        ("tcg_online_matches", "p1_ready", "INTEGER NOT NULL DEFAULT 0"),
        ("tcg_online_matches", "ready_deadline", "INTEGER NOT NULL DEFAULT 0"),
        ("tcg_online_matches", "p0_init_hand", "TEXT NOT NULL DEFAULT '[]'"),
        ("tcg_online_matches", "p1_init_hand", "TEXT NOT NULL DEFAULT '[]'"),
        ("tcg_online_matches", "p0_rematch", "INTEGER NOT NULL DEFAULT 0"),
        ("tcg_online_matches", "p1_rematch", "INTEGER NOT NULL DEFAULT 0"),
        ("tcg_online_matches", "rematch_match_id", "TEXT"),
    )
    with db:
        db.execute("BEGIN IMMEDIATE")
        if any(col[1] == "is_first" for col in db.execute("PRAGMA table_info(loft_events)")):
            db.execute("DROP INDEX IF EXISTS idx_loft_first_action")
            db.execute("ALTER TABLE loft_events DROP COLUMN is_first")
        if not db.execute("SELECT 1 FROM sqlite_master WHERE name='pack_card_counts'").fetchone():
            db.execute("CREATE TABLE pack_card_counts(card TEXT PRIMARY KEY, quantity INTEGER NOT NULL)")
            db.execute("""INSERT INTO pack_card_counts
                          SELECT json_extract(j.value,'$.card'), COUNT(*) FROM booster_receipts b,
                          json_each(b.pulls) j GROUP BY 1""")
        if not db.execute("SELECT 1 FROM sqlite_master WHERE name='booster_sales'").fetchone():
            # S01 was the only booster sold before collection tracking.
            db.execute("""CREATE TABLE booster_sales(xuid TEXT NOT NULL, set_code TEXT NOT NULL,
                       quantity INTEGER NOT NULL, PRIMARY KEY(xuid,set_code))""")
            db.execute("""INSERT INTO booster_sales SELECT xuid,'S01',COUNT(*) FROM ledger
                          WHERE ref GLOB 'booster:*' GROUP BY xuid""")
            db.execute("ALTER TABLE pack_card_counts RENAME TO old_pack_card_counts")
            db.execute("""CREATE TABLE pack_card_counts(set_code TEXT NOT NULL, card TEXT NOT NULL,
                       quantity INTEGER NOT NULL, PRIMARY KEY(set_code,card))""")
            db.execute("INSERT INTO pack_card_counts SELECT 'S01',card,quantity FROM old_pack_card_counts")
            db.execute("DROP TABLE old_pack_card_counts")
            db.execute("CREATE TABLE booster_sets(code TEXT PRIMARY KEY, name TEXT NOT NULL)")
            db.execute("INSERT INTO booster_sets VALUES('S01','Crônicas do Reino')")
        db.execute("INSERT INTO booster_sets VALUES(?,?) ON CONFLICT(code) DO UPDATE SET name=excluded.name",
                   (CATALOG["booster"]["setCode"], CATALOG["booster"]["setName"]))
        for table, column, spec in migrations:
            columns = {row[1] for row in db.execute(f"PRAGMA table_info({table})")}
            if column not in columns:
                db.execute(f"ALTER TABLE {table} ADD COLUMN {column} {spec}")
        if not db.execute("SELECT 1 FROM sqlite_master WHERE name='gold_daily'").fetchone():
            db.execute("""CREATE TABLE gold_daily(day INTEGER NOT NULL,source TEXT NOT NULL,
                       incoming INTEGER NOT NULL,outgoing INTEGER NOT NULL,PRIMARY KEY(day,source))""")
            # Recover dated rows before the old presence records are compacted.
            category = "CASE WHEN instr(ref,':')>0 THEN substr(ref,1,instr(ref,':')-1) ELSE ref END"
            db.execute(f"""INSERT INTO gold_daily SELECT created/86400*86400,{category},
                        SUM(MAX(delta,0)),SUM(MAX(-delta,0)) FROM ledger
                        WHERE created>0 AND delta!=0 AND ref NOT GLOB 'presence:*:*' GROUP BY 1,2""")
            db.execute("""INSERT INTO gold_daily SELECT passive_day,'presence',SUM(passive_today),0
                       FROM accounts a WHERE passive_today>0 AND EXISTS(SELECT 1 FROM ledger l
                       WHERE l.xuid=a.xuid AND l.ref GLOB 'presence:*:*') GROUP BY passive_day
                       ON CONFLICT(day,source) DO UPDATE SET incoming=incoming+excluded.incoming""")
            db.execute("""CREATE TRIGGER gold_daily_insert AFTER INSERT ON ledger
                       WHEN NEW.created>0 AND NEW.delta!=0 AND NEW.ref!='presence' AND NEW.ref NOT LIKE 'presence:%'
                       BEGIN INSERT INTO gold_daily VALUES(NEW.created/86400*86400,
                         CASE WHEN instr(NEW.ref,':')>0 THEN substr(NEW.ref,1,instr(NEW.ref,':')-1) ELSE NEW.ref END,
                         MAX(NEW.delta,0),MAX(-NEW.delta,0)) ON CONFLICT(day,source) DO UPDATE SET
                         incoming=incoming+excluded.incoming,outgoing=outgoing+excluded.outgoing; END""")
        legacy_presence_xuids = [
            row[0]
            for row in db.execute(
                """SELECT xuid FROM ledger
                   WHERE ref = 'presence' OR ref LIKE 'presence:%'
                   GROUP BY xuid
                   HAVING COUNT(*) > 1 OR MIN(delta) = 0 OR MAX(
                       CASE WHEN ref GLOB 'presence:[0-9]*:[0-9]*' THEN 0 ELSE 1 END
                   ) = 1"""
            ).fetchall()
        ]
        for xuid in legacy_presence_xuids:
            total_delta, max_created = db.execute(
                """SELECT COALESCE(SUM(delta), 0), COALESCE(MAX(created), 0)
                   FROM ledger WHERE xuid=? AND (ref='presence' OR ref LIKE 'presence:%')""",
                (xuid,),
            ).fetchone()
            if max_created > 0:
                last_day = (max_created // 86400) * 86400
                day_sum = db.execute(
                    """SELECT COALESCE(SUM(delta), 0) FROM ledger
                       WHERE xuid=? AND created > 0 AND created >= ? AND created < ?
                       AND (ref='presence' OR ref LIKE 'presence:%')""",
                    (xuid, last_day, last_day + 86400),
                ).fetchone()[0]
                acct_row = db.execute(
                    "SELECT passive_day, passive_today FROM accounts WHERE xuid=?",
                    (xuid,),
                ).fetchone()
                if acct_row is not None and (acct_row[1] == 0 or acct_row[0] < last_day):
                    db.execute(
                        "UPDATE accounts SET passive_day=?, passive_today=? WHERE xuid=?",
                        (last_day, max(0, day_sum), xuid),
                    )
            if total_delta != 0:
                cur = db.execute(
                    "INSERT OR REPLACE INTO ledger(xuid, ref, delta, created) VALUES(?,?,?,?)",
                    (xuid, f"presence:{max_created}:1", total_delta, max_created),
                )
                db.execute(
                    "DELETE FROM ledger WHERE xuid=? AND (ref='presence' OR ref LIKE 'presence:%') AND rowid != ?",
                    (xuid, cur.lastrowid),
                )
            else:
                db.execute(
                    "DELETE FROM ledger WHERE xuid=? AND (ref='presence' OR ref LIKE 'presence:%')",
                    (xuid,),
                )
        db.execute("CREATE INDEX IF NOT EXISTS idx_sessions_expires ON sessions(expires)")
        db.execute("CREATE INDEX IF NOT EXISTS idx_edit_receipts_created ON edit_receipts(created) WHERE created > 0")
        db.execute("CREATE INDEX IF NOT EXISTS idx_admin_presence_seen ON admin_presence(last_seen)")
        if not db.execute("SELECT 1 FROM admin_user_platforms LIMIT 1").fetchone():
            # One-time seed from the single last-seen platform recorded before 1.9.4.
            db.execute("""INSERT OR IGNORE INTO admin_user_platforms
                          SELECT xuid,platform,app_version,last_seen,last_seen FROM admin_presence
                          WHERE platform IS NOT NULL AND platform!=''""")
        db.execute("CREATE INDEX IF NOT EXISTS idx_admin_large_credits ON ledger(created DESC) WHERE delta>=100")
        db.execute("""CREATE INDEX IF NOT EXISTS idx_ledger_tcg_spending ON ledger(delta)
                      WHERE delta<0 AND (ref GLOB 'booster:*' OR ref GLOB 'weekly-card:*')""")
        db.execute("CREATE INDEX IF NOT EXISTS idx_ledger_xuid_created ON ledger(xuid, created)")
        for table in ("uno_matches", "poker_matches", "kart_matches", "tcg_matches"):
            db.execute(f"CREATE INDEX IF NOT EXISTS idx_{table}_expires ON {table}(expires)")


def _should_run_gc(db, bucket, now, interval=GC_INTERVAL_SECONDS):
    row = db.execute("PRAGMA database_list").fetchone()
    db_path = row[2] if row else ""
    if not db_path:
        return True
    key = (db_path, bucket)
    with _GC_LOCK:
        last = _GC_LAST_RUN.get(key)
        if last is None or now - last >= interval or now < last:
            if len(_GC_LAST_RUN) >= 256:
                _GC_LAST_RUN.clear()
            _GC_LAST_RUN[key] = now
            return True
        return False


def open_db(path=None):
    target = path or os.environ["PSBOX_ECONOMY_DB"]
    db = sqlite3.connect(target, timeout=10)
    try:
        db.execute("PRAGMA foreign_keys=ON")
        db.execute("PRAGMA busy_timeout=10000")
        db.execute("PRAGMA synchronous=NORMAL")
        db.execute("PRAGMA temp_store=MEMORY")
        db.execute("PRAGMA cache_size=-4000")
        if target != ":memory:":
            resolved = os.path.abspath(target)
            stat = os.stat(resolved)
            if (resolved, stat.st_ino) not in _INITIALIZED_DBS or stat.st_size == 0:
                with _INIT_LOCK:
                    stat = os.stat(resolved)
                    if (resolved, stat.st_ino) not in _INITIALIZED_DBS or stat.st_size == 0:
                        init_db(db)
                        stat = os.stat(resolved)
                        _INITIALIZED_DBS.add((resolved, stat.st_ino))
        else:
            init_db(db)
        return db
    except Exception:
        db.close()
        raise


def provision(db, xuid, now):
    created = db.execute("INSERT OR IGNORE INTO accounts(xuid,last_seen) VALUES(?,?)", (xuid, now))
    if not created.rowcount:
        return
    db.execute("INSERT INTO ledger(xuid, ref, delta, created) VALUES(?, 'starter', ?, ?)",
               (xuid, STARTER_GOLD, now))
    db.executemany("INSERT INTO inventory VALUES(?,?,1)", [(xuid, item) for item, *_ in STARTER_LAYOUT])
    cards = CATALOG["starter_deck"]
    db.executemany("INSERT INTO collection VALUES(?,?,?)", [(xuid, k, v) for k, v in cards.items()])
    db.execute("INSERT INTO decks VALUES(?,0,?,?)", (xuid, "Chama da Aurora", json.dumps(cards)))


def passive_gold_today(db, xuid, now):
    day_start = (now // 86400) * 86400
    try:
        row = db.execute(
            "SELECT passive_day, passive_today FROM accounts WHERE xuid=?",
            (xuid,),
        ).fetchone()
    except sqlite3.OperationalError:
        row = None
    if row is not None:
        return row[1] if row[0] == day_start else 0
    return db.execute(
        """SELECT COALESCE(SUM(delta), 0) FROM ledger
           WHERE xuid=? AND created > 0 AND created >= ? AND created < ?
           AND (ref = 'presence' OR ref LIKE 'presence:%')""",
        (xuid, day_start, day_start + 86400),
    ).fetchone()[0]


def minigame_gold_today(db, xuid, now):
    day_start = (now // 86400) * 86400
    return db.execute(
        """SELECT COALESCE(SUM(delta), 0) FROM ledger
           WHERE xuid=? AND created > 0 AND created >= ? AND created < ?
           AND (ref LIKE 'uno:%' OR ref LIKE 'poker:%' OR ref LIKE 'kart:%' OR ref LIKE 'tcg:%' OR ref LIKE 'tcg_online:%')""",
        (xuid, day_start, day_start + 86400),
    ).fetchone()[0]


PLATFORMS = {
    "ps5": "PS5",
    "playstation 5": "PS5",
    "playstation5": "PS5",
    "ps4": "PS4",
    "playstation 4": "PS4",
    "playstation4": "PS4",
    "steam deck": "Steam Deck",
    "steamdeck": "Steam Deck",
    "steam_deck": "Steam Deck",
    "linux": "Linux",
    "windows": "Windows",
    "win32": "Windows",
    "android": "Android",
}
SUBSCRIPTIONS = {
    "free": "free",
    "f2p": "free",
    "essential": "essential",
    "core": "essential",
    "standard": "standard",
    "premium": "premium",
    "ultimate": "ultimate",
    "pc": "pc",
    "gamepass": "gamepass",
    "game_pass": "gamepass",
    "console": "console",
    "remote_play": "remote_play",
}


def clean_platform(value):
    if not isinstance(value, str):
        return None
    return PLATFORMS.get(" ".join(value.split()).casefold())


def clean_subscription(value):
    if not isinstance(value, str):
        return None
    key = re.sub(r"[\s-]+", "_", value.strip().casefold()).strip("_")
    return SUBSCRIPTIONS.get(key)


def clean_stream_game(value):
    if not isinstance(value, str):
        return None
    text = " ".join("".join(ch if ord(ch) >= 32 and ord(ch) != 127 else " " for ch in value).split())
    return text[:80].rstrip() or None


def clean_gamertag(value):
    if not isinstance(value, str):
        return None
    text = " ".join(
        "".join(ch if ord(ch) >= 32 and not (0x7F <= ord(ch) <= 0x9F) else " " for ch in value).split()
    )
    return text[:64].rstrip() or None


def clean_release(value):
    if not isinstance(value, str):
        return None
    text = re.sub(r"[^A-Za-z0-9._+-]", "", value.strip())
    return text[:32] or None


def sanitize_feedback_message(value):
    if not isinstance(value, str) or len(value) > 8192:
        raise ValueError
    normalized = value.replace("\r\n", "\n").replace("\r", "\n")
    filtered = "".join(
        ch for ch in normalized
        if ch == "\n" or (ord(ch) >= 32 and not (0x7F <= ord(ch) <= 0x9F))
    )
    lines = [line.rstrip() for line in filtered.split("\n")]
    collapsed = re.sub(r"\n{3,}", "\n\n", "\n".join(lines)).strip()
    if len(collapsed) > FEEDBACK_MAX_LENGTH:
        collapsed = collapsed[:FEEDBACK_MAX_LENGTH].rstrip()
    if len(collapsed) < FEEDBACK_MIN_LENGTH:
        raise ValueError
    return collapsed


def submit_feedback(db, xuid, request_id, payload, *, now=None):
    now = int(time()) if now is None else now
    if not isinstance(request_id, str) or not re.fullmatch(r"[A-Za-z0-9_-]{8,64}", request_id):
        raise ValueError
    if not isinstance(payload, dict):
        raise ValueError
    allowed_keys = {"category", "message", "gamertag", "platform", "release", "request_id", "requestId"}
    if not ({"category", "message"} <= set(payload) <= allowed_keys) or (
        "request_id" in payload and "requestId" in payload
    ):
        raise ValueError
    category = payload.get("category")
    if not isinstance(category, str) or category not in FEEDBACK_CATEGORIES:
        raise ValueError
    message = sanitize_feedback_message(payload.get("message"))
    existing = db.execute(
        "SELECT id, xuid, category, message, status, created FROM player_feedback WHERE request_id=?",
        (request_id,),
    ).fetchone()
    if existing:
        if (existing[1], existing[2], existing[3]) != (xuid, category, message):
            raise Conflict
        return dict(
            id=existing[0],
            category=existing[2],
            status=existing[4],
            created=existing[5],
            duplicate=True,
        )
    hourly = db.execute(
        "SELECT COUNT(*) FROM player_feedback WHERE xuid=? AND created>?",
        (xuid, now - 3600),
    ).fetchone()[0]
    if hourly >= FEEDBACK_HOURLY_LIMIT:
        raise RateLimited("hourly")
    day_start = now - (now % 86400)
    daily = db.execute(
        "SELECT COUNT(*) FROM player_feedback WHERE xuid=? AND created>=?",
        (xuid, day_start),
    ).fetchone()[0]
    if daily >= FEEDBACK_DAILY_LIMIT:
        raise RateLimited("daily")
    pres = db.execute(
        "SELECT gamertag, platform FROM admin_presence WHERE xuid=?",
        (xuid,),
    ).fetchone()
    gamertag = (clean_gamertag(pres[0]) if pres and pres[0] else None) or clean_gamertag(payload.get("gamertag"))
    platform = (clean_platform(pres[1]) if pres and pres[1] else None) or clean_platform(payload.get("platform"))
    release = clean_release(payload.get("release"))
    cur = db.execute(
        """INSERT INTO player_feedback(
               request_id, xuid, gamertag, platform, category, message, release, status, created
           ) VALUES(?,?,?,?,?,?,?,'open',?)""",
        (request_id, xuid, gamertag, platform, category, message, release, now),
    )
    return dict(
        id=cur.lastrowid,
        category=category,
        status="open",
        created=now,
        duplicate=False,
    )


def parse_presence_meta(payload):
    data = payload if isinstance(payload, dict) else {}
    raw_activity = data.get("activity")
    is_streaming = isinstance(raw_activity, str) and raw_activity.strip().casefold() == "streaming"
    return (
        clean_platform(data.get("platform")),
        clean_subscription(data.get("subscription")),
        is_streaming,
        clean_stream_game(data.get("streamGame")) if is_streaming else None,
    )


def record_event(db, xuid, kind, now, detail=""):
    db.execute("INSERT INTO loft_events(xuid,kind,detail,created) VALUES(?,?,?,?)",
               (xuid, kind, detail, now))


def record_spending(db, category, gold, now):
    if not category or gold <= 0:
        return
    db.execute("""INSERT INTO gold_spending_daily(day,category,gold) VALUES(?,?,?)
                  ON CONFLICT(day,category) DO UPDATE SET gold=gold+excluded.gold""",
               (now // 86400 * 86400, category, gold))


def clean_app_version(version):
    return version if isinstance(version, str) and re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9.+_-]{0,39}", version) else None


def clean_screen(screen):
    return screen if screen in ("loft", "dashboard", "streaming", "other") else None


def record_user_platform(db, xuid, platform, version, now):
    """Remember each platform an account uses. Rewrites the row only when the version
    changes or every 5 minutes, so the 20 s heartbeat rarely touches the page."""
    if not platform:
        return
    db.execute("""INSERT INTO admin_user_platforms(xuid,platform,app_version,first_seen,last_seen)
                  VALUES(?,?,?,?,?)
                  ON CONFLICT(xuid,platform) DO UPDATE SET
                      app_version=COALESCE(excluded.app_version,admin_user_platforms.app_version),
                      last_seen=MAX(admin_user_platforms.last_seen,excluded.last_seen)
                  WHERE admin_user_platforms.last_seen<=excluded.last_seen-300
                     OR (excluded.app_version IS NOT NULL
                         AND admin_user_platforms.app_version IS NOT excluded.app_version)""",
               (xuid, platform, version, now, now))


def record_client_screen(db, xuid, now, payload, session, update_presence=True):
    data = payload or {}
    screen = data.get("screen")
    if screen == "loft":
        if not db.execute("SELECT 1 FROM loft_signals WHERE xuid=? AND seen>=? LIMIT 1", (xuid, now-60)).fetchone():
            record_event(db, xuid, "visit", now)
        db.execute("DELETE FROM loft_signals WHERE xuid=? AND seen<?", (xuid, now-60))
        db.execute("""INSERT INTO loft_signals VALUES(?,?,?) ON CONFLICT(xuid,session)
                      DO UPDATE SET seen=MAX(seen,excluded.seen)""", (xuid, session, now))
    else:
        db.execute("DELETE FROM loft_signals WHERE xuid=? AND session=? AND seen<=?", (xuid, session, now))
    if update_presence:
        db.execute("""UPDATE admin_presence SET app_version=COALESCE(?,app_version),screen=?
                      WHERE xuid=? AND last_seen=?""",
                   (clean_app_version(data.get("appVersion")), clean_screen(screen), xuid, now))


def heartbeat(db, xuid, session_digest, now, payload=None):
    platform, subscription, is_streaming, stream_game = parse_presence_meta(payload)
    data = payload if isinstance(payload, dict) else {}
    app_version = clean_app_version(data.get("appVersion"))
    screen = clean_screen(data.get("screen"))
    previous = db.execute("SELECT last_seen FROM session_presence WHERE digest=?",
                          (session_digest,)).fetchone()
    if previous and now < previous[0]:
        return
    same_second = bool(previous and now == previous[0])
    if not same_second:
        db.execute("""INSERT INTO session_presence VALUES(?,?) ON CONFLICT(digest)
                      DO UPDATE SET last_seen=excluded.last_seen""", (session_digest, now))
        last, remainder = db.execute("SELECT last_seen,remainder FROM accounts WHERE xuid=?", (xuid,)).fetchone()
        prev_tick = max(last, previous[0]) if previous else last
        # Count only confirmed intervals, once per account even with several clients.
        elapsed = max(0, now - prev_tick) if previous and now - previous[0] <= 60 else 0
    else:
        elapsed = 0
    # app_version/screen ride along in the same upsert. They follow only the newest
    # request (SET expressions read the old row, so last_seen is pre-update here).
    newest_meta = """,
                          app_version=CASE WHEN excluded.last_seen>=admin_presence.last_seen
                              THEN COALESCE(excluded.app_version,admin_presence.app_version)
                              ELSE admin_presence.app_version END,
                          screen=CASE WHEN excluded.last_seen>=admin_presence.last_seen
                              THEN excluded.screen ELSE admin_presence.screen END"""
    if is_streaming:
        db.execute("""INSERT INTO admin_presence(
                          xuid,last_seen,seconds,activity,activity_since,match_id,
                          chilling_seconds,streaming_seconds,platform,subscription,stream_game,
                          app_version,screen)
                      VALUES(?,?,?,'streaming',?,NULL,0,?,?,?,?,?,?)
                      ON CONFLICT(xuid) DO UPDATE SET
                          last_seen=MAX(last_seen,excluded.last_seen),
                          seconds=seconds+excluded.seconds,
                          streaming_seconds=streaming_seconds+excluded.streaming_seconds,
                          activity='streaming',
                          activity_since=excluded.activity_since,
                          match_id=NULL,
                          platform=COALESCE(excluded.platform,admin_presence.platform),
                          subscription=COALESCE(excluded.subscription,admin_presence.subscription),
                          stream_game=COALESCE(excluded.stream_game,
                              CASE WHEN admin_presence.activity='streaming' THEN admin_presence.stream_game ELSE NULL END)"""
                   + newest_meta,
                   (xuid, now, elapsed, now, elapsed, platform, subscription, stream_game, app_version, screen))
    else:
        db.execute("""INSERT INTO admin_presence(
                          xuid,last_seen,seconds,chilling_seconds,platform,subscription,stream_game,
                          app_version,screen)
                      VALUES(?,?,?,?,?,?,NULL,?,?)
                      ON CONFLICT(xuid) DO UPDATE SET
                          last_seen=MAX(last_seen,excluded.last_seen),
                          seconds=seconds+excluded.seconds,
                          chilling_seconds=chilling_seconds+CASE
                              WHEN activity IS NULL OR activity='streaming' OR activity_since<excluded.last_seen-600
                              THEN excluded.seconds ELSE 0 END,
                          uno_seconds=uno_seconds+CASE WHEN activity='uno' AND activity_since>=excluded.last_seen-600
                              THEN excluded.seconds ELSE 0 END,
                          poker_seconds=poker_seconds+CASE WHEN activity='poker' AND activity_since>=excluded.last_seen-600
                              THEN excluded.seconds ELSE 0 END,
                          kart_seconds=kart_seconds+CASE WHEN activity='kart' AND activity_since>=excluded.last_seen-600
                              THEN excluded.seconds ELSE 0 END,
                          tcg_seconds=tcg_seconds+CASE WHEN activity='tcg' AND activity_since>=excluded.last_seen-600
                              THEN excluded.seconds ELSE 0 END,
                          activity=CASE WHEN activity='streaming' THEN NULL ELSE activity END,
                          activity_since=CASE WHEN activity='streaming' THEN NULL ELSE activity_since END,
                          platform=COALESCE(excluded.platform,admin_presence.platform),
                          subscription=COALESCE(excluded.subscription,admin_presence.subscription),
                          stream_game=NULL""" + newest_meta,
                   (xuid, now, elapsed, elapsed, platform, subscription, app_version, screen))
    record_user_platform(db, xuid, platform, app_version, now)
    record_client_screen(db, xuid, now, payload, session_digest, update_presence=False)
    # Credit only this session's confirmed interval, excluding time already credited by another client.
    if elapsed <= 0:
        return
    day_start = (now // 86400) * 86400
    eligible_elapsed = elapsed
    if prev_tick < day_start and passive_gold_today(db, xuid, prev_tick) >= PASSIVE_DAILY_GOLD_CAP:
        remainder = 0
        eligible_elapsed = max(0, now - day_start)
    earned_today = passive_gold_today(db, xuid, now)
    remaining_cap = max(0, PASSIVE_DAILY_GOLD_CAP - earned_today)
    if remaining_cap <= 0:
        remainder = 0
        credited = 0
    else:
        raw_gold, remainder = divmod(remainder + eligible_elapsed, PASSIVE_SECONDS_PER_GOLD)
        credited = min(raw_gold, remaining_cap)
        if earned_today + credited >= PASSIVE_DAILY_GOLD_CAP:
            remainder = 0
    if credited > 0:
        db.execute("""INSERT INTO gold_daily VALUES(?,'presence',?,0) ON CONFLICT(day,source)
                      DO UPDATE SET incoming=incoming+excluded.incoming""", (day_start, credited))
        prev_passive_total = db.execute(
            "SELECT COALESCE(SUM(delta), 0) FROM ledger WHERE xuid=? AND (ref='presence' OR ref LIKE 'presence:%')",
            (xuid,),
        ).fetchone()[0]
        cur = db.execute(
            "INSERT OR REPLACE INTO ledger(xuid, ref, delta, created) VALUES(?,?,?,?)",
            (xuid, f"presence:{now}:{credited}", prev_passive_total + credited, now),
        )
        db.execute(
            "DELETE FROM ledger WHERE xuid=? AND (ref='presence' OR ref LIKE 'presence:%') AND rowid != ?",
            (xuid, cur.lastrowid),
        )
        db.execute(
            "UPDATE accounts SET last_seen=?, remainder=?, passive_day=?, passive_today=? WHERE xuid=?",
            (now, remainder, day_start, earned_today + credited, xuid),
        )
    else:
        db.execute("UPDATE accounts SET last_seen=?,remainder=? WHERE xuid=?", (now, remainder, xuid))
    return earned_today + credited


def balance(db, xuid):
    return db.execute("SELECT COALESCE(SUM(delta), 0) FROM ledger WHERE xuid=?", (xuid,)).fetchone()[0]


def shop_price_overrides(db):
    rows = db.execute("""SELECT c.item, c.price FROM shop_price_changes AS c
                         JOIN (SELECT MAX(id) AS id FROM shop_price_changes GROUP BY item) AS latest USING(id)
                         WHERE c.price IS NOT NULL""")
    return {item: price for item, price in rows if item in CATALOG["prices"]}


def shop_hidden_items(db):
    return {item: True for (item,) in db.execute("SELECT item FROM shop_hidden_items")
            if item in CATALOG["prices"]}


def is_shop_item_hidden(db, item):
    return db.execute("SELECT 1 FROM shop_hidden_items WHERE item=?", (item,)).fetchone() is not None


def shop_base_price(db, item):
    row = db.execute("SELECT price FROM shop_price_changes WHERE item=? ORDER BY id DESC LIMIT 1", (item,)).fetchone()
    return row[0] if row and row[0] is not None else CATALOG["prices"][item]


def purchase(db, xuid, item, request_id, now=None):
    if item not in CATALOG["prices"] or not re.fullmatch(r"[a-f0-9]{32}", request_id):
        raise ValueError
    prev = db.execute("SELECT item FROM purchases WHERE xuid=? AND request_id=?", (xuid, request_id)).fetchone()
    if prev:
        if prev[0] != item:
            raise Conflict
        return
    if is_shop_item_hidden(db, item):
        raise Conflict
    price = shop_base_price(db, item)
    # Legacy purchases carry no quote or per-item paid-price history.
    if price != CATALOG["prices"][item]:
        raise Conflict
    if balance(db, xuid) < max(1, price):
        raise Conflict
    now = int(time()) if now is None else now
    record_event(db, xuid, "purchase", now, item)
    db.execute("INSERT INTO purchases VALUES(?,?,?)", (xuid, request_id, item))
    db.execute("INSERT INTO ledger(xuid, ref, delta, created) VALUES(?,?,?,?)",
               (xuid, "purchase:" + request_id, -price, now))
    record_spending(db, "consumable" if item in CATALOG["consumables"] else "furniture", price, now)
    db.execute("""INSERT INTO inventory VALUES(?,?,1) ON CONFLICT(xuid,item)
                  DO UPDATE SET quantity=quantity+1""", (xuid, item))


class Conflict(Exception):
    pass


class Forbidden(Exception):
    pass


def verify_xbox(authorization):
    if not authorization.startswith("XBL3.0 x=") or len(authorization) > 32768:
        raise PermissionError
    conn = http.client.HTTPSConnection("profile.xboxlive.com", timeout=8)
    try:
        conn.request("GET", "/users/me/profile/settings?settings=Gamertag", headers={
            "Authorization": authorization, "x-xbl-contract-version": "2"})
        response = conn.getresponse()
        if response.status in (401, 403):
            raise PermissionError
        if response.status != 200:
            raise OSError
        users = json.loads(response.read(65536)).get("profileUsers", [])
        if len(users) != 1 or not re.fullmatch(r"[1-9][0-9]{0,19}", str(users[0].get("id", ""))):
            raise PermissionError
        settings = users[0].get("settings")
        gamertag = next((item.get("value") for item in settings
                         if isinstance(item, dict) and item.get("id") == "Gamertag"), None) if isinstance(settings, list) else None
        if not isinstance(gamertag, str) or not gamertag.strip() or len(gamertag) > 64:
            gamertag = None
        return str(users[0]["id"]), gamertag
    finally:
        conn.close()


def describe_ledger_ref(ref):
    if ref == "starter":
        return "Pacote Inicial do Loft"
    if ref == "presence" or ref.startswith("presence:"):
        return "Tempo online"
    prefix = ref.partition(":")[0]
    if prefix in ("cart", "purchase"):
        return "Compra na Loja do Loft"
    if prefix == "admin-grant":
        return "Ajuste de suporte"
    if prefix == "sale":
        return "Venda de Item"
    if prefix == "booster":
        return "Pacote de Booster TCG"
    if prefix == "weekly-card":
        return "Carta da Vitrine Semanal TCG"
    if prefix == "daily_spin":
        return "Roleta diária"
    if prefix == "uno":
        return "Vitória no PSBox Cards (UNO)"
    if prefix == "poker":
        return "Vitória no PSBox Poker"
    if prefix == "kart":
        return "Copa PSBox Kart"
    if prefix == "tcg":
        return "Duelo PSBox TCG"
    if prefix == "tcg_online":
        return "Duelo Online PSBox TCG (Casual)"
    if prefix in ("stripe_refund", "stripe-live-refund", "stripe-test-refund"):
        return "Estorno de Pagamento (Stripe)"
    if prefix in ("stripe", "stripe-live", "stripe-test"):
        return "Apoio ao Projeto (Stripe)"
    if prefix in ("kofi", "kofi-test"):
        return "Apoio Ko-fi"
    return prefix


def starter_placements():
    return [dict(instance=item, item=item, x=x, y=y, surface=surface,
                 rot=1 if item == "chair_cafe" else 0)
            for item, x, y, surface in STARTER_LAYOUT]


def starter_room_state():
    return dict(
        placements=starter_placements(),
        style=dict(STARTER_STYLE),
        avatarConfig=dict(STARTER_AVATAR),
        activeDeck=0,
    )


def _presence_credit_amount(ref, delta):
    if ref.startswith("presence:") and ref.count(":") >= 2:
        try:
            return int(ref.rsplit(":", 1)[1])
        except ValueError:
            pass
    return delta


def snapshot(db, xuid, now=None, *, passive_today=None):
    now = int(time()) if now is None else now
    def amounts(table, column):
        return dict(db.execute(f"SELECT {column},quantity FROM {table} WHERE xuid=?", (xuid,)))
    decks = [{"slot": slot, "name": name, "cards": json.loads(cards)} for slot, name, cards in
             db.execute("SELECT slot,name,cards FROM decks WHERE xuid=? ORDER BY slot", (xuid,))]
    room_row = db.execute("SELECT revision,state FROM room_edits WHERE xuid=?", (xuid,)).fetchone()
    if room_row:
        revision, parsed_state = room_row[0], json.loads(room_row[1])
    else:
        revision, parsed_state = 0, starter_room_state()
    ledger_rows = db.execute(
        "SELECT ref, delta, created FROM ledger WHERE xuid=? AND delta != 0 AND ref != 'presence' AND NOT ref LIKE 'presence:%' ORDER BY rowid DESC LIMIT 10",
        (xuid,),
    ).fetchall()
    transactions = [
        dict(
            date=datetime.fromtimestamp(created, timezone.utc).strftime("%d/%m %H:%M") if created > 0 else "",
            description=describe_ledger_ref(ref),
            delta=delta,
        )
        for ref, delta, created in reversed(ledger_rows)
    ]
    credit_rows = db.execute("""
        SELECT ref, delta, created FROM ledger
        WHERE xuid=? AND delta > 0 AND (
            ref = 'presence' OR ref LIKE 'presence:%' OR ref LIKE 'uno:%' OR ref LIKE 'poker:%'
            OR ref LIKE 'kart:%' OR ref LIKE 'tcg:%' OR ref LIKE 'tcg_online:%' OR ref LIKE 'daily_spin:%'
        )
        ORDER BY created DESC, rowid DESC LIMIT 32
    """, (xuid,)).fetchall()
    gold_credits = [dict(id=ref, amount=_presence_credit_amount(ref, delta), earnedAt=created)
                    for ref, delta, created in reversed(credit_rows)]
    gold, ledger_version = db.execute(
        "SELECT COALESCE(SUM(delta), 0), COALESCE(MAX(rowid), 0) FROM ledger WHERE xuid=?", (xuid,)
    ).fetchone()
    result = dict(xuid=xuid, gold=gold, goldLedgerVersion=ledger_version, placements=[],
                  inventory=amounts("inventory", "item"), collection=amounts("collection", "card"),
                  decks=decks, transactions=transactions, goldCredits=gold_credits)
    result.update(parsed_state, revision=revision)
    for deck, order in zip(decks, result.pop("deckOrders", [])):
        if order is not None:
            deck["order"] = order
    result["shopPrices"] = shop_price_overrides(db)
    result["shopHiddenItems"] = shop_hidden_items(db)
    result["passiveGoldToday"] = passive_gold_today(db, xuid, now) if passive_today is None else passive_today
    result["passiveDailyCap"] = PASSIVE_DAILY_GOLD_CAP
    result["passiveSecondsPerGold"] = PASSIVE_SECONDS_PER_GOLD
    result["minigameGoldToday"] = minigame_gold_today(db, xuid, now)
    result["minigameHourlyCap"] = MINIGAME_HOURLY_CAP
    result["minigameDailyCap"] = MINIGAME_DAILY_CAP
    result["avatarSync"] = True
    result["minigameRewards"] = replay_rewards_available()
    result["pokerPilot"] = result["minigameRewards"]  # Compatibility with existing builds.
    result["tcgWeeklyShop"] = player_weekly_tcg_shop(db, xuid, now=now)
    result["dailySpin"] = daily_spin_status(db, xuid, now=now)
    return result


def initial_state(db, xuid):
    # All accounts predating this feature have only the original fixed layout.
    if db.execute("SELECT 1 FROM room_edits WHERE xuid=?", (xuid,)).fetchone():
        return
    db.execute("INSERT OR IGNORE INTO inventory VALUES(?, 'window_city', 1)", (xuid,))
    db.execute("INSERT INTO room_edits VALUES(?,0,?)",
               (xuid, json.dumps(starter_room_state())))


def integer(value, low, high):
    if type(value) is not int or not low <= value <= high:
        raise ValueError
    return value


WEEK_EPOCH_OFFSET_UTC = 345600  # Monday 1970-01-05 00:00:00 UTC
WEEK_SECONDS = 604800
WEEKLY_SHOP_SLOTS = (
    (0, "common", 35),
    (1, "uncommon", 90),
    (2, "rare", 250),
)
WEEKLY_SHOP_THEMES = (
    ("flame", "fire", "Coleção da Chama"),
    ("frost", "frost", "Coleção Glacial"),
    ("nature", "nature", "Coleção Silvestre"),
    ("solar", "light", "Coleção Solar"),
    ("umbral", "shadow", "Coleção Umbral"),
    ("royal", "all", "Coleção Real"),
)


def _weekly_mix32(value):
    x = (value + 0x9E3779B9) & 0xFFFFFFFF
    x = ((x ^ (x >> 16)) * 0x85EBCA6B) & 0xFFFFFFFF
    x = ((x ^ (x >> 13)) * 0xC2B2AE35) & 0xFFFFFFFF
    return (x ^ (x >> 16)) & 0xFFFFFFFF


def _iso_week_key_from_monday(week_start):
    thu_days = (week_start + 3 * 86400) // 86400
    z = thu_days + 719468
    era = (z if z >= 0 else z - 146096) // 146097
    doe = z - era * 146097
    yoe = (doe - doe // 1460 + doe // 36524 - doe // 146096) // 365
    y = yoe + era * 400
    doy = doe - (365 * yoe + yoe // 4 - yoe // 100)
    mp = (5 * doy + 2) // 153
    m = mp + (3 if mp < 10 else -9)
    year = y + (1 if m <= 2 else 0)
    y0 = year - 1
    leaps = y0 // 4 - y0 // 100 + y0 // 400 - (1969 // 4 - 1969 // 100 + 1969 // 400)
    jan1_days = (year - 1970) * 365 + leaps
    iso_week = 1 + (thu_days - jan1_days) // 7
    return f"{year:04d}-W{iso_week:02d}"


def _card_set_code(card_id):
    prefix, sep, _ = card_id.partition("_")
    return prefix.upper() if sep and prefix else "S01"


def weekly_tcg_shop(now=None, catalog=None):
    now = int(time()) if now is None else int(now)
    clamped = max(WEEK_EPOCH_OFFSET_UTC, now)
    week_index = (clamped - WEEK_EPOCH_OFFSET_UTC) // WEEK_SECONDS
    week_start = WEEK_EPOCH_OFFSET_UTC + week_index * WEEK_SECONDS
    renews_at = week_start + WEEK_SECONDS
    week_key = _iso_week_key_from_monday(week_start)

    booster_cfg = (CATALOG if catalog is None else catalog)["booster"]
    weekly_cfg = booster_cfg.get("weeklyShop", {})
    prices = weekly_cfg.get("pricesByRarity", {})
    elem_map = weekly_cfg.get("cardElements", {})

    allowed_rarities = {"common", "uncommon", "rare"}
    global_pools = {r: [] for r in allowed_rarities}
    set_pools = {}
    sets_found = set()
    for card_id, rarity, is_basic, _has_fa in sorted(booster_cfg["cards"], key=lambda row: row[0]):
        if is_basic or rarity not in allowed_rarities or "@" in card_id:
            continue
        set_code = _card_set_code(card_id)
        sets_found.add(set_code)
        global_pools[rarity].append(card_id)
        set_pools.setdefault((set_code, rarity), []).append(card_id)
    sets = sorted(sets_found) or ["S01"]

    prev_cards = set()
    chosen_items = []
    active_set = sets[0]
    active_theme = WEEKLY_SHOP_THEMES[0]
    start_u = max(0, week_index - 6)
    for u in range(start_u, week_index + 1):
        set_idx = u % len(sets)
        set_code = sets[set_idx]
        theme_idx = ((u // len(sets)) + set_idx) % len(WEEKLY_SHOP_THEMES)
        theme = WEEKLY_SHOP_THEMES[theme_idx]
        theme_elem = theme[1]

        week_picks = []
        used_this_week = set()
        for slot, rarity, default_price in WEEKLY_SHOP_SLOTS:
            base_pool = set_pools.get((set_code, rarity)) or global_pools[rarity]
            if theme_elem != "all":
                themed_pool = [cid for cid in base_pool if elem_map.get(cid) == theme_elem]
            else:
                themed_pool = list(base_pool)
            if not themed_pool:
                themed_pool = list(base_pool)
            candidates = [cid for cid in themed_pool if cid not in prev_cards and cid not in used_this_week]
            if not candidates:
                candidates = [cid for cid in base_pool if cid not in prev_cards and cid not in used_this_week]
            if not candidates:
                candidates = list(themed_pool)
            h = _weekly_mix32(((u & 0xFFFFFFFF) * 0x045D9F3B + (slot + 1) * 0x119DE1F3) & 0xFFFFFFFF)
            picked = candidates[h % len(candidates)]
            used_this_week.add(picked)
            price = int(prices.get(rarity, default_price))
            week_picks.append(dict(slot=slot, card=picked, rarity=rarity, price=price))

        prev_cards = used_this_week
        if u == week_index:
            chosen_items = week_picks
            active_set = set_code
            active_theme = theme

    return dict(
        weekIndex=week_index,
        weekKey=week_key,
        setId=active_set,
        themeId=active_theme[0],
        themeTitle=active_theme[2],
        renewsAt=renews_at,
        items=chosen_items,
    )


def player_weekly_tcg_shop(db, xuid, now=None):
    shop = weekly_tcg_shop(now=now)
    bought = {
        row[0]
        for row in db.execute(
            "SELECT slot FROM tcg_weekly_purchases WHERE xuid=? AND week_key=?",
            (xuid, shop["weekKey"]),
        )
    }
    for item in shop["items"]:
        item["bought"] = item["slot"] in bought
    return shop


def buy_weekly_card(db, xuid, request_id, slot, *, week_key=None, now=None):
    now = int(time()) if now is None else int(now)
    if not isinstance(request_id, str) or not re.fullmatch(r"[a-f0-9]{32}", request_id):
        raise ValueError
    slot = integer(slot, 0, len(WEEKLY_SHOP_SLOTS) - 1)
    if week_key is not None and (not isinstance(week_key, str) or not re.fullmatch(r"[0-9]{4}-W[0-9]{2}", week_key)):
        raise ValueError
    saved = db.execute(
        "SELECT week_key, slot, card, price FROM tcg_weekly_purchases WHERE xuid=? AND request_id=?",
        (xuid, request_id),
    ).fetchone()
    if saved:
        if saved[1] != slot or (week_key is not None and saved[0] != week_key):
            raise Conflict
        return dict(weekKey=saved[0], slot=saved[1], card=saved[2], price=saved[3])

    shop = weekly_tcg_shop(now=now)
    if week_key is not None and week_key != shop["weekKey"]:
        raise Conflict
    if db.execute(
        "SELECT 1 FROM tcg_weekly_purchases WHERE xuid=? AND week_key=? AND slot=?",
        (xuid, shop["weekKey"], slot),
    ).fetchone():
        raise Conflict
    offer = shop["items"][slot]
    card_id = offer["card"]
    price = offer["price"]
    if balance(db, xuid) < price:
        raise Conflict
    db.execute(
        "INSERT INTO tcg_weekly_purchases(xuid, week_key, slot, card, price, request_id, created) VALUES(?,?,?,?,?,?,?)",
        (xuid, shop["weekKey"], slot, card_id, price, request_id, now),
    )
    db.execute(
        "INSERT INTO collection VALUES(?,?,1) ON CONFLICT(xuid,card) DO UPDATE SET quantity=quantity+1",
        (xuid, card_id),
    )
    db.execute(
        "INSERT INTO ledger(xuid, ref, delta, created) VALUES(?,?,?,?)",
        (xuid, f"weekly-card:{shop['weekKey']}:{card_id}", -price, now),
    )
    record_spending(db, "tcg_weekly", price, now)
    record_event(db, xuid, "purchase", now, card_id)
    return dict(weekKey=shop["weekKey"], slot=slot, card=card_id, rarity=offer["rarity"], price=price)


def _roll_booster_pack(db, xuid, config):
    rng = random.SystemRandom()
    cards = config["cards"]
    energy = [card for card in cards if card[2]]
    rates = config["rarityProbabilities"]
    pools = {rarity: [card for card in cards if card[1] == rarity and not card[2]]
             for rarity in rates}
    pulls = []
    for i in range(config["cardsPerPack"]):
        pool = energy if i < config["guaranteedEnergySlots"] else pools[
            rng.choices(list(rates), weights=list(rates.values()))[0]]
        card, _, basic, has_full_art = rng.choice(pool or cards)
        full_art = not basic and has_full_art and rng.random() * 100 < config["fullArtChancePct"]
        foil = not full_art and rng.random() * 100 < config["foilChancePct"]
        key = card + ("@fullart" if full_art else "@foil" if foil else "")
        new = db.execute("SELECT 1 FROM collection WHERE xuid=? AND card=?", (xuid, key)).fetchone() is None
        db.execute("""INSERT INTO collection VALUES(?,?,1) ON CONFLICT(xuid,card)
                      DO UPDATE SET quantity=quantity+1""", (xuid, key))
        db.execute("""INSERT INTO pack_card_counts VALUES(?,?,1) ON CONFLICT(set_code,card)
                      DO UPDATE SET quantity=quantity+1""", (config["setCode"], key))
        pulls.append(dict(card=key, new=new))
    return pulls


def open_booster(db, xuid, request_id, state, now=None):
    config = CATALOG["booster"]
    price = config["boosterPriceGold"]
    if balance(db, xuid) < max(1, price):
        raise Conflict
    now = int(time()) if now is None else now
    pulls = _roll_booster_pack(db, xuid, config)
    db.execute("INSERT INTO ledger(xuid, ref, delta, created) VALUES(?,?,?,?)",
               (xuid, "booster:" + request_id, -price, now))
    record_spending(db, "tcg_booster", price, now)
    db.execute("""INSERT INTO booster_sales VALUES(?,?,1) ON CONFLICT(xuid,set_code)
                  DO UPDATE SET quantity=quantity+1""", (xuid, config["setCode"]))
    record_event(db, xuid, "purchase", now, "Booster " + config["setCode"])
    state["packsOpened"] = state.get("packsOpened", 0) + 1
    return pulls


def open_inventory_booster(db, xuid, request_id, state, now=None):
    config = CATALOG["booster"]
    row = db.execute("SELECT quantity FROM inventory WHERE xuid=? AND item=?",
                     (xuid, "tcg_booster_pack")).fetchone()
    if not row or row[0] < 1:
        raise Conflict
    remaining = row[0] - 1
    if remaining:
        db.execute("UPDATE inventory SET quantity=? WHERE xuid=? AND item=?",
                   (remaining, xuid, "tcg_booster_pack"))
    else:
        db.execute("DELETE FROM inventory WHERE xuid=? AND item=?",
                   (xuid, "tcg_booster_pack"))
    now = int(time()) if now is None else now
    pulls = _roll_booster_pack(db, xuid, config)
    record_event(db, xuid, "daily_spin_booster", now, "Booster Inv " + config["setCode"])
    state["packsOpened"] = state.get("packsOpened", 0) + 1
    return pulls


def _utc_spin_day(now):
    now_i = int(now)
    day_num = now_i // 86400
    day_start = day_num * 86400
    spin_day = datetime.fromtimestamp(day_start, timezone.utc).strftime("%Y-%m-%d")
    prev_day = datetime.fromtimestamp((day_num - 1) * 86400, timezone.utc).strftime("%Y-%m-%d")
    next_reset_sec = max(0, (day_start + 86400) - now_i)
    return spin_day, prev_day, next_reset_sec


def _format_daily_spin_row(row):
    r_day, r_streak, r_slice, r_kind, r_id, r_amt, r_json, r_created = row
    parsed = json.loads(r_json) if r_json else {}
    return dict(
        spinDay=r_day,
        streak=r_streak,
        sliceIndex=r_slice,
        kind=r_kind,
        rewardId=r_id,
        amount=r_amt,
        cards=parsed.get("cards", []),
        createdAt=r_created,
    )


def daily_spin_status(db, xuid, now=None):
    now = int(time()) if now is None else int(now)
    spin_day, prev_day, next_reset_sec = _utc_spin_day(now)
    row = db.execute(
        """SELECT spin_day, streak, slice_index, reward_kind, reward_id, reward_amount, reward_json, created_at
           FROM daily_spins WHERE xuid=? ORDER BY spin_day DESC LIMIT 1""",
        (xuid,),
    ).fetchone()
    last_reward = None
    can_spin = True
    streak = 0
    if row is not None:
        last_reward = _format_daily_spin_row(row)
        if row[0] == spin_day:
            can_spin = False
            streak = row[1]
        elif row[0] == prev_day:
            can_spin = True
            streak = row[1]
        else:
            can_spin = True
            streak = 0
    return dict(
        canSpin=can_spin,
        spinDay=spin_day,
        streak=streak,
        nextResetSec=next_reset_sec,
        lastReward=last_reward,
    )


def perform_daily_spin(db, xuid, request_id="", now=None):
    now = int(time()) if now is None else int(now)
    if request_id is None:
        request_id = ""
    if request_id != "" and (not isinstance(request_id, str) or not re.fullmatch(r"[a-f0-9]{32}", request_id)):
        raise ValueError
    spin_day, prev_day, _ = _utc_spin_day(now)
    if request_id:
        saved_req = db.execute(
            """SELECT spin_day, streak, slice_index, reward_kind, reward_id, reward_amount, reward_json, created_at
               FROM daily_spins WHERE xuid=? AND request_id=?""",
            (xuid, request_id),
        ).fetchone()
        if saved_req is not None:
            if saved_req[0] != spin_day:
                raise Conflict
            return _format_daily_spin_row(saved_req)

    if db.execute("SELECT 1 FROM daily_spins WHERE xuid=? AND spin_day=?", (xuid, spin_day)).fetchone():
        raise Conflict

    initial_state(db, xuid)
    prev_row = db.execute(
        "SELECT spin_day, streak FROM daily_spins WHERE xuid=? ORDER BY spin_day DESC LIMIT 1",
        (xuid,),
    ).fetchone()
    new_streak = (prev_row[1] + 1) if (prev_row is not None and prev_row[0] == prev_day) else 1

    roll = secrets.randbelow(1000)
    acc = 0
    slice_index, reward_kind, reward_amount = 0, "gold", 5
    for idx, kind, amount, weight in DAILY_SPIN_SLICES:
        acc += weight
        if roll < acc:
            slice_index, reward_kind, reward_amount = idx, kind, amount
            break

    cards = []
    gold_earned = 0
    if reward_kind == "gold":
        reward_id = "gold"
        gold_earned = reward_amount
        db.execute(
            "INSERT INTO ledger(xuid, ref, delta, created) VALUES(?,?,?,?)",
            (xuid, f"daily_spin:{spin_day}", reward_amount, now),
        )
        detail = f"+{reward_amount} Gold"
    elif reward_kind == "item":
        reward_id = DAILY_SPIN_SLICE_ITEMS.get(slice_index, "game_uno")
        db.execute(
            "INSERT INTO inventory VALUES(?,?,1) ON CONFLICT(xuid,item) DO UPDATE SET quantity=quantity+1",
            (xuid, reward_id),
        )
        detail = reward_id
    elif reward_kind == "card":
        reward_id = DAILY_SPIN_RARE_CARD
        cards = [{"card": reward_id}]
        db.execute(
            "INSERT INTO collection(xuid, card, quantity) VALUES(?,?,1) ON CONFLICT(xuid,card) DO UPDATE SET quantity=quantity+1",
            (xuid, reward_id),
        )
        detail = reward_id
    else:
        reward_id = "tcg_booster_pack"
        reward_amount = 1
        db.execute(
            "INSERT INTO inventory VALUES(?,?,1) ON CONFLICT(xuid,item) DO UPDATE SET quantity=quantity+1",
            (xuid, reward_id),
        )
        detail = "tcg_booster_pack"

    reward_json = json.dumps({"cards": cards})
    db.execute(
        """INSERT INTO daily_spins(
               xuid, spin_day, streak, slice_index, reward_kind, reward_id, reward_amount,
               reward_json, request_id, created_at
           ) VALUES(?,?,?,?,?,?,?,?,?,?)""",
        (xuid, spin_day, new_streak, slice_index, reward_kind, reward_id, reward_amount,
         reward_json, request_id, now),
    )
    record_event(db, xuid, "daily_spin", now, detail)
    db.execute(
        """INSERT INTO admin_activity(xuid, game, starts, finishes, wins, reward_gold)
           VALUES(?, 'daily_spin', 1, 1, 1, ?)
           ON CONFLICT(xuid, game) DO UPDATE SET
               starts=starts+1, finishes=finishes+1, wins=wins+1,
               reward_gold=reward_gold+excluded.reward_gold""",
        (xuid, gold_earned),
    )
    return dict(
        spinDay=spin_day,
        streak=new_streak,
        sliceIndex=slice_index,
        kind=reward_kind,
        rewardId=reward_id,
        amount=reward_amount,
        cards=cards,
        createdAt=now,
    )


def furniture_price(key, base_price=None):
    match = re.fullmatch(r"(\w+)(?:@(#(?:[A-F0-9]{6})|-)(?::(#[A-F0-9]{6}))?)?", key)
    if not match or match[1] not in CATALOG["prices"]:
        raise ValueError
    if match[2] == "-" and match[3] is None:
        raise ValueError
    price = CATALOG["prices"][match[1]] if base_price is None else base_price
    palette = "rug" if match[1].startswith("rug_") else "lamp" if match[1] == "lamp_neon" else "default"
    if any(c not in (None, "-") and c not in CATALOG["palettes"][palette] for c in match.groups()[1:]):
        price += max(1, price // 2)
    return price


def rgb_hex(c):
    return f"#{c & 255:02X}{(c >> 8) & 255:02X}{(c >> 16) & 255:02X}"


def sell_item(db, xuid, request_id, state, sale, now=None):
    if not isinstance(sale, dict) or set(sale) != {"kind", "key"} or not isinstance(sale["key"], str):
        raise ValueError
    now = int(time()) if now is None else now
    kind, key = sale["kind"], sale["key"]
    if kind == "furn":
        furniture_price(key)
        base_id = key.partition("@")[0]
        price = shop_base_price(db, base_id)
        reserved = sum(row["item"] == key for row in state["placements"])
        placed_base_count = sum(row["item"].partition("@")[0] == base_id for row in state["placements"])
        total_base_owned = sum(
            qty for item, qty in db.execute("SELECT item, quantity FROM inventory WHERE xuid=?", (xuid,))
            if item.partition("@")[0] == base_id
        )
        if total_base_owned - 1 < max(placed_base_count, STARTER_FURNITURE.get(base_id, 0)):
            raise Conflict
        base_payout = max(1, price // 4)
        paid_prices = state.get("paid_prices", {})
        if isinstance(paid_prices, dict) and isinstance(paid_prices.get(key), int):
            earned = min(base_payout, max(1, paid_prices[key] // 4))
        else:
            earned = min(base_payout, max(1, CATALOG["prices"][base_id] // 4))
        table, column = "inventory", "item"
    elif kind == "card":
        card_id, _, variant = key.partition("@")
        config = CATALOG["booster"]
        card = next((row for row in config["cards"] if row[0] == card_id), None)
        if not card or variant not in ("", "foil", "fullart") or (variant == "fullart" and not card[3]):
            raise ValueError
        if key.endswith("@"):
            raise ValueError
        price = config["sellGoldByRarity"][card[1]]
        if variant:
            multiplier = "fullArtSellMultiplier" if variant == "fullart" else "foilSellMultiplier"
            price = int(price * config[multiplier] + 0.5)
        earned = price
        decks = [(slot, json.loads(cards)) for slot, cards in db.execute(
            "SELECT slot,cards FROM decks WHERE xuid=?", (xuid,))]
        reserved = max((cards.get(key, 0) for _, cards in decks), default=0)
        table, column = "collection", "card"
    else:
        raise ValueError
    row = db.execute(f"SELECT quantity FROM {table} WHERE xuid=? AND {column}=?", (xuid, key)).fetchone()
    if price <= 0 or not row or row[0] <= reserved:
        raise Conflict
    remaining = row[0] - 1
    if remaining:
        db.execute(f"UPDATE {table} SET quantity=? WHERE xuid=? AND {column}=?", (remaining, xuid, key))
    else:
        db.execute(f"DELETE FROM {table} WHERE xuid=? AND {column}=?", (xuid, key))
    if kind == "card":
        orders = state.get("deckOrders", [])
        for slot, cards in decks:
            if cards.get(key, 0) <= remaining:
                continue
            if remaining:
                cards[key] = remaining
            else:
                del cards[key]
            if slot < len(orders) and orders[slot] is not None:
                seen = 0
                order = []
                for entry in orders[slot]:
                    seen += entry == key
                    if entry != key or seen <= remaining:
                        order.append(entry)
                orders[slot] = order
            db.execute("UPDATE decks SET cards=? WHERE xuid=? AND slot=?", (json.dumps(cards), xuid, slot))
    db.execute("INSERT INTO ledger(xuid, ref, delta, created) VALUES(?,?,?,?)",
               (xuid, "sale:" + request_id, earned, now))


def valid_match_id(match):
    if not isinstance(match, str) or not re.fullmatch(r"[a-f0-9]{32}", match):
        raise ValueError
    return match


def minigame_min_seconds(game):
    override = os.environ.get("PSBOX_MINIGAME_MIN_SECONDS")
    if override is not None and override != "":
        return max(0, int(override))
    return MINIGAME_MIN_SECONDS[game]


def parse_match_duration_payload(payload, required_keys):
    keys = set(payload)
    if not (required_keys <= keys <= (required_keys | {"durationSeconds"})):
        raise ValueError
    if "durationSeconds" not in payload:
        return None
    return integer(payload["durationSeconds"], 1, 86400)


def compute_match_duration(game, started, now, client_seconds=None):
    if started <= 0 or now < started:
        return None
    elapsed = now - started
    floor = min(elapsed, minigame_min_seconds(game))
    raw = elapsed if client_seconds is None else max(floor, min(client_seconds, elapsed))
    return min(raw, MINIGAME_MAX_DURATION_SECONDS)


def record_match_finish(db, xuid, game, started, now, won, reward_gold, client_seconds=None):
    record_event(db, xuid, "win" if won else "loss", now, game)
    duration = compute_match_duration(game, started, now, client_seconds)
    if duration is None:
        return
    win_inc = 1 if won else 0
    gold_inc = max(0, reward_gold)
    db.execute(
        """INSERT INTO admin_activity(
               xuid, game, starts, finishes, wins,
               duration_seconds, min_duration_seconds, max_duration_seconds, reward_gold)
           VALUES(?, ?, 1, 1, ?, ?, ?, ?, ?)
           ON CONFLICT(xuid, game) DO UPDATE SET
               finishes = finishes + 1,
               wins = wins + excluded.wins,
               duration_seconds = duration_seconds + excluded.duration_seconds,
               min_duration_seconds = CASE
                   WHEN min_duration_seconds IS NULL OR excluded.min_duration_seconds < min_duration_seconds
                   THEN excluded.min_duration_seconds ELSE min_duration_seconds END,
               max_duration_seconds = CASE
                   WHEN max_duration_seconds IS NULL OR excluded.max_duration_seconds > max_duration_seconds
                   THEN excluded.max_duration_seconds ELSE max_duration_seconds END,
               reward_gold = reward_gold + excluded.reward_gold""",
        (xuid, game, win_inc, duration, duration, duration, gold_inc),
    )


def cap_minigame_reward(db, xuid, now, reward):
    if reward <= 0:
        return 0
    earned_hour = db.execute(
        """SELECT COALESCE(SUM(delta), 0) FROM ledger
           WHERE xuid=? AND created > 0 AND created >= ?
           AND (ref LIKE 'uno:%' OR ref LIKE 'poker:%' OR ref LIKE 'kart:%' OR ref LIKE 'tcg:%' OR ref LIKE 'tcg_online:%')""",
        (xuid, now - 3600),
    ).fetchone()[0]
    earned_day = minigame_gold_today(db, xuid, now)
    remaining = min(MINIGAME_HOURLY_CAP - earned_hour, MINIGAME_DAILY_CAP - earned_day)
    return max(0, min(reward, remaining))


def replay_uno(seed, moves):
    """Replay four-seat PSBox Cards using UnoEngine's deterministic rules."""
    if not isinstance(moves, list) or not 1 <= len(moves) <= 256:
        raise ValueError
    deck, discard = [], []
    hands = [[] for _ in range(4)]
    for color in range(4):
        deck.append((color, 0, 0))
        numbered = [(color, 0, value) for value in range(1, 10)]
        special = [(color, kind, 0) for kind in range(1, 4)]
        deck.extend((numbered + special) * 2)
    deck.extend([(4, 4, 0), (4, 5, 0)] * 4)

    def shuffle():
        nonlocal seed
        for i in range(len(deck), 1, -1):
            seed ^= (seed << 13) & 0xffffffff
            seed ^= seed >> 17
            seed ^= (seed << 5) & 0xffffffff
            j = seed % i
            deck[i - 1], deck[j] = deck[j], deck[i - 1]

    def draw():
        if not deck and len(discard) > 1:
            deck.extend(discard[:-1])
            del discard[:-1]
            shuffle()
        return deck.pop() if deck else None

    shuffle()
    for _ in range(7):
        for hand in hands:
            hand.append(draw())
    first = next(i for i in reversed(range(len(deck))) if deck[i][1] == 0)
    discard.append(deck.pop(first))
    active = discard[-1][0]
    direction, player, move_index = 1, 0, 0

    def legal(card):
        color, kind, value = card
        _, top_kind, top_value = discard[-1]
        return color in (4, active) or (kind == top_kind and (kind != 0 or value == top_value))

    for _ in range(4096):
        hand = hands[player]
        if player == 0:
            if move_index >= len(moves):
                raise ValueError
            move = moves[move_index]
            move_index += 1
            if not isinstance(move, list) or len(move) != 2:
                raise ValueError
            index = integer(move[0], -1, len(hand) - 1)
            wild_color = integer(move[1], 0, 3)
            if index == -1:
                drawn = draw()
                if drawn is not None:
                    hand.append(drawn)
            elif not legal(hand[index]):
                raise ValueError
        else:
            index = next((i for i, card in enumerate(hand) if card[0] != 4 and legal(card)), -1)
            if index == -1:
                index = next((i for i, card in enumerate(hand) if card[0] == 4), -1)
            if index == -1:
                drawn = draw()
                if drawn is not None:
                    hand.append(drawn)
                    if legal(drawn):
                        index = len(hand) - 1
            counts = Counter(card[0] for card in hand)
            wild_color = max(range(4), key=counts.__getitem__)
        steps = 1
        if index >= 0:
            color, kind, value = hand.pop(index)
            discard.append((color, kind, value))
            active = wild_color if color == 4 else color
            if not hand:
                if move_index != len(moves):
                    raise ValueError
                return player
            if kind == 2:
                direction *= -1
            elif kind in (1, 3, 5):
                steps = 2
                victim = hands[(player + direction) % 4]
                for _ in range({1: 0, 3: 2, 5: 4}[kind]):
                    drawn = draw()
                    if drawn is not None:
                        victim.append(drawn)
        player = (player + direction * steps) % 4
    raise ValueError


def uno_match(db, xuid, now, payload, result):
    if set(payload) == {"start"} and payload["start"] is True:
        db.execute("DELETE FROM uno_matches WHERE xuid=? AND finished=0", (xuid,))
        if _should_run_gc(db, "uno_matches", now):
            db.execute("DELETE FROM uno_matches WHERE expires<=?", (now,))
        match = secrets.token_hex(16)
        seed = secrets.randbelow(0xffffffff) + 1
        db.execute("INSERT INTO uno_matches(xuid, id, seed, expires, finished, started) VALUES(?,?,?,?,0,?)",
                   (xuid, match, seed, now + 3600, now))
        result.update(unoMatch=match, unoSeed=seed)
        return
    client_seconds = parse_match_duration_payload(payload, {"match", "moves"})
    match = valid_match_id(payload["match"])
    row = db.execute("SELECT seed,finished,started FROM uno_matches WHERE xuid=? AND id=? AND expires>?",
                     (xuid, match, now)).fetchone()
    if not row:
        raise Conflict
    ref = "uno:" + match
    if not row[1]:
        if row[2] > 0 and now - row[2] < minigame_min_seconds("uno"):
            raise Conflict
        winner = replay_uno(row[0], payload["moves"])
        reward = cap_minigame_reward(db, xuid, now, UNO_WIN_GOLD if winner == 0 else 0)
        if reward:
            db.execute("INSERT INTO ledger(xuid, ref, delta, created) VALUES(?,?,?,?)",
                       (xuid, ref, reward, now))
        db.execute("UPDATE uno_matches SET finished=1 WHERE xuid=? AND id=?", (xuid, match))
        record_match_finish(db, xuid, "uno", row[2], now, winner == 0, reward, client_seconds)
    reward = db.execute("SELECT delta FROM ledger WHERE xuid=? AND ref=?", (xuid, ref)).fetchone()
    result["unoReward"] = reward[0] if reward else 0


def build_poker_lines(seed, moves):
    if not isinstance(moves, list) or not 1 <= len(moves) <= 2048:
        raise ValueError
    lines = [f"poker {seed} {len(moves)}"]
    for move in moves:
        if not isinstance(move, list) or len(move) != 2:
            raise ValueError
        action = integer(move[0], -1, 5)
        amount = integer(move[1], 0, 4000)
        lines.append(f"{action} {amount}")
    return lines


def verify_poker_replay(seed, moves):
    return run_native_replay(build_poker_lines(seed, moves), (0, POKER_WIN_GOLD))


def build_kart_lines(seed, difficulty, data):
    if not isinstance(data, str):
        raise ValueError
    mode = {"v2:": "kart2", "v3:": "kart3", "v4:": "kart4", "v5:": "kart5", "v6:": "kart6", "v7:": "kart7"}.get(data[:3], "kart")
    if mode != "kart":
        data = data[3:]
    max_runs = 24000 if mode in ("kart5", "kart6", "kart7") else 16000
    if len(data) % 12 or not 12 <= len(data) <= max_runs * 12:
        raise ValueError
    raw = bytes.fromhex(data)
    if len(raw) * 2 != len(data):
        raise ValueError
    lines = [f"{mode} {seed} {len(raw) // 6} {difficulty}"]
    for offset in range(0, len(raw), 6):
        micros, steering, flags, repeats = struct.unpack_from(">HbBH", raw, offset)
        lines.append(f"{micros - 1} {steering} {flags} {repeats}")
    return lines


def _tcg_next_rng(state):
    x = state & 0xFFFFFFFF
    if x == 0:
        x = 0x54434731
    x = (x ^ ((x << 13) & 0xFFFFFFFF)) & 0xFFFFFFFF
    x = (x ^ (x >> 17)) & 0xFFFFFFFF
    x = (x ^ ((x << 5) & 0xFFFFFFFF)) & 0xFFFFFFFF
    return x


def opponent_from_seed(tier, seed):
    t = max(0, min(len(TCG_REWARDS_BY_TIER) - 1, int(tier)))
    raw_seed = int(seed) & 0xFFFFFFFF
    eff_seed = raw_seed if raw_seed != 0 else 0x5443474F
    s = (eff_seed ^ (((t + 1) * 0x9E3779B9) & 0xFFFFFFFF)) & 0xFFFFFFFF
    s = _tcg_next_rng(s)
    s = _tcg_next_rng(s)
    s = _tcg_next_rng(s)
    return t * TCG_OPPONENTS_PER_TIER + (s % TCG_OPPONENTS_PER_TIER)


def build_tcg_lines(seed, tier, deck_json, moves, opponent=None, *, legacy=False):
    if not isinstance(moves, list) or not 1 <= len(moves) <= 4096:
        raise ValueError
    if legacy:
        header = f"tcg {seed} {len(moves)} {tier}"
    else:
        seeded_opp = opponent_from_seed(tier, seed) if opponent is None or opponent < 0 else int(opponent)
        header = f"tcg2 {seed} {len(moves)} {tier} {seeded_opp}"
    lines = [header, " ".join(json.loads(deck_json))]
    for move in moves:
        if not isinstance(move, list) or len(move) not in (3, 4):
            raise ValueError
        action = integer(move[0], 0, 13)
        first = integer(move[1], -1, 30)
        second = integer(move[2], -1, 30)
        if len(move) == 4:
            third = integer(move[3], -3, 1023)
            lines.append(f"{action} {first} {second} {third}")
        else:
            lines.append(f"{action} {first} {second}")
    return lines


def run_native_replay(lines, rewards, *, timeout=2):
    source = os.environ["PSBOX_LOFT_REPLAY_BINARY"]
    if not REPLAY_SEMAPHORE.acquire(timeout=10):
        raise OSError("Minigame verifier busy")
    try:
        if os.access(source, os.X_OK):
            reply = subprocess.run(
                [source], input="\n".join(lines) + "\n",
                text=True, capture_output=True, timeout=timeout, check=False)
        else:
            with tempfile.TemporaryDirectory(prefix="loft-replay-") as directory:
                binary = Path(directory) / "replay"
                shutil.copyfile(source, binary)
                binary.chmod(0o500)
                reply = subprocess.run(
                    [binary], input="\n".join(lines) + "\n",
                    text=True, capture_output=True, timeout=timeout, check=False)
    except subprocess.TimeoutExpired as error:
        raise OSError("Minigame verification timed out") from error
    finally:
        REPLAY_SEMAPHORE.release()
    if reply.returncode != 0 or reply.stdout.strip() not in tuple(map(str, rewards)):
        raise ValueError
    return int(reply.stdout)


def replay_rewards_available():
    binary = os.environ.get("PSBOX_LOFT_REPLAY_BINARY", "")
    return os.path.isfile(binary) and os.access(binary, os.R_OK)


def prepare_native_settlement(db, game, xuid, now, payload):
    required = {"match", "replay"} if game == "kart" else {"match", "moves"}
    parse_match_duration_payload(payload, required)
    match = valid_match_id(payload["match"])
    if game == "poker":
        row = db.execute("SELECT seed,finished,started FROM poker_matches WHERE xuid=? AND id=? AND expires>?",
                         (xuid, match, now)).fetchone()
        if not row:
            raise Conflict
        seed, finished, started = row
        if finished:
            return match, None
        if started > 0 and now - started < minigame_min_seconds("poker"):
            raise Conflict
        return match, run_native_replay(build_poker_lines(seed, payload["moves"]), (0, POKER_WIN_GOLD))
    if game == "kart":
        row = db.execute(
            "SELECT seed,difficulty,finished,started FROM kart_matches WHERE xuid=? AND id=? AND expires>?",
            (xuid, match, now)).fetchone()
        if not row:
            raise Conflict
        seed, difficulty, finished, started = row
        if finished:
            return match, None
        if started > 0 and now - started < minigame_min_seconds("kart"):
            raise Conflict
        return match, run_native_replay(
            build_kart_lines(seed, difficulty, payload["replay"]),
            KART_REWARDS_BY_DIFFICULTY[difficulty], timeout=6)
    if game == "tcg":
        row = db.execute(
            "SELECT seed,tier,opponent,deck,finished,started FROM tcg_matches WHERE xuid=? AND id=? AND expires>?",
            (xuid, match, now)).fetchone()
        if not row:
            raise Conflict
        seed, tier, _stored_opponent, deck_json, finished, started = row
        if finished:
            return match, None
        if started > 0 and now - started < minigame_min_seconds("tcg"):
            raise Conflict
        opponent = opponent_from_seed(tier, seed)
        allowed_rewards = (0, TCG_REWARDS_BY_TIER[tier])
        try:
            reward = run_native_replay(
                build_tcg_lines(seed, tier, deck_json, payload["moves"], opponent),
                allowed_rewards,
            )
        except ValueError:
            if tier >= 3:
                raise
            reward = run_native_replay(
                build_tcg_lines(seed, tier, deck_json, payload["moves"], legacy=True),
                allowed_rewards,
            )
        return match, reward
    raise ValueError


def finish_native_settlement(db, game, xuid, now, pre_now, match, computed_reward, result, client_seconds=None):
    table = f"{game}_matches"
    cur = db.execute(f"SELECT finished,started FROM {table} WHERE xuid=? AND id=? AND expires>?",
                     (xuid, match, pre_now)).fetchone()
    if not cur:
        raise Conflict
    ref = f"{game}:{match}"
    if not cur[0]:
        if cur[1] > 0 and now - cur[1] < minigame_min_seconds(game):
            raise Conflict
        raw_reward = computed_reward or 0
        reward = cap_minigame_reward(db, xuid, now, raw_reward)
        if reward:
            db.execute("INSERT INTO ledger(xuid, ref, delta, created) VALUES(?,?,?,?)",
                       (xuid, ref, reward, now))
        db.execute(f"UPDATE {table} SET finished=1 WHERE xuid=? AND id=?", (xuid, match))
        record_match_finish(db, xuid, game, cur[1], now, raw_reward > 0, reward, client_seconds)
    saved = db.execute("SELECT delta FROM ledger WHERE xuid=? AND ref=?", (xuid, ref)).fetchone()
    result[f"{game}Reward"] = saved[0] if saved else 0


def poker_match(db, xuid, now, payload, result):
    if not replay_rewards_available():
        raise LookupError
    if set(payload) == {"start"} and payload["start"] is True:
        db.execute("DELETE FROM poker_matches WHERE xuid=? AND finished=0", (xuid,))
        if _should_run_gc(db, "poker_matches", now):
            db.execute("DELETE FROM poker_matches WHERE expires<=?", (now,))
        match = secrets.token_hex(16)
        seed = secrets.randbelow(0xffffffff) + 1
        db.execute("INSERT INTO poker_matches(xuid, id, seed, expires, finished, started) VALUES(?,?,?,?,0,?)",
                   (xuid, match, seed, now + 7200, now))
        result.update(pokerMatch=match, pokerSeed=seed)
        return
    client_seconds = parse_match_duration_payload(payload, {"match", "moves"})
    match, reward = prepare_native_settlement(db, "poker", xuid, now, payload)
    finish_native_settlement(db, "poker", xuid, now, now, match, reward, result, client_seconds)


def kart_match(db, xuid, now, payload, result):
    if not replay_rewards_available():
        raise LookupError
    if set(payload) == {"difficulty"}:
        difficulty = integer(payload["difficulty"], 0, 2)
        db.execute("DELETE FROM kart_matches WHERE xuid=? AND finished=0", (xuid,))
        if _should_run_gc(db, "kart_matches", now):
            db.execute("DELETE FROM kart_matches WHERE expires<=?", (now,))
        match = secrets.token_hex(16)
        seed = secrets.randbelow(0xffffffff) + 1
        db.execute(
            "INSERT INTO kart_matches(xuid, id, seed, difficulty, expires, finished, started) VALUES(?,?,?,?,?,0,?)",
            (xuid, match, seed, difficulty, now + 7200, now))
        result.update(kartMatch=match, kartSeed=seed)
        return
    client_seconds = parse_match_duration_payload(payload, {"match", "replay"})
    match, reward = prepare_native_settlement(db, "kart", xuid, now, payload)
    finish_native_settlement(db, "kart", xuid, now, now, match, reward, result, client_seconds)


def tcg_match(db, xuid, now, payload, result):
    if not replay_rewards_available():
        raise LookupError
    if set(payload) in ({"tier", "deck"}, {"tier", "opponent", "deck"}):
        tier = integer(payload["tier"], 0, len(TCG_REWARDS_BY_TIER) - 1)
        deck = payload["deck"]
        if not isinstance(deck, list) or len(deck) != 30 or any(
                not isinstance(key, str) or not re.fullmatch(r"s01_[0-9]{3}(?:@foil|@fullart)?", key)
                for key in deck):
            raise ValueError
        state = json.loads(db.execute("SELECT state FROM room_edits WHERE xuid=?", (xuid,)).fetchone()[0])
        active = db.execute("SELECT cards FROM decks WHERE xuid=? AND slot=?",
                            (xuid, state.get("activeDeck", 0))).fetchone()
        collection = dict(db.execute("SELECT card,quantity FROM collection WHERE xuid=?", (xuid,)))
        if not active or Counter(deck) != json.loads(active[0]) or any(
                count > collection.get(card, 0) for card, count in Counter(deck).items()):
            raise Conflict
        serialized = json.dumps(deck)
        db.execute("DELETE FROM tcg_matches WHERE xuid=? AND finished=0", (xuid,))
        if _should_run_gc(db, "tcg_matches", now):
            db.execute("DELETE FROM tcg_matches WHERE expires<=?", (now,))
        match = secrets.token_hex(16)
        seed = secrets.randbelow(0xffffffff) + 1
        # Ranked Gold matches NEVER allow client-chosen opponents: always derive deterministically from (tier, seed).
        opponent = opponent_from_seed(tier, seed)
        db.execute(
            "INSERT INTO tcg_matches(xuid, id, seed, tier, opponent, deck, expires, finished, started) VALUES(?,?,?,?,?,?,?,0,?)",
            (xuid, match, seed, tier, opponent, serialized, now + 7200, now))
        result.update(tcgMatch=match, tcgSeed=seed, tcgOpponent=opponent)
        return
    client_seconds = parse_match_duration_payload(payload, {"match", "moves"})
    match, reward = prepare_native_settlement(db, "tcg", xuid, now, payload)
    finish_native_settlement(db, "tcg", xuid, now, now, match, reward, result, client_seconds)


_TCG_ONLINE_MATCH_COLS = (
    "id", "mode", "room_code", "seed",
    "p0_xuid", "p0_gamertag", "p0_deck",
    "p1_xuid", "p1_gamertag", "p1_deck",
    "status", "actions", "expected_actor", "turns_played",
    "winner_seat", "finish_reason",
    "p0_settled", "p1_settled", "p0_reward", "p1_reward",
    "created_at", "started_at", "last_action_at", "finished_at",
    "in_trap_prompt", "turn_stage", "turn_budget_sec", "turn_actions_taken",
    "p0_bank_sec", "p1_bank_sec", "p0_timeouts", "p1_timeouts",
    "p0_mute_traps", "p1_mute_traps", "p0_last_poll_at", "p1_last_poll_at",
    "p0_ready", "p1_ready", "ready_deadline",
    "p0_init_hand", "p1_init_hand",
    "p0_rematch", "p1_rematch", "rematch_match_id",
)


def _get_tcg_pvp_replay_binary():
    global _CACHED_PVP_REPLAY_BIN
    env_bin = os.environ.get("PSBOX_LOFT_REPLAY_BINARY", "")
    if env_bin and os.path.isfile(env_bin) and os.access(env_bin, os.R_OK):
        return env_bin
    with _PVP_REPLAY_LOCK:
        if _CACHED_PVP_REPLAY_BIN and os.path.isfile(_CACHED_PVP_REPLAY_BIN) and os.access(_CACHED_PVP_REPLAY_BIN, os.X_OK):
            return _CACHED_PVP_REPLAY_BIN
        build_script = Path(__file__).with_name("truenas") / "build-replay.sh"
        if not build_script.is_file():
            raise OSError("PvP replay verifier unavailable")
        target = Path(tempfile.gettempdir()) / f"psbox-loft-pvp-replay-{os.getuid()}-{os.getpid()}"
        built = subprocess.run(
            ["bash", str(build_script), str(target)],
            capture_output=True, text=True, timeout=90, check=False,
        )
        if built.returncode != 0 or not target.is_file():
            raise OSError(f"Failed to build PvP replay verifier: {built.stderr[:200]}")
        _CACHED_PVP_REPLAY_BIN = str(target)
        return _CACHED_PVP_REPLAY_BIN


def _run_tcg_pvp_verifier(seed, p0_deck, p1_deck, actions, p0_mute_traps=0, p1_mute_traps=0):
    source = _get_tcg_pvp_replay_binary()
    lines = [
        f"tcg_pvp {int(seed)} {len(actions)} {1 if p0_mute_traps else 0} {1 if p1_mute_traps else 0}",
        " ".join(p0_deck),
        " ".join(p1_deck),
    ]
    for act in actions:
        kind = act["kind"]
        actor = int(act["actor"])
        a = int(act.get("a", -1))
        b = int(act.get("b", -1))
        c = int(act.get("c", -1))
        ot = int(act["opensTrap"]) if "opensTrap" in act else -1
        lines.append(f"{kind} {actor} {a} {b} {c} {ot}")
    payload = "\n".join(lines) + "\n"
    if not REPLAY_SEMAPHORE.acquire(timeout=10):
        raise OSError("PvP verifier busy")
    try:
        if os.access(source, os.X_OK):
            reply = subprocess.run(
                [source], input=payload, text=True, capture_output=True, timeout=3, check=False,
            )
        else:
            with tempfile.TemporaryDirectory(prefix="loft-pvp-replay-") as directory:
                binary = Path(directory) / "replay"
                shutil.copyfile(source, binary)
                binary.chmod(0o500)
                reply = subprocess.run(
                    [binary], input=payload, text=True, capture_output=True, timeout=3, check=False,
                )
    except subprocess.TimeoutExpired as error:
        raise OSError("PvP verification timed out") from error
    finally:
        REPLAY_SEMAPHORE.release()
    if reply.returncode != 0:
        raise ValueError("invalid_pvp_action")
    return json.loads(reply.stdout)


@dataclass(frozen=True)
class OnlineClockPolicy:
    """Reusable 4-layer anti-roping clock configuration for any turn-based Loft mode or minigame."""
    base_turn_sec: int = TCG_ONLINE_TURN_BASE_SEC
    opening_idle_sec: int = TCG_ONLINE_OPENING_IDLE_SEC
    opening_max_round: int = 1
    rope_escalated_sec: int = TCG_ONLINE_ROPE_ESCALATED_SEC
    action_bonus_sec: int = TCG_ONLINE_ACTION_BONUS_SEC
    match_bank_sec: int = TCG_ONLINE_MATCH_BANK_SEC
    reaction_window_sec: int = TCG_ONLINE_TRAP_WINDOW_SEC
    reconnect_warn_sec: int = TCG_ONLINE_RECONNECT_WARN_SEC
    disconnect_timeout_sec: int = TCG_ONLINE_DISCONNECT_TIMEOUT_SEC
    max_inactive_timeouts: int = 2


class OnlineClockEngine:
    """Game-agnostic hybrid Chess Clock + Rope Escalation + Silent-Disconnect calculator."""

    @staticmethod
    def initial_budget(policy: OnlineClockPolicy, round_number: int, consecutive_timeouts: int) -> int:
        if int(consecutive_timeouts) >= 1:
            return policy.rope_escalated_sec
        if int(round_number) <= policy.opening_max_round:
            return policy.opening_idle_sec
        return policy.base_turn_sec

    @staticmethod
    def visible_remaining(policy: OnlineClockPolicy, *, elapsed: int, budget: int, bank: int,
                          actions_taken: int, in_reaction: bool):
        if in_reaction:
            return max(0, policy.reaction_window_sec - max(0, elapsed)), False, bank
        if elapsed <= budget:
            return budget - max(0, elapsed), False, bank
        if actions_taken > 0:
            rem_bank = max(0, bank - (elapsed - budget))
            return rem_bank, True, rem_bank
        return 0, False, bank

    @staticmethod
    def apply_turn_action(policy: OnlineClockPolicy, *, elapsed: int, cur_budget: int, my_bank: int,
                          my_timeouts: int, next_opp_timeouts: int, round_before: int,
                          round_after: int, actions_taken: int, is_turn_end: bool, is_zero_bonus_step: bool):
        if elapsed <= cur_budget:
            rem_budget = cur_budget - elapsed
        else:
            rem_budget = 0
            my_bank = max(0, my_bank - (elapsed - cur_budget))
        if is_turn_end:
            if actions_taken > 0:
                my_timeouts = 0
            next_budget = OnlineClockEngine.initial_budget(policy, round_after, next_opp_timeouts)
            return next_budget, my_bank, my_timeouts, 0
        if is_zero_bonus_step:
            return rem_budget, my_bank, my_timeouts, actions_taken
        actions_taken += 1
        my_timeouts = 0
        unlock = (policy.base_turn_sec - policy.opening_idle_sec) if (
            int(round_before) <= policy.opening_max_round and actions_taken == 1 and cur_budget <= policy.opening_idle_sec
        ) else 0
        new_budget = min(policy.base_turn_sec, rem_budget + unlock + policy.action_bonus_sec)
        return new_budget, my_bank, my_timeouts, actions_taken


class OnlineRoomPinService:
    """Shared 4-digit controller PIN (+ 6-char Loft room code compatibility) allocator."""

    @staticmethod
    def normalize_and_validate(raw_code) -> str:
        if not isinstance(raw_code, str):
            raise ValueError
        code = raw_code.strip().upper()
        if not (re.fullmatch(r"[0-9]{4}", code) or re.fullmatch(r"[A-Z0-9]{6}", code)):
            raise ValueError
        return code

    @staticmethod
    def allocate_pin(is_taken_fn, *, attempts: int = 32) -> str:
        for _ in range(attempts):
            cand = f"{secrets.randbelow(10000):04d}"
            if not is_taken_fn(cand):
                return cand
        raise Conflict


ONLINE_CLOCK_POLICIES = {
    "casual": OnlineClockPolicy(),
    "room": OnlineClockPolicy(),
    "ranked": OnlineClockPolicy(opening_idle_sec=25, match_bank_sec=120, reaction_window_sec=12),
    "uno": OnlineClockPolicy(base_turn_sec=25, opening_idle_sec=20, rope_escalated_sec=10, action_bonus_sec=3, match_bank_sec=60, reaction_window_sec=10),
    "poker": OnlineClockPolicy(base_turn_sec=25, opening_idle_sec=20, rope_escalated_sec=10, action_bonus_sec=0, match_bank_sec=60, reaction_window_sec=10),
}


def _clock_policy_for_mode(mode: str) -> OnlineClockPolicy:
    return ONLINE_CLOCK_POLICIES.get(mode, ONLINE_CLOCK_POLICIES["casual"])


def _initial_turn_budget_for_seat(turns_played, consecutive_timeouts, mode="casual"):
    return OnlineClockEngine.initial_budget(_clock_policy_for_seat_mode(mode), turns_played, consecutive_timeouts)


def _clock_policy_for_seat_mode(mode):
    return ONLINE_CLOCK_POLICIES.get(mode or "casual", ONLINE_CLOCK_POLICIES["casual"])


def _fetch_tcg_online_match(db, match_id):
    cols = ", ".join(_TCG_ONLINE_MATCH_COLS)
    row = db.execute(f"SELECT {cols} FROM tcg_online_matches WHERE id=?", (match_id,)).fetchone()
    return dict(zip(_TCG_ONLINE_MATCH_COLS, row)) if row else None


def _validate_tcg_online_deck(db, xuid, raw_deck):
    room_row = db.execute("SELECT state FROM room_edits WHERE xuid=?", (xuid,)).fetchone()
    room_state = json.loads(room_row[0]) if room_row and room_row[0] else {}
    if raw_deck is None:
        active_slot = room_state.get("activeDeck", 0)
        deck_orders = room_state.get("deckOrders") or []
        if isinstance(active_slot, int) and 0 <= active_slot < len(deck_orders):
            candidate = deck_orders[active_slot]
            if isinstance(candidate, list) and len(candidate) == 30:
                raw_deck = candidate
        if raw_deck is None:
            drow = db.execute("SELECT cards FROM decks WHERE xuid=? AND slot=?",
                              (xuid, active_slot if isinstance(active_slot, int) else 0)).fetchone()
            if drow:
                dcards = json.loads(drow[0])
                if isinstance(dcards, dict) and sum(dcards.values()) == 30:
                    raw_deck = [cid for cid, cnt in sorted(dcards.items()) for _ in range(cnt)]
        if raw_deck is None:
            raw_deck = [cid for cid, cnt in sorted(CATALOG["starter_deck"].items()) for _ in range(cnt)]
    if not isinstance(raw_deck, list) or len(raw_deck) != 30:
        raise ValueError
    base_counts = Counter()
    exact_counts = Counter()
    for key in raw_deck:
        if not isinstance(key, str) or not re.fullmatch(r"s01_[0-9]{3}(?:@foil|@fullart)?", key):
            raise ValueError
        base_id, _, variant = key.partition("@")
        meta = TCG_CARD_META.get(base_id)
        if meta is None:
            raise ValueError
        is_energy, has_fullart = meta
        if variant == "fullart" and not has_fullart:
            raise ValueError
        base_counts[base_id] += 1
        if not is_energy and base_counts[base_id] > 3:
            raise ValueError
        exact_counts[key] += 1
    if exact_counts == Counter(CATALOG["starter_deck"]):
        return list(raw_deck)
    owned = Counter(dict(db.execute("SELECT card,quantity FROM collection WHERE xuid=?", (xuid,))))
    state_coll = room_state.get("collection")
    if isinstance(state_coll, dict):
        for k, v in state_coll.items():
            if isinstance(k, str) and isinstance(v, int) and v > 0:
                owned[k] = max(owned.get(k, 0), v)
    for k, v in CATALOG["starter_deck"].items():
        owned[k] = max(owned.get(k, 0), int(v))
    for card_key, needed in exact_counts.items():
        if needed > owned.get(card_key, 0):
            raise Conflict
    return list(raw_deck)


def _record_tcg_online_start(db, xuid, match_id, now):
    db.execute(
        """INSERT INTO admin_presence(xuid,activity,activity_since,match_id,stream_game)
           VALUES(?,'tcg',?,?,NULL)
           ON CONFLICT(xuid) DO UPDATE SET
               activity='tcg', activity_since=excluded.activity_since,
               match_id=excluded.match_id, stream_game=NULL""",
        (xuid, now, match_id),
    )
    db.execute(
        """INSERT INTO admin_activity(xuid,game,starts) VALUES(?,'tcg',1)
           ON CONFLICT(xuid,game) DO UPDATE SET starts=starts+1""",
        (xuid,),
    )


def _append_verified_pvp_action(actions, seed, p0_deck, p1_deck, candidate, p0_mute=0, p1_mute=0):
    seq = len(actions)
    cand = {
        "seq": seq,
        "kind": candidate["kind"],
        "actor": int(candidate["actor"]),
        "a": int(candidate.get("a", -1)),
        "b": int(candidate.get("b", -1)),
        "c": int(candidate.get("c", -1)),
    }
    vstate = _run_tcg_pvp_verifier(seed, p0_deck, p1_deck, actions + [cand], p0_mute, p1_mute)
    cand["opensTrap"] = int(vstate.get("lastOpensTrap", 0))
    if vstate.get("lastCard"):
        cand["card"] = vstate["lastCard"]
    if cand["kind"] == "trap_set":
        cand["spentFreeMask"] = int(vstate.get("lastSpentFreeMask", 0))
    if vstate.get("lastDraws"):
        cand["draws"] = vstate["lastDraws"]
    actions.append(cand)
    return vstate


def _expire_tcg_online_match_if_needed(db, mrow, now, *, caller_seat=None, prev_caller_poll_at=0):
    if not mrow:
        return mrow
    if mrow["status"] == "ready_check":
        if mrow["ready_deadline"] > 0 and now >= mrow["ready_deadline"] and not (mrow["p0_ready"] and mrow["p1_ready"]):
            db.execute(
                """UPDATE tcg_online_matches
                   SET status='cancelled', finish_reason='ready_timeout', finished_at=?
                   WHERE id=? AND status='ready_check'""",
                (now, mrow["id"]),
            )
            if mrow["p0_ready"] and not mrow["p1_ready"]:
                db.execute(
                    """INSERT INTO tcg_online_queue(xuid, gamertag, mode, deck, created_at, updated_at, matched_id, want_ready_check)
                       VALUES(?, ?, 'casual', ?, ?, ?, NULL, 1)
                       ON CONFLICT(xuid) DO UPDATE SET matched_id=NULL, updated_at=excluded.updated_at""",
                    (mrow["p0_xuid"], mrow["p0_gamertag"], mrow["p0_deck"], mrow["created_at"], now),
                )
                db.execute("DELETE FROM tcg_online_queue WHERE xuid=?", (mrow["p1_xuid"],))
            elif mrow["p1_ready"] and not mrow["p0_ready"]:
                db.execute(
                    """INSERT INTO tcg_online_queue(xuid, gamertag, mode, deck, created_at, updated_at, matched_id, want_ready_check)
                       VALUES(?, ?, 'casual', ?, ?, ?, NULL, 1)
                       ON CONFLICT(xuid) DO UPDATE SET matched_id=NULL, updated_at=excluded.updated_at""",
                    (mrow["p1_xuid"], mrow["p1_gamertag"], mrow["p1_deck"], mrow["created_at"], now),
                )
                db.execute("DELETE FROM tcg_online_queue WHERE xuid=?", (mrow["p0_xuid"],))
            return _fetch_tcg_online_match(db, mrow["id"])
        return mrow

    if mrow["status"] != "active":
        return mrow

    # 1. Silent disconnect heartbeat check (20s without poll while opponent is actively polling)
    if caller_seat in (0, 1):
        opp_seat = 1 - caller_seat
        opp_poll = int(mrow["p0_last_poll_at" if opp_seat == 0 else "p1_last_poll_at"] or mrow["started_at"] or mrow["last_action_at"])
        caller_prev_gap = max(0, now - int(prev_caller_poll_at or now))
        opp_idle = max(0, now - opp_poll)
        if opp_idle >= TCG_ONLINE_DISCONNECT_TIMEOUT_SEC and caller_prev_gap <= 15:
            db.execute(
                """UPDATE tcg_online_matches
                   SET status='finished', winner_seat=?, finish_reason='disconnect', finished_at=?
                   WHERE id=? AND status='active'""",
                (caller_seat, now, mrow["id"]),
            )
            return _fetch_tcg_online_match(db, mrow["id"])

    elapsed = max(0, now - int(mrow["last_action_at"]))

    # 2. Fast 15s Trap Reaction Window: auto-keep trap saved instead of stalling!
    if int(mrow["in_trap_prompt"]) == 1:
        if elapsed >= TCG_ONLINE_TRAP_WINDOW_SEC:
            actions = json.loads(mrow["actions"]) if mrow["actions"] else []
            p0_deck = json.loads(mrow["p0_deck"])
            p1_deck = json.loads(mrow["p1_deck"])
            try:
                vstate = _append_verified_pvp_action(
                    actions, mrow["seed"], p0_deck, p1_deck,
                    {"kind": "trap_resp", "actor": int(mrow["expected_actor"]), "a": 0, "b": -1, "c": -1},
                    mrow["p0_mute_traps"], mrow["p1_mute_traps"],
                )
                new_status = "finished" if vstate["gameOver"] else "active"
                win_seat = int(vstate["winnerSeat"]) if vstate["gameOver"] else -1
                fin_reason = "ko" if vstate["gameOver"] else None
                fin_at = now if vstate["gameOver"] else 0
                db.execute(
                    """UPDATE tcg_online_matches
                       SET actions=?, expected_actor=?, in_trap_prompt=?, turn_stage=?, turns_played=?,
                           status=?, winner_seat=?, finish_reason=?, last_action_at=?, finished_at=?
                       WHERE id=? AND status='active'""",
                    (json.dumps(actions), int(vstate["expectedActor"]), 1 if vstate["inTrapPrompt"] else 0,
                     int(vstate["stage"]), int(vstate["turnsPlayed"]),
                     new_status, win_seat, fin_reason, now, fin_at, mrow["id"]),
                )
                return _fetch_tcg_online_match(db, mrow["id"])
            except ValueError:
                pass
        return mrow

    # 3. Turn Clock + Chess Clock Reserve (150s) + Consecutive AFK Rope Escalation
    actor = int(mrow["expected_actor"])
    budget = int(mrow["turn_budget_sec"] or TCG_ONLINE_TURN_BASE_SEC)
    actions_taken = int(mrow["turn_actions_taken"] or 0)
    bank_col = "p0_bank_sec" if actor == 0 else "p1_bank_sec"
    to_col = "p0_timeouts" if actor == 0 else "p1_timeouts"
    bank = int(mrow[bank_col])
    deadline = budget if actions_taken == 0 else (budget + bank)

    if elapsed < deadline:
        return mrow

    new_timeouts = int(mrow[to_col]) + 1
    new_bank = bank if actions_taken == 0 else 0
    # Direct forfeit on 2nd inactive timeout OR dead silence >= base + escalated rope (60s+)
    if new_timeouts >= 2 or elapsed >= (TCG_ONLINE_TURN_BASE_SEC + TCG_ONLINE_ROPE_ESCALATED_SEC):
        winner_seat = 1 - actor
        db.execute(
            f"""UPDATE tcg_online_matches
                SET status='finished', winner_seat=?, finish_reason='timeout', finished_at=?,
                    {bank_col}=?, {to_col}=?
                WHERE id=? AND status='active'""",
            (winner_seat, now, new_bank, new_timeouts, mrow["id"]),
        )
        return _fetch_tcg_online_match(db, mrow["id"])

    # 1st timeout: auto-advance stages & end turn, escalating next turn of `actor` to 15s rope!
    actions = json.loads(mrow["actions"]) if mrow["actions"] else []
    p0_deck = json.loads(mrow["p0_deck"])
    p1_deck = json.loads(mrow["p1_deck"])
    cur_stage = int(mrow["turn_stage"] or 0)
    try:
        vstate = None
        while cur_stage < 2:
            vstate = _append_verified_pvp_action(
                actions, mrow["seed"], p0_deck, p1_deck,
                {"kind": "advance_stage", "actor": actor, "a": -1, "b": -1, "c": -1},
                mrow["p0_mute_traps"], mrow["p1_mute_traps"],
            )
            cur_stage = int(vstate["stage"])
        vstate = _append_verified_pvp_action(
            actions, mrow["seed"], p0_deck, p1_deck,
            {"kind": "end_turn", "actor": actor, "a": -1, "b": -1, "c": -1},
            mrow["p0_mute_traps"], mrow["p1_mute_traps"],
        )
        if vstate["gameOver"]:
            db.execute(
                f"""UPDATE tcg_online_matches
                    SET actions=?, status='finished', winner_seat=?, finish_reason='ko',
                        turns_played=?, last_action_at=?, finished_at=?, {bank_col}=?, {to_col}=?
                    WHERE id=? AND status='active'""",
                (json.dumps(actions), int(vstate["winnerSeat"]), int(vstate["turnsPlayed"]),
                 now, now, new_bank, new_timeouts, mrow["id"]),
            )
        else:
            next_actor = int(vstate["expectedActor"])
            next_to = int(mrow["p0_timeouts" if next_actor == 0 else "p1_timeouts"])
            next_budget = _initial_turn_budget_for_seat(vstate["turnsPlayed"], next_to)
            db.execute(
                f"""UPDATE tcg_online_matches
                    SET actions=?, expected_actor=?, in_trap_prompt=0, turn_stage=0,
                        turns_played=?, turn_budget_sec=?, turn_actions_taken=0,
                        last_action_at=?, {bank_col}=?, {to_col}=?
                    WHERE id=? AND status='active'""",
                (json.dumps(actions), next_actor, int(vstate["turnsPlayed"]),
                 next_budget, now, new_bank, new_timeouts, mrow["id"]),
            )
        return _fetch_tcg_online_match(db, mrow["id"])
    except ValueError:
        winner_seat = 1 - actor
        db.execute(
            """UPDATE tcg_online_matches
               SET status='finished', winner_seat=?, finish_reason='timeout', finished_at=?
               WHERE id=? AND status='active'""",
            (winner_seat, now, mrow["id"]),
        )
        return _fetch_tcg_online_match(db, mrow["id"])


def _tcg_online_seat(mrow, xuid):
    if mrow["p0_xuid"] == xuid:
        return 0
    if mrow["p1_xuid"] == xuid:
        return 1
    raise PermissionError


def _redact_action_for_seat(act, seat):
    out = {
        "seq": act["seq"],
        "kind": act["kind"],
        "actor": act["actor"],
        "a": act.get("a", -1),
        "b": act.get("b", -1),
        "c": act.get("c", -1),
        "opensTrap": int(act.get("opensTrap", 0)),
    }
    kind = act["kind"]
    card = act.get("card", "")
    if card:
        if kind == "trap_set" and act["actor"] != seat:
            out["card"] = "__hidden__"
            out["spentFreeMask"] = int(act.get("spentFreeMask", 0))
        else:
            out["card"] = card
    elif kind == "trap_set" and act["actor"] != seat:
        out["card"] = "__hidden__"
        out["spentFreeMask"] = int(act.get("spentFreeMask", 0))
    raw_draws = act.get("draws")
    if raw_draws:
        redacted_draws = []
        for dr in raw_draws:
            p = int(dr["p"])
            milled = bool(dr.get("milled", False))
            redacted_draws.append({
                "p": p,
                "card": dr["card"] if (p == seat or milled) else "__hidden__",
                "milled": milled,
            })
        out["draws"] = redacted_draws
    return out


def _tcg_online_live_counts(db, now):
    online_cnt = db.execute(
        """SELECT COUNT(DISTINCT xuid) FROM (
               SELECT xuid FROM admin_presence WHERE last_seen >= ?
               UNION
               SELECT xuid FROM tcg_online_queue WHERE updated_at >= ?
           )""",
        (now - 120, now - TCG_ONLINE_QUEUE_WINDOW_SEC),
    ).fetchone()[0]
    queue_cnt = db.execute(
        "SELECT COUNT(*) FROM tcg_online_queue WHERE matched_id IS NULL AND updated_at >= ?",
        (now - TCG_ONLINE_QUEUE_WINDOW_SEC,),
    ).fetchone()[0]
    return int(online_cnt), int(queue_cnt)


def _tcg_online_match_payload(mrow, xuid, now, *, after_seq=0, db=None):
    seat = _tcg_online_seat(mrow, xuid)
    all_actions = json.loads(mrow["actions"]) if mrow["actions"] else []
    elapsed = max(0, now - int(mrow["last_action_at"]))
    p0_bank = int(mrow["p0_bank_sec"])
    p1_bank = int(mrow["p1_bank_sec"])
    turn_rem = 0
    using_bank = False
    policy = _clock_policy_for_mode(mrow["mode"])
    if mrow["status"] == "active":
        actor = int(mrow["expected_actor"])
        budget = int(mrow["turn_budget_sec"] or policy.base_turn_sec)
        act_taken = int(mrow["turn_actions_taken"] or 0)
        in_trap = int(mrow["in_trap_prompt"]) == 1
        actor_bank = p0_bank if actor == 0 else p1_bank
        turn_rem, using_bank, new_actor_bank = OnlineClockEngine.visible_remaining(
            policy, elapsed=elapsed, budget=budget, bank=actor_bank,
            actions_taken=act_taken, in_reaction=in_trap,
        )
        if not in_trap:
            if actor == 0:
                p0_bank = new_actor_bank
            else:
                p1_bank = new_actor_bank
    elif mrow["status"] == "ready_check":
        turn_rem = max(0, int(mrow["ready_deadline"]) - now)

    my_init_hand = json.loads(mrow["p0_init_hand" if seat == 0 else "p1_init_hand"] or "[]")
    my_mute_traps = bool(mrow["p0_mute_traps" if seat == 0 else "p1_mute_traps"])
    opp_seat = 1 - seat
    opp_poll = int(mrow["p0_last_poll_at" if opp_seat == 0 else "p1_last_poll_at"] or mrow["started_at"] or now)
    opp_idle = max(0, now - opp_poll) if mrow["status"] == "active" else 0
    opp_reconnecting = (mrow["status"] == "active" and opp_idle >= policy.reconnect_warn_sec)

    payload = {
        "xuid": xuid,
        "status": mrow["status"],
        "matchId": mrow["id"],
        "mode": mrow["mode"],
        "roomCode": mrow["room_code"] or "",
        "seat": seat,
        "expectedActor": mrow["expected_actor"],
        "inTrapPrompt": bool(mrow["in_trap_prompt"]),
        "turnStage": int(mrow["turn_stage"] or 0),
        "turnsPlayed": mrow["turns_played"],
        "winnerSeat": mrow["winner_seat"],
        "finishReason": mrow["finish_reason"] or "",
        "turnRemainingSec": turn_rem,
        "usingBank": using_bank,
        "myBankSec": p0_bank if seat == 0 else p1_bank,
        "oppBankSec": p1_bank if seat == 0 else p0_bank,
        "myTimeouts": int(mrow["p0_timeouts" if seat == 0 else "p1_timeouts"]),
        "muteTraps": my_mute_traps,
        "opponentReconnecting": opp_reconnecting,
        "opponentDisconnectRemainingSec": max(0, TCG_ONLINE_DISCONNECT_TIMEOUT_SEC - opp_idle) if opp_reconnecting else TCG_ONLINE_DISCONNECT_TIMEOUT_SEC,
        "myReady": bool(mrow["p0_ready" if seat == 0 else "p1_ready"]),
        "oppReady": bool(mrow["p1_ready" if seat == 0 else "p0_ready"]),
        "readyRemainingSec": max(0, int(mrow["ready_deadline"]) - now) if mrow["status"] == "ready_check" else 0,
        "myInitialHand": my_init_hand,
        "actions": [_redact_action_for_seat(a, seat) for a in all_actions[after_seq:]],
        "totalActions": len(all_actions),
        "myRematch": bool(mrow["p0_rematch" if seat == 0 else "p1_rematch"]),
        "oppRematch": bool(mrow["p1_rematch" if seat == 0 else "p0_rematch"]),
        "rematchMatchId": mrow["rematch_match_id"] or "",
    }
    if mrow["p1_xuid"] is not None:
        p0_hand_cnt = len(json.loads(mrow["p0_init_hand"] or "[]")) or 5
        p1_hand_cnt = len(json.loads(mrow["p1_init_hand"] or "[]")) or 5
        payload["p0"] = {
            "gamertag": mrow["p0_gamertag"],
            "initialDeckCount": 30 - p0_hand_cnt,
            "initialHandCount": p0_hand_cnt,
        }
        payload["p1"] = {
            "gamertag": mrow["p1_gamertag"] or "Duelist",
            "initialDeckCount": 30 - p1_hand_cnt,
            "initialHandCount": p1_hand_cnt,
        }
    settled_col = "p0_settled" if seat == 0 else "p1_settled"
    reward_col = "p0_reward" if seat == 0 else "p1_reward"
    if mrow[settled_col]:
        payload["settled"] = True
        payload["rewardGold"] = mrow[reward_col]
    if db is not None and mrow["rematch_match_id"]:
        next_m = _fetch_tcg_online_match(db, mrow["rematch_match_id"])
        if next_m:
            payload["rematchMatch"] = _tcg_online_match_payload(next_m, xuid, now)
    return payload


def _create_initialized_pvp_match(
    db, *, match_id, mode, room_code, seed,
    p0_xuid, p0_gt, p0_deck,
    p1_xuid, p1_gt, p1_deck,
    status, now, ready_deadline=0,
):
    vstate = _run_tcg_pvp_verifier(seed, p0_deck, p1_deck, [])
    p0_hand = json.dumps(vstate["p0InitialHand"])
    p1_hand = json.dumps(vstate["p1InitialHand"])
    init_budget = _initial_turn_budget_for_seat(1, 0)
    started_at = now if status == "active" else 0
    db.execute(
        """INSERT INTO tcg_online_matches(
               id, mode, room_code, seed,
               p0_xuid, p0_gamertag, p0_deck,
               p1_xuid, p1_gamertag, p1_deck,
               status, actions, expected_actor, turns_played,
               created_at, started_at, last_action_at,
               in_trap_prompt, turn_stage, turn_budget_sec, turn_actions_taken,
               p0_bank_sec, p1_bank_sec, p0_timeouts, p1_timeouts,
               p0_mute_traps, p1_mute_traps, p0_last_poll_at, p1_last_poll_at,
               p0_ready, p1_ready, ready_deadline, p0_init_hand, p1_init_hand
           ) VALUES(
               ?, ?, ?, ?,
               ?, ?, ?,
               ?, ?, ?,
               ?, '[]', 0, 1,
               ?, ?, ?,
               0, 0, ?, 0,
               ?, ?, 0, 0,
               0, 0, ?, ?,
               ?, ?, ?, ?, ?
           )""",
        (
            match_id, mode, room_code, seed,
            p0_xuid, p0_gt, json.dumps(p0_deck),
            p1_xuid, p1_gt, json.dumps(p1_deck),
            status,
            now, started_at, now,
            init_budget,
            TCG_ONLINE_MATCH_BANK_SEC, TCG_ONLINE_MATCH_BANK_SEC,
            now, now,
            1 if status == "active" else 0,
            1 if status == "active" else 0,
            ready_deadline, p0_hand, p1_hand,
        ),
    )
    if status == "active":
        _record_tcg_online_start(db, p0_xuid, match_id, now)
        _record_tcg_online_start(db, p1_xuid, match_id, now)


def handle_tcg_online(db, xuid, gamertag, body, now):
    if not isinstance(body, dict):
        raise ValueError
    op = body.get("op")
    if not isinstance(op, str):
        raise ValueError
    gt = clean_gamertag(gamertag) or f"Duelist {xuid[-4:]}"
    raw_loft_room = body.get("loftRoom")
    loft_room = raw_loft_room.strip().upper()[:16] if isinstance(raw_loft_room, str) and raw_loft_room.strip() else None

    if op == "status":
        online_cnt, queue_cnt = _tcg_online_live_counts(db, now)
        qrow = db.execute(
            "SELECT matched_id FROM tcg_online_queue WHERE xuid=? AND updated_at >= ?",
            (xuid, now - TCG_ONLINE_QUEUE_WINDOW_SEC),
        ).fetchone()
        out = {
            "status": "idle",
            "onlineDuelists": online_cnt,
            "queueCount": queue_cnt,
            "searching": bool(qrow and not qrow[0]),
        }
        # Auto-resume check for active or ready_check match
        cols = ", ".join(_TCG_ONLINE_MATCH_COLS)
        arow = db.execute(
            f"""SELECT {cols} FROM tcg_online_matches
                WHERE status IN ('active', 'ready_check') AND (p0_xuid=? OR p1_xuid=?)
                ORDER BY created_at DESC LIMIT 1""",
            (xuid, xuid),
        ).fetchone()
        if arow:
            mrow = dict(zip(_TCG_ONLINE_MATCH_COLS, arow))
            seat = _tcg_online_seat(mrow, xuid)
            poll_col = "p0_last_poll_at" if seat == 0 else "p1_last_poll_at"
            prev_poll = int(mrow[poll_col] or now)
            db.execute(f"UPDATE tcg_online_matches SET {poll_col}=? WHERE id=?", (now, mrow["id"]))
            mrow[poll_col] = now
            mrow = _expire_tcg_online_match_if_needed(db, mrow, now, caller_seat=seat, prev_caller_poll_at=prev_poll)
            if mrow and mrow["status"] in ("active", "ready_check"):
                if qrow and qrow[0] == mrow["id"]:
                    db.execute("DELETE FROM tcg_online_queue WHERE xuid=?", (xuid,))
                out["activeMatch"] = _tcg_online_match_payload(mrow, xuid, now, db=db)

        # Pending 1-click direct invite
        inv = db.execute(
            """SELECT i.id, i.from_xuid, i.from_gamertag, i.match_id, i.room_code, i.expires_at
               FROM tcg_online_invites i
               JOIN tcg_online_matches m ON m.id = i.match_id
               WHERE i.to_xuid=? AND i.status='pending' AND i.expires_at > ? AND m.status='waiting'
               ORDER BY i.created_at DESC LIMIT 1""",
            (xuid, now),
        ).fetchone()
        if inv:
            out["incomingInvite"] = {
                "inviteId": inv[0],
                "fromXuid": inv[1],
                "fromGamertag": inv[2],
                "matchId": inv[3],
                "roomCode": inv[4],
                "remainingSec": max(0, int(inv[5]) - now),
            }

        # Direct peers (same Loft room + recent opponents)
        peers = []
        seen_xuids = {xuid}
        if loft_room:
            for px, pgt in db.execute(
                """SELECT xuid, gamertag FROM tcg_online_queue
                   WHERE loft_room=? AND xuid != ? AND updated_at >= ? LIMIT 3""",
                (loft_room, xuid, now - 120),
            ):
                if px not in seen_xuids:
                    seen_xuids.add(px)
                    peers.append({"xuid": px, "gamertag": pgt, "relation": "loft"})
        for p0x, p0g, p1x, p1g in db.execute(
            """SELECT p0_xuid, p0_gamertag, p1_xuid, p1_gamertag
               FROM tcg_online_matches
               WHERE (p0_xuid=? OR p1_xuid=?) AND p1_xuid IS NOT NULL AND created_at >= ?
               ORDER BY created_at DESC LIMIT 4""",
            (xuid, xuid, now - 1800),
        ):
            ox, og = (p1x, p1g) if p0x == xuid else (p0x, p0g)
            if ox and ox not in seen_xuids:
                seen_xuids.add(ox)
                peers.append({"xuid": ox, "gamertag": og or "Duelist", "relation": "recent"})
                if len(peers) >= 3:
                    break
        out["directPeers"] = peers
        return out

    if op == "queue":
        mode = body.get("mode", "casual")
        if mode == "ranked":
            raise Forbidden("ranked_disabled")
        if mode != "casual":
            raise ValueError
        want_ready = 1 if body.get("readyCheck") else 0
        deck = _validate_tcg_online_deck(db, xuid, body.get("deck"))
        db.execute(
            "DELETE FROM tcg_online_queue WHERE matched_id IS NULL AND updated_at < ?",
            (now - TCG_ONLINE_QUEUE_WINDOW_SEC,),
        )
        db.execute(
            "DELETE FROM tcg_online_queue WHERE matched_id IS NOT NULL AND updated_at < ?",
            (now - 300,),
        )
        qrow = db.execute("SELECT matched_id FROM tcg_online_queue WHERE xuid=?", (xuid,)).fetchone()
        if qrow and qrow[0]:
            mrow = _fetch_tcg_online_match(db, qrow[0])
            if mrow:
                mrow = _expire_tcg_online_match_if_needed(db, mrow, now)
            if mrow and mrow["status"] in ("ready_check", "active", "finished"):
                if mrow["status"] != "ready_check":
                    db.execute("DELETE FROM tcg_online_queue WHERE xuid=?", (xuid,))
                res = _tcg_online_match_payload(mrow, xuid, now, db=db)
                online_cnt, queue_cnt = _tcg_online_live_counts(db, now)
                res["onlineDuelists"] = online_cnt
                res["queueCount"] = queue_cnt
                return res
            db.execute("DELETE FROM tcg_online_queue WHERE xuid=?", (xuid,))

        opp = db.execute(
            """SELECT xuid, gamertag, deck, want_ready_check FROM tcg_online_queue
               WHERE mode='casual' AND matched_id IS NULL AND xuid != ? AND updated_at >= ?
               ORDER BY created_at ASC, rowid ASC LIMIT 1""",
            (xuid, now - TCG_ONLINE_QUEUE_WINDOW_SEC),
        ).fetchone()
        if opp:
            opp_xuid, opp_gt, opp_deck_json, opp_want_ready = opp
            opp_deck = json.loads(opp_deck_json)
            match_id = secrets.token_hex(16)
            seed = secrets.randbelow(0xFFFFFFFF) + 1
            use_ready = bool(want_ready or opp_want_ready)
            initial_status = "ready_check" if use_ready else "active"
            r_deadline = (now + TCG_ONLINE_READY_CHECK_SEC) if use_ready else 0
            _create_initialized_pvp_match(
                db, match_id=match_id, mode="casual", room_code=None, seed=seed,
                p0_xuid=opp_xuid, p0_gt=opp_gt, p0_deck=opp_deck,
                p1_xuid=xuid, p1_gt=gt, p1_deck=deck,
                status=initial_status, now=now, ready_deadline=r_deadline,
            )
            db.execute(
                "UPDATE tcg_online_queue SET matched_id=?, updated_at=? WHERE xuid=?",
                (match_id, now, opp_xuid),
            )
            if use_ready:
                db.execute(
                    """INSERT INTO tcg_online_queue(xuid, gamertag, mode, deck, created_at, updated_at, matched_id, loft_room, want_ready_check)
                       VALUES(?, ?, 'casual', ?, ?, ?, ?, ?, 1)
                       ON CONFLICT(xuid) DO UPDATE SET matched_id=excluded.matched_id, updated_at=excluded.updated_at""",
                    (xuid, gt, json.dumps(deck), now, now, match_id, loft_room),
                )
            else:
                db.execute("DELETE FROM tcg_online_queue WHERE xuid=?", (xuid,))
            mrow = _fetch_tcg_online_match(db, match_id)
            res = _tcg_online_match_payload(mrow, xuid, now, db=db)
            online_cnt, queue_cnt = _tcg_online_live_counts(db, now)
            res["onlineDuelists"] = online_cnt
            res["queueCount"] = queue_cnt
            return res

        db.execute(
            """INSERT INTO tcg_online_queue(xuid, gamertag, mode, deck, created_at, updated_at, matched_id, loft_room, want_ready_check)
               VALUES(?, ?, 'casual', ?, ?, ?, NULL, ?, ?)
               ON CONFLICT(xuid) DO UPDATE SET
                   gamertag=excluded.gamertag,
                   mode=excluded.mode,
                   deck=excluded.deck,
                   updated_at=excluded.updated_at,
                   loft_room=excluded.loft_room,
                   want_ready_check=excluded.want_ready_check""",
            (xuid, gt, json.dumps(deck), now, now, loft_room, want_ready),
        )
        online_cnt, queue_cnt = _tcg_online_live_counts(db, now)
        return {
            "status": "searching",
            "mode": "casual",
            "onlineDuelists": online_cnt,
            "queueCount": queue_cnt,
        }

    if op in ("ready", "decline_ready"):
        match_id = valid_match_id(body.get("matchId"))
        mrow = _fetch_tcg_online_match(db, match_id)
        if not mrow:
            raise LookupError
        seat = _tcg_online_seat(mrow, xuid)
        mrow = _expire_tcg_online_match_if_needed(db, mrow, now)
        if mrow["status"] != "ready_check":
            return _tcg_online_match_payload(mrow, xuid, now, db=db)
        if op == "decline_ready":
            db.execute(
                """UPDATE tcg_online_matches
                   SET status='cancelled', finish_reason='ready_declined', finished_at=?
                   WHERE id=? AND status='ready_check'""",
                (now, match_id),
            )
            other_seat = 1 - seat
            ox = mrow["p0_xuid" if other_seat == 0 else "p1_xuid"]
            og = mrow["p0_gamertag" if other_seat == 0 else "p1_gamertag"]
            od = mrow["p0_deck" if other_seat == 0 else "p1_deck"]
            db.execute(
                """INSERT INTO tcg_online_queue(xuid, gamertag, mode, deck, created_at, updated_at, matched_id, want_ready_check)
                   VALUES(?, ?, 'casual', ?, ?, ?, NULL, 1)
                   ON CONFLICT(xuid) DO UPDATE SET matched_id=NULL, updated_at=excluded.updated_at""",
                (ox, og, od, mrow["created_at"], now),
            )
            db.execute("DELETE FROM tcg_online_queue WHERE xuid=?", (xuid,))
            return {"status": "cancelled", "finishReason": "ready_declined"}

        rcol = "p0_ready" if seat == 0 else "p1_ready"
        db.execute(f"UPDATE tcg_online_matches SET {rcol}=1 WHERE id=? AND status='ready_check'", (match_id,))
        mrow = _fetch_tcg_online_match(db, match_id)
        if mrow["p0_ready"] and mrow["p1_ready"]:
            db.execute(
                """UPDATE tcg_online_matches
                   SET status='active', started_at=?, last_action_at=?, p0_last_poll_at=?, p1_last_poll_at=?
                   WHERE id=? AND status='ready_check'""",
                (now, now, now, now, match_id),
            )
            db.execute("DELETE FROM tcg_online_queue WHERE xuid IN (?, ?)", (mrow["p0_xuid"], mrow["p1_xuid"]))
            _record_tcg_online_start(db, mrow["p0_xuid"], match_id, now)
            _record_tcg_online_start(db, mrow["p1_xuid"], match_id, now)
            mrow = _fetch_tcg_online_match(db, match_id)
        return _tcg_online_match_payload(mrow, xuid, now, db=db)

    if op == "cancel_queue":
        db.execute("DELETE FROM tcg_online_queue WHERE xuid=? AND matched_id IS NULL", (xuid,))
        mid = body.get("matchId")
        if isinstance(mid, str) and re.fullmatch(r"[a-f0-9]{32}", mid):
            db.execute(
                """UPDATE tcg_online_matches
                   SET status='cancelled', finish_reason='cancelled', finished_at=?
                   WHERE id=? AND p0_xuid=? AND status='waiting'""",
                (now, mid, xuid),
            )
            db.execute("UPDATE tcg_online_invites SET status='cancelled' WHERE match_id=?", (mid,))
        return {"status": "cancelled"}

    if op == "create_room":
        deck = _validate_tcg_online_deck(db, xuid, body.get("deck"))
        db.execute("DELETE FROM tcg_online_queue WHERE xuid=? AND matched_id IS NULL", (xuid,))
        db.execute(
            """UPDATE tcg_online_matches
               SET status='cancelled', finish_reason='cancelled', finished_at=?
               WHERE (p0_xuid=? AND status='waiting')
                  OR (status='waiting' AND created_at < ?)""",
            (now, xuid, now - 1800),
        )
        req_code = body.get("roomCode")
        is_code_taken = lambda cand: bool(
            db.execute("SELECT 1 FROM tcg_online_matches WHERE room_code=? AND status='waiting'", (cand,)).fetchone()
        )
        if req_code is not None and req_code != "":
            code = OnlineRoomPinService.normalize_and_validate(req_code)
            if is_code_taken(code):
                raise Conflict
        else:
            code = OnlineRoomPinService.allocate_pin(is_code_taken)
        match_id = secrets.token_hex(16)
        seed = secrets.randbelow(0xFFFFFFFF) + 1
        db.execute(
            """INSERT INTO tcg_online_matches(
                   id, mode, room_code, seed,
                   p0_xuid, p0_gamertag, p0_deck,
                   status, actions, expected_actor, turns_played,
                   created_at, started_at, last_action_at,
                   turn_budget_sec, p0_bank_sec, p1_bank_sec, p0_last_poll_at
               ) VALUES(?, 'room', ?, ?, ?, ?, ?, 'waiting', '[]', 0, 1, ?, 0, ?, ?, ?, ?, ?)""",
            (match_id, code, seed, xuid, gt, json.dumps(deck), now, now,
             TCG_ONLINE_OPENING_IDLE_SEC, TCG_ONLINE_MATCH_BANK_SEC, TCG_ONLINE_MATCH_BANK_SEC, now),
        )
        target_xuid = body.get("targetXuid")
        if isinstance(target_xuid, str) and target_xuid and target_xuid != xuid:
            if db.execute("SELECT 1 FROM accounts WHERE xuid=?", (target_xuid,)).fetchone():
                inv_id = secrets.token_hex(12)
                db.execute(
                    """INSERT INTO tcg_online_invites(
                           id, from_xuid, from_gamertag, to_xuid, match_id, room_code,
                           loft_room, created_at, expires_at, status
                       ) VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, 'pending')""",
                    (inv_id, xuid, gt, target_xuid, match_id, code, loft_room, now, now + TCG_ONLINE_INVITE_TTL_SEC),
                )
        return {"status": "waiting", "matchId": match_id, "roomCode": code, "seat": 0, "mode": "room"}

    if op == "join_room":
        code = OnlineRoomPinService.normalize_and_validate(body.get("roomCode"))
        deck = _validate_tcg_online_deck(db, xuid, body.get("deck"))
        cols = ", ".join(_TCG_ONLINE_MATCH_COLS)
        row = db.execute(
            f"""SELECT {cols} FROM tcg_online_matches
                WHERE room_code=? AND status='waiting' AND created_at >= ?
                ORDER BY created_at DESC LIMIT 1""",
            (code, now - 1800),
        ).fetchone()
        if not row:
            active_row = db.execute(
                f"""SELECT {cols} FROM tcg_online_matches
                    WHERE room_code=? AND status='active' AND (p0_xuid=? OR p1_xuid=?)
                    ORDER BY created_at DESC LIMIT 1""",
                (code, xuid, xuid),
            ).fetchone()
            if active_row:
                return _tcg_online_match_payload(dict(zip(_TCG_ONLINE_MATCH_COLS, active_row)), xuid, now, db=db)
            raise LookupError
        mrow = dict(zip(_TCG_ONLINE_MATCH_COLS, row))
        if mrow["p0_xuid"] == xuid:
            return {"status": "waiting", "matchId": mrow["id"], "roomCode": code, "seat": 0, "mode": "room"}
        p0_deck = json.loads(mrow["p0_deck"])
        vstate = _run_tcg_pvp_verifier(mrow["seed"], p0_deck, deck, [])
        init_budget = _initial_turn_budget_for_seat(1, 0)
        db.execute(
            """UPDATE tcg_online_matches
               SET p1_xuid=?, p1_gamertag=?, p1_deck=?, status='active',
                   started_at=?, last_action_at=?, turn_budget_sec=?, turn_actions_taken=0,
                   p0_last_poll_at=?, p1_last_poll_at=?, p0_ready=1, p1_ready=1,
                   p0_init_hand=?, p1_init_hand=?
               WHERE id=? AND status='waiting'""",
            (xuid, gt, json.dumps(deck), now, now, init_budget, now, now,
             json.dumps(vstate["p0InitialHand"]), json.dumps(vstate["p1InitialHand"]), mrow["id"]),
        )
        db.execute("UPDATE tcg_online_invites SET status='accepted' WHERE match_id=?", (mrow["id"],))
        db.execute("DELETE FROM tcg_online_queue WHERE xuid IN (?, ?) AND matched_id IS NULL", (mrow["p0_xuid"], xuid))
        _record_tcg_online_start(db, mrow["p0_xuid"], mrow["id"], now)
        _record_tcg_online_start(db, xuid, mrow["id"], now)
        mrow = _fetch_tcg_online_match(db, mrow["id"])
        return _tcg_online_match_payload(mrow, xuid, now, db=db)

    if op == "set_trap_mode":
        match_id = valid_match_id(body.get("matchId"))
        mrow = _fetch_tcg_online_match(db, match_id)
        if not mrow:
            raise LookupError
        seat = _tcg_online_seat(mrow, xuid)
        mute = 1 if body.get("muteTraps") else 0
        mcol = "p0_mute_traps" if seat == 0 else "p1_mute_traps"
        pcol = "p0_last_poll_at" if seat == 0 else "p1_last_poll_at"
        db.execute(f"UPDATE tcg_online_matches SET {mcol}=?, {pcol}=? WHERE id=?", (mute, now, match_id))
        mrow = _fetch_tcg_online_match(db, match_id)
        after_seq = integer(body.get("afterSeq", 0), 0, 10000)
        return _tcg_online_match_payload(mrow, xuid, now, after_seq=after_seq, db=db)

    if op == "act":
        match_id = valid_match_id(body.get("matchId"))
        mrow = _fetch_tcg_online_match(db, match_id)
        if not mrow:
            raise LookupError
        seat = _tcg_online_seat(mrow, xuid)
        poll_col = "p0_last_poll_at" if seat == 0 else "p1_last_poll_at"
        prev_poll = int(mrow[poll_col] or now)
        db.execute(f"UPDATE tcg_online_matches SET {poll_col}=? WHERE id=?", (now, match_id))
        mrow[poll_col] = now
        mrow = _expire_tcg_online_match_if_needed(db, mrow, now, caller_seat=seat, prev_caller_poll_at=prev_poll)
        if mrow["status"] != "active":
            if mrow["status"] == "finished":
                after_seq = integer(body.get("afterSeq", 0), 0, 10000)
                return _tcg_online_match_payload(mrow, xuid, now, after_seq=after_seq, db=db)
            raise Conflict
        act_obj = body["action"] if isinstance(body.get("action"), dict) else body
        actions = json.loads(mrow["actions"]) if mrow["actions"] else []
        raw_seq = body.get("seq", act_obj.get("seq"))
        seq = integer(raw_seq, 0, 10000)
        kind = act_obj.get("kind")
        if not isinstance(kind, str) or kind not in TCG_ONLINE_ACTION_KINDS:
            raise ValueError
        actor = integer(act_obj.get("actor", seat), 0, 1)
        if actor != seat:
            raise Conflict
        if seq < len(actions):
            prev = actions[seq]
            if prev.get("actor") == seat and prev.get("kind") == kind:
                after_seq = integer(body.get("afterSeq", 0), 0, 10000)
                return _tcg_online_match_payload(mrow, xuid, now, after_seq=after_seq, db=db)
            raise Conflict
        if seq != len(actions):
            raise Conflict
        if kind != "concede" and seat != mrow["expected_actor"]:
            raise Conflict
        a = integer(act_obj.get("a", -1), -1, 64)
        b = integer(act_obj.get("b", -1), -1, 64)
        c = integer(act_obj.get("c", -1), -3, 1023)

        p0_deck = json.loads(mrow["p0_deck"])
        p1_deck = json.loads(mrow["p1_deck"])
        was_in_trap = int(mrow["in_trap_prompt"]) == 1
        try:
            vstate = _append_verified_pvp_action(
                actions, mrow["seed"], p0_deck, p1_deck,
                {"kind": kind, "actor": seat, "a": a, "b": b, "c": c},
                mrow["p0_mute_traps"], mrow["p1_mute_traps"],
            )
        except ValueError as err:
            raise Conflict from err

        # Authoritative outcome & 4-layer anti-roping clock accounting (client winnerSeat/nextExpectedActor ignored!)
        elapsed = max(0, now - int(mrow["last_action_at"]))
        p0_bank = int(mrow["p0_bank_sec"])
        p1_bank = int(mrow["p1_bank_sec"])
        p0_to = int(mrow["p0_timeouts"])
        p1_to = int(mrow["p1_timeouts"])
        cur_budget = int(mrow["turn_budget_sec"] or TCG_ONLINE_TURN_BASE_SEC)
        actions_taken = int(mrow["turn_actions_taken"] or 0)

        if not was_in_trap and kind != "concede":
            policy = _clock_policy_for_mode(mrow["mode"])
            my_bank = p0_bank if seat == 0 else p1_bank
            my_to = p0_to if seat == 0 else p1_to
            opp_to = p1_to if seat == 0 else p0_to
            cur_budget, my_bank, my_to, actions_taken = OnlineClockEngine.apply_turn_action(
                policy,
                elapsed=elapsed,
                cur_budget=cur_budget,
                my_bank=my_bank,
                my_timeouts=my_to,
                next_opp_timeouts=opp_to,
                round_before=int(mrow["turns_played"]),
                round_after=int(vstate["turnsPlayed"]),
                actions_taken=actions_taken,
                is_turn_end=(kind == "end_turn"),
                is_zero_bonus_step=(kind == "advance_stage"),
            )
            if seat == 0:
                p0_bank, p0_to = my_bank, my_to
            else:
                p1_bank, p1_to = my_bank, my_to

        if kind == "concede":
            new_status = "finished"
            winner_seat = 1 - seat
            finish_reason = "concede"
            finished_at = now
        elif vstate["gameOver"]:
            new_status = "finished"
            winner_seat = int(vstate["winnerSeat"])
            finish_reason = "ko"
            finished_at = now
        else:
            new_status = "active"
            winner_seat = -1
            finish_reason = None
            finished_at = 0

        next_expected = int(vstate["expectedActor"]) if new_status == "active" else mrow["expected_actor"]
        in_trap = 1 if (new_status == "active" and vstate["inTrapPrompt"]) else 0
        new_stage = int(vstate["stage"])
        turns_played = int(vstate["turnsPlayed"])

        db.execute(
            """UPDATE tcg_online_matches
               SET actions=?, expected_actor=?, in_trap_prompt=?, turn_stage=?, turns_played=?,
                   turn_budget_sec=?, turn_actions_taken=?,
                   p0_bank_sec=?, p1_bank_sec=?, p0_timeouts=?, p1_timeouts=?,
                   status=?, winner_seat=?, finish_reason=?, last_action_at=?, finished_at=?
               WHERE id=?""",
            (json.dumps(actions), next_expected, in_trap, new_stage, turns_played,
             cur_budget, actions_taken,
             p0_bank, p1_bank, p0_to, p1_to,
             new_status, winner_seat, finish_reason, now, finished_at, match_id),
        )
        mrow = _fetch_tcg_online_match(db, match_id)
        after_seq = integer(body.get("afterSeq", 0), 0, 10000)
        return _tcg_online_match_payload(mrow, xuid, now, after_seq=after_seq, db=db)

    if op == "poll":
        match_id = valid_match_id(body.get("matchId"))
        mrow = _fetch_tcg_online_match(db, match_id)
        if not mrow:
            raise LookupError
        seat = _tcg_online_seat(mrow, xuid)
        poll_col = "p0_last_poll_at" if seat == 0 else "p1_last_poll_at"
        prev_poll = int(mrow[poll_col] or now)
        db.execute(f"UPDATE tcg_online_matches SET {poll_col}=? WHERE id=?", (now, match_id))
        mrow[poll_col] = now
        mrow = _expire_tcg_online_match_if_needed(db, mrow, now, caller_seat=seat, prev_caller_poll_at=prev_poll)
        after_seq = integer(body.get("afterSeq", 0), 0, 10000)
        return _tcg_online_match_payload(mrow, xuid, now, after_seq=after_seq, db=db)

    if op == "rematch":
        match_id = valid_match_id(body.get("matchId"))
        mrow = _fetch_tcg_online_match(db, match_id)
        if not mrow:
            raise LookupError
        seat = _tcg_online_seat(mrow, xuid)
        if mrow["status"] != "finished" or mrow["p1_xuid"] is None:
            raise Conflict
        if mrow["finished_at"] and (now - int(mrow["finished_at"])) > TCG_ONLINE_REMATCH_WINDOW_SEC:
            raise Conflict
        if mrow["rematch_match_id"]:
            next_m = _fetch_tcg_online_match(db, mrow["rematch_match_id"])
            if next_m:
                return _tcg_online_match_payload(next_m, xuid, now, db=db)
        my_deck = _validate_tcg_online_deck(db, xuid, body.get("deck"))
        dcol = "p0_deck" if seat == 0 else "p1_deck"
        rcol = "p0_rematch" if seat == 0 else "p1_rematch"
        db.execute(
            f"UPDATE tcg_online_matches SET {rcol}=1, {dcol}=? WHERE id=?",
            (json.dumps(my_deck), match_id),
        )
        mrow = _fetch_tcg_online_match(db, match_id)
        if mrow["p0_rematch"] and mrow["p1_rematch"] and not mrow["rematch_match_id"]:
            new_id = secrets.token_hex(16)
            new_seed = secrets.randbelow(0xFFFFFFFF) + 1
            # Swap seats so whoever went 2nd in Game 1 goes 1st in Game 2!
            _create_initialized_pvp_match(
                db, match_id=new_id, mode=mrow["mode"], room_code=None, seed=new_seed,
                p0_xuid=mrow["p1_xuid"], p0_gt=mrow["p1_gamertag"] or "Duelist", p0_deck=json.loads(mrow["p1_deck"]),
                p1_xuid=mrow["p0_xuid"], p1_gt=mrow["p0_gamertag"], p1_deck=json.loads(mrow["p0_deck"]),
                status="active", now=now,
            )
            db.execute("UPDATE tcg_online_matches SET rematch_match_id=? WHERE id=?", (new_id, match_id))
            next_m = _fetch_tcg_online_match(db, new_id)
            return _tcg_online_match_payload(next_m, xuid, now, db=db)
        return _tcg_online_match_payload(mrow, xuid, now, db=db)

    if op == "settle":
        match_id = valid_match_id(body.get("matchId"))
        mrow = _fetch_tcg_online_match(db, match_id)
        if not mrow:
            raise LookupError
        seat = _tcg_online_seat(mrow, xuid)
        mrow = _expire_tcg_online_match_if_needed(db, mrow, now)
        if mrow["status"] != "finished":
            raise Conflict
        settled_col = "p0_settled" if seat == 0 else "p1_settled"
        reward_col = "p0_reward" if seat == 0 else "p1_reward"
        if mrow[settled_col]:
            reward = mrow[reward_col]
        else:
            won = (mrow["winner_seat"] == seat)
            opp_xuid = mrow["p1_xuid"] if seat == 0 else mrow["p0_xuid"]
            raw_reward = 0
            eligible_mode = (
                mrow["mode"] == "casual"
                or (mrow["mode"] == "room" and mrow["turns_played"] >= 2)
            )
            if eligible_mode and opp_xuid:
                if won:
                    paid_vs_opp = db.execute(
                        """SELECT COUNT(*) FROM tcg_online_matches
                           WHERE status='finished' AND finished_at >= ?
                           AND (
                               (p0_xuid=? AND p1_xuid=? AND winner_seat=0 AND p0_reward > 0)
                               OR
                               (p1_xuid=? AND p0_xuid=? AND winner_seat=1 AND p1_reward > 0)
                           )""",
                        (now - 3600, xuid, opp_xuid, xuid, opp_xuid),
                    ).fetchone()[0]
                    if paid_vs_opp < TCG_ONLINE_PAIR_HOURLY_WIN_CAP:
                        raw_reward = TCG_ONLINE_CASUAL_WIN_GOLD
                else:
                    paid_loss_vs_opp = db.execute(
                        """SELECT COUNT(*) FROM tcg_online_matches
                           WHERE status='finished' AND finished_at >= ?
                           AND (
                               (p0_xuid=? AND p1_xuid=? AND winner_seat=1 AND p0_reward > 0)
                               OR
                               (p1_xuid=? AND p0_xuid=? AND winner_seat=0 AND p1_reward > 0)
                           )""",
                        (now - 3600, xuid, opp_xuid, xuid, opp_xuid),
                    ).fetchone()[0]
                    if paid_loss_vs_opp < TCG_ONLINE_PAIR_HOURLY_WIN_CAP:
                        raw_reward = TCG_ONLINE_CASUAL_LOSS_GOLD
            reward = cap_minigame_reward(db, xuid, now, raw_reward)
            if reward > 0:
                db.execute(
                    "INSERT INTO ledger(xuid, ref, delta, created) VALUES(?,?,?,?)",
                    (xuid, f"tcg_online:{match_id}", reward, now),
                )
            db.execute(
                f"UPDATE tcg_online_matches SET {settled_col}=1, {reward_col}=? WHERE id=?",
                (reward, match_id),
            )
            started_ts = mrow["started_at"] or mrow["created_at"]
            finished_ts = mrow["finished_at"] or now
            record_match_finish(db, xuid, "tcg", started_ts, finished_ts, won, reward)
            db.execute(
                "UPDATE admin_presence SET activity=NULL,activity_since=NULL,match_id=NULL WHERE xuid=? AND match_id=?",
                (xuid, match_id),
            )
            mrow = _fetch_tcg_online_match(db, match_id)
        res = _tcg_online_match_payload(mrow, xuid, now)
        res["rewardGold"] = reward
        res["settled"] = True
        res["snapshot"] = snapshot(db, xuid, now=now)
        return res

    raise ValueError


def edit_account(db, xuid, payload, now=None):
    now = int(time()) if now is None else now
    request_id = payload.get("request_id", "")
    if not isinstance(request_id, str) or not re.fullmatch(r"[a-f0-9]{32}", request_id):
        raise ValueError
    signature = digest(json.dumps(payload, sort_keys=True))
    receipt = db.execute("SELECT digest FROM edit_receipts WHERE xuid=? AND request_id=?",
                         (xuid, request_id)).fetchone()
    if receipt:
        if receipt[0] != signature:
            raise Conflict
        saved = db.execute("SELECT pulls FROM booster_receipts WHERE xuid=? AND request_id=?",
                           (xuid, request_id)).fetchone()
        return json.loads(saved[0]) if saved else None
    revision, raw = db.execute("SELECT revision,state FROM room_edits WHERE xuid=?", (xuid,)).fetchone()
    if payload.get("revision") != revision:
        raise Conflict
    state = json.loads(raw)
    if "sale" in payload:
        if payload.keys() != {"sale", "request_id", "revision"}:
            raise ValueError
        sell_item(db, xuid, request_id, state, payload["sale"], now=now)
    cart = payload.get("cart", [])
    if not isinstance(cart, list) or len(cart) > 100:
        raise ValueError
    pre_unlocked = set(state.get("unlocks", []))
    cart_added_unlocks = set()
    outfit_color_targets = set()
    total = 0
    for entry in cart:
        if not isinstance(entry, dict) or not isinstance(entry.get("key"), str) or not isinstance(entry.get("kind"), str):
            raise ValueError
        kind = entry["kind"]
        key, qty = entry["key"], integer(entry["qty"], 1, 99)
        if kind == "furn":
            default_quote = furniture_price(key)
            base_id = key.partition("@")[0]
            if is_shop_item_hidden(db, base_id):
                raise Conflict
            base_unit = shop_base_price(db, base_id)
            price = furniture_price(key, base_unit)
            if "expectedUnitPrice" in entry:
                if integer(entry["expectedUnitPrice"], 1, MAX_SHOP_PRICE * 3 // 2) != price:
                    raise Conflict
            elif price > default_quote:
                raise Conflict
            paid_prices = state.setdefault("paid_prices", {})
            paid_prices[key] = min(paid_prices[key], base_unit) if key in paid_prices else base_unit
            db.execute("INSERT INTO inventory VALUES(?,?,?) ON CONFLICT(xuid,item) DO UPDATE SET quantity=quantity+excluded.quantity",
                       (xuid, key, qty))
        else:
            if qty != 1:
                raise ValueError
            all_bundle_opt = None
            same_cart_color_prefix = None
            if kind == "surface_color":
                cat, sep, color = key.partition(":")
                if (sep != ":" or cat not in SURFACE_DEFAULT_COLORS
                        or color not in CATALOG["palettes"]["default"]
                        or color == SURFACE_DEFAULT_COLORS[cat]):
                    raise ValueError
                option = f"surface_color:{cat}:{color}"
                price = COLOR_OPTION_PRICE
                all_bundle_opt = f"surface_all:{cat}"
            elif kind == "surface_all":
                if key not in SURFACE_DEFAULT_COLORS:
                    raise ValueError
                option = f"surface_all:{key}"
                price = ALL_COLORS_BUNDLE_PRICE
                same_cart_color_prefix = f"surface_color:{key}:"
            elif kind == "hair_color":
                if key not in CATALOG["palettes"]["hair"] or key in HAIR_FREE_COLORS:
                    raise ValueError
                option = f"hair_color:{key}"
                price = COLOR_OPTION_PRICE
                all_bundle_opt = "hair_all:all"
            elif kind == "hair_all":
                if key != "all":
                    raise ValueError
                option = "hair_all:all"
                price = ALL_COLORS_BUNDLE_PRICE
                same_cart_color_prefix = "hair_color:"
            elif kind in ("outfit_color", "pants_color", "shoe_color", "accessory_color"):
                piece_kind = kind[:-6]
                piece, sep, color = key.partition(":")
                if (sep != ":" or CATALOG["options"].get(f"{piece_kind}:{piece}", 0) <= 0
                        or color not in CATALOG["palettes"]["default"]
                        or color in PIECE_BASE_COLORS[piece_kind]):
                    raise ValueError
                option = f"{kind}:{piece}:{color}"
                price = COLOR_OPTION_PRICE
                all_bundle_opt = f"{piece_kind}_all:{piece}"
                if piece_kind == "outfit":
                    outfit_color_targets.add(piece)
            elif kind in ("outfit_all", "pants_all", "shoe_all", "accessory_all"):
                piece_kind = kind[:-4]
                if CATALOG["options"].get(f"{piece_kind}:{key}", 0) <= 0:
                    raise ValueError
                option = f"{kind}:{key}"
                price = ALL_COLORS_BUNDLE_PRICE
                same_cart_color_prefix = f"{piece_kind}_color:{key}:"
                if piece_kind == "outfit":
                    outfit_color_targets.add(key)
            elif kind in ("floor", "wall", "winDecor", "hair", "eye", "mouth",
                          "outfit", "pants", "shoe", "accessory", "emote"):
                option = f"{kind}:{key}"
                price = CATALOG["options"].get(option)
                if price is None or price <= 0:
                    raise ValueError
                if kind == "outfit" and (
                    f"outfit_all:{key}" in pre_unlocked
                    or any(u.startswith(f"outfit_color:{key}:") for u in pre_unlocked)
                ):
                    raise Conflict
            else:
                raise ValueError
            unlocked = state.setdefault("unlocks", [])
            if option in unlocked:
                raise Conflict
            if all_bundle_opt and all_bundle_opt in unlocked:
                raise Conflict
            if same_cart_color_prefix and any(u.startswith(same_cart_color_prefix) for u in cart_added_unlocks):
                raise Conflict
            unlocked.append(option)
            cart_added_unlocks.add(option)
        if kind == "furn":
            category = "consumable" if base_id in CATALOG["consumables"] else "furniture"
        elif kind in ("floor", "wall", "winDecor", "surface_color", "surface_all"):
            category = "room"
        elif kind.endswith(("_color", "_all")):
            category = "color"
        else:
            category = "wear" if kind in ("outfit", "pants", "shoe", "accessory") else "avatar"
        db.execute("""INSERT INTO cart_sales VALUES(?,?,?,?) ON CONFLICT(xuid,category,item)
                      DO UPDATE SET quantity=quantity+excluded.quantity""",
                   (xuid, category, key if kind == "furn" else option, qty))
        db.execute("""INSERT INTO cart_spending VALUES(?,?) ON CONFLICT(category)
                      DO UPDATE SET gold=gold+excluded.gold""", (category, price * qty))
        record_spending(db, "avatar" if category in ("wear", "color", "avatar") else category, price * qty, now)
        total += price * qty
    if outfit_color_targets:
        unlocked_now = set(state.get("unlocks", []))
        prev_outfit = state.get("avatarConfig", {}).get("outfitStyle") if isinstance(state.get("avatarConfig"), dict) else None
        for piece in outfit_color_targets:
            if not (
                f"outfit:{piece}" in unlocked_now
                or f"outfit_all:{piece}" in pre_unlocked
                or any(u.startswith(f"outfit_color:{piece}:") for u in pre_unlocked)
                or prev_outfit == piece
            ):
                raise ValueError
    if cart and balance(db, xuid) < max(1, total):
        raise Conflict
    if total:
        db.execute("INSERT INTO ledger(xuid, ref, delta, created) VALUES(?,?,?,?)",
                   (xuid, "cart:" + request_id, -total, now))
    if "consumed" in payload:
        consumed = payload["consumed"]
        if not isinstance(consumed, list) or not 1 <= len(consumed) <= 50:
            raise ValueError
        target_placements = payload["placements"] if "placements" in payload else state["placements"]
        if not isinstance(target_placements, list):
            raise ValueError
        placed_counts = Counter(
            row["item"] for row in target_placements
            if isinstance(row, dict) and isinstance(row.get("item"), str)
        )
        for key in consumed:
            if not isinstance(key, str):
                raise ValueError
            furniture_price(key)
            if key.partition("@")[0] not in CATALOG["consumables"]:
                raise ValueError
            inv_row = db.execute("SELECT quantity FROM inventory WHERE xuid=? AND item=?",
                                 (xuid, key)).fetchone()
            if not inv_row or inv_row[0] - 1 < placed_counts[key]:
                raise Conflict
            remaining = inv_row[0] - 1
            if remaining:
                db.execute("UPDATE inventory SET quantity=? WHERE xuid=? AND item=?",
                           (remaining, xuid, key))
            else:
                db.execute("DELETE FROM inventory WHERE xuid=? AND item=?", (xuid, key))
    if "placements" in payload:
        rows = payload["placements"]
        if not isinstance(rows, list) or len(rows) > 500:
            raise ValueError
        required_keys = {"instance", "item", "x", "y", "rot", "surface"}
        allowed_keys = required_keys | {"usesLeft", "closed"}
        for row in rows:
            if not isinstance(row, dict) or not required_keys.issubset(row) or not set(row).issubset(allowed_keys):
                raise ValueError
            if (not isinstance(row["instance"], str) or not isinstance(row["item"], str)
                    or (row["surface"] is not None and not isinstance(row["surface"], str))):
                raise ValueError
        owned = dict(db.execute("SELECT item,quantity FROM inventory WHERE xuid=?", (xuid,)))
        remaining_needed = Counter(row["item"] for row in rows)
        lamp_presets = ("lamp_neon", *(f"lamp_neon@{c}" for c in CATALOG["palettes"]["lamp"]))
        lamp_preset_set = set(lamp_presets)
        ids = set()
        for row in rows:
            uid, item = row["instance"], row["item"]
            remaining_needed[item] -= 1
            if not re.fullmatch(r"[A-Za-z0-9_-]{1,64}", uid) or uid in ids:
                raise ValueError
            base_id = item.partition("@")[0]
            if owned.get(item, 0) < 1 and item in lamp_preset_set:
                donor = next((k for k in lamp_presets if owned.get(k, 0) > remaining_needed[k]), None)
                if donor is not None:
                    owned[donor] -= 1
                    if owned[donor]:
                        db.execute("UPDATE inventory SET quantity=? WHERE xuid=? AND item=?",
                                   (owned[donor], xuid, donor))
                    else:
                        db.execute("DELETE FROM inventory WHERE xuid=? AND item=?", (xuid, donor))
                        del owned[donor]
                    db.execute(
                        "INSERT INTO inventory VALUES(?,?,1) ON CONFLICT(xuid,item) DO UPDATE SET quantity=quantity+1",
                        (xuid, item))
                    owned[item] = owned.get(item, 0) + 1
                    paid_prices = state.get("paid_prices")
                    if isinstance(paid_prices, dict) and isinstance(paid_prices.get(donor), int):
                        donor_price = paid_prices[donor]
                        paid_prices[item] = min(paid_prices[item], donor_price) if item in paid_prices else donor_price
            if owned.get(item, 0) < 1:
                raise ValueError
            ids.add(uid)
            owned[item] -= 1
            max_rot = 5 if base_id == "game_tcg" else 4 if base_id in ("game_uno", "game_poker") else 3
            integer(row["x"], 0, 24)
            integer(row["y"], 0, 12)
            integer(row["rot"], 0, max_rot)
            if "usesLeft" in row:
                if base_id in CATALOG["consumables"]:
                    integer(row["usesLeft"], 1, CATALOG["consumables"][base_id])
                elif base_id in ("tv_wall", "tv_cinema", "tv_frame"):
                    integer(row["usesLeft"], 0, 1)
                else:
                    integer(row["usesLeft"], -1, -1)
            if "closed" in row and type(row["closed"]) is not bool:
                raise ValueError
        for row in rows:
            if row["surface"] is not None and not any(
                    r["instance"] == row["surface"] and r["surface"] is None for r in rows):
                raise ValueError
        state["placements"] = rows
    if "avatarConfig" in payload:
        avatar = payload["avatarConfig"]
        styles = {"hairStyle": "hair", "eyeStyle": "eye", "mouthStyle": "mouth",
                  "outfitStyle": "outfit", "pantsStyle": "pants", "shoeStyle": "shoe",
                  "accessoryStyle": "accessory"}
        colors = ("skinColor", "hairColor", "eyeColor", "outfitColor", "pantsColor",
                  "shoeColor", "accessoryColor")
        if not isinstance(avatar, dict) or set(avatar) != {"bodyType", *styles, *colors}:
            raise ValueError
        if avatar["bodyType"] not in ("male", "female"):
            raise ValueError
        for name in colors:
            integer(avatar[name], 0, 0xFFFFFFFF)
        for name, kind in styles.items():
            option = avatar[name]
            if not isinstance(option, str) or f"{kind}:{option}" not in CATALOG["options"]:
                raise ValueError
        unlocked = set(state.get("unlocks", []))
        prev_avatar = state.get("avatarConfig") if isinstance(state.get("avatarConfig"), dict) else {}
        for name, kind in styles.items():
            if kind == "outfit":
                continue
            option = avatar[name]
            if (CATALOG["options"][f"{kind}:{option}"] != 0
                    and f"{kind}:{option}" not in unlocked
                    and prev_avatar.get(name) != option):
                raise ValueError
        hair = avatar["hairStyle"]
        if hair not in ("short", "bob", "bald"):
            hair_hex = rgb_hex(avatar["hairColor"])
            if not (
                hair_hex in HAIR_FREE_COLORS
                or "hair_all:all" in unlocked
                or (hair_hex in CATALOG["palettes"]["hair"] and f"hair_color:{hair_hex}" in unlocked)
                or (prev_avatar.get("hairStyle") == hair
                    and isinstance(prev_avatar.get("hairColor"), int)
                    and rgb_hex(prev_avatar["hairColor"]) == hair_hex)
            ):
                raise ValueError
        outfit = avatar["outfitStyle"]
        if CATALOG["options"][f"outfit:{outfit}"] != 0:
            outfit_hex = rgb_hex(avatar["outfitColor"])
            has_legacy_outfit = (
                f"outfit_all:{outfit}" in pre_unlocked
                or any(u.startswith(f"outfit_color:{outfit}:") for u in pre_unlocked)
            )
            if not (f"outfit:{outfit}" in unlocked or has_legacy_outfit or prev_avatar.get("outfitStyle") == outfit):
                raise ValueError
            if not (
                outfit_hex in PIECE_BASE_COLORS["outfit"]
                or f"outfit_all:{outfit}" in unlocked
                or (outfit_hex in CATALOG["palettes"]["default"] and f"outfit_color:{outfit}:{outfit_hex}" in unlocked)
                or (prev_avatar.get("outfitStyle") == outfit
                    and isinstance(prev_avatar.get("outfitColor"), int)
                    and rgb_hex(prev_avatar["outfitColor"]) == outfit_hex)
            ):
                raise ValueError
        for style_field, color_field, kind in (
            ("pantsStyle", "pantsColor", "pants"),
            ("shoeStyle", "shoeColor", "shoe"),
            ("accessoryStyle", "accessoryColor", "accessory"),
        ):
            piece = avatar[style_field]
            if CATALOG["options"][f"{kind}:{piece}"] != 0:
                piece_hex = rgb_hex(avatar[color_field])
                if not (
                    piece_hex in PIECE_BASE_COLORS[kind]
                    or f"{kind}_all:{piece}" in unlocked
                    or (piece_hex in CATALOG["palettes"]["default"]
                        and f"{kind}_color:{piece}:{piece_hex}" in unlocked)
                    or (prev_avatar.get(style_field) == piece
                        and isinstance(prev_avatar.get(color_field), int)
                        and rgb_hex(prev_avatar[color_field]) == piece_hex)
                ):
                    raise ValueError
        state["avatarConfig"] = avatar
    if "style" in payload:
        style = payload["style"]
        expected_style_keys = {
            "floorPattern", "floorColor", "wallPattern", "wallColor",
            "windowDecor", "curtainColor", "roomLightOn",
        }
        if not isinstance(style, dict) or set(style) != expected_style_keys:
            raise ValueError
        for field in ("floorColor", "wallColor", "curtainColor"):
            integer(style[field], 0, 2**32 - 1)
        unlocked = set(state.get("unlocks", []))
        prev_style = state.get("style") if isinstance(state.get("style"), dict) else {}
        for field, kind in (("floorPattern", "floor"), ("wallPattern", "wall"), ("windowDecor", "winDecor")):
            if not isinstance(style[field], str):
                raise ValueError
            key = kind + ":" + style[field]
            if key not in CATALOG["options"]:
                raise ValueError
            if CATALOG["options"].get(key) != 0 and key not in unlocked and prev_style.get(field) != style[field]:
                raise ValueError
        for color_field, cat in (("floorColor", "floor"), ("wallColor", "wall")):
            surf_hex = rgb_hex(style[color_field])
            if not (
                surf_hex == SURFACE_DEFAULT_COLORS[cat]
                or f"surface_all:{cat}" in unlocked
                or (surf_hex in CATALOG["palettes"]["default"] and f"surface_color:{cat}:{surf_hex}" in unlocked)
                or (isinstance(prev_style.get(color_field), int) and rgb_hex(prev_style[color_field]) == surf_hex)
            ):
                raise ValueError
        if style["windowDecor"] != "none":
            curtain_hex = rgb_hex(style["curtainColor"])
            if not (
                curtain_hex == SURFACE_DEFAULT_COLORS["winDecor"]
                or "surface_all:winDecor" in unlocked
                or (curtain_hex in CATALOG["palettes"]["default"]
                    and f"surface_color:winDecor:{curtain_hex}" in unlocked)
                or (prev_style.get("windowDecor") == style["windowDecor"]
                    and isinstance(prev_style.get("curtainColor"), int)
                    and rgb_hex(prev_style["curtainColor"]) == curtain_hex)
            ):
                raise ValueError
        if type(style["roomLightOn"]) is not bool:
            raise ValueError
        state["style"] = style
    if "trophyShowcase" in payload:
        showcase = payload["trophyShowcase"]
        if not isinstance(showcase, list) or not 1 <= len(showcase) <= 6:
            raise ValueError
        str_fields = ("achievementId", "gameTitle", "achievementTitle", "tier")
        color_fields = ("artBg", "artAccent")
        expected_keys = {*str_fields, *color_fields}
        for slot in showcase:
            if not isinstance(slot, dict) or set(slot) != expected_keys:
                raise ValueError
            for field in str_fields:
                if not isinstance(slot[field], str) or len(slot[field]) > 160:
                    raise ValueError
            for field in color_fields:
                integer(slot[field], 0, 0xFFFFFFFF)
        state["trophyShowcase"] = showcase
    if "decks" in payload:
        decks = payload["decks"]
        if not isinstance(decks, list) or not 1 <= len(decks) <= 5:
            raise ValueError
        owned = dict(db.execute("SELECT card,quantity FROM collection WHERE xuid=?", (xuid,)))
        db.execute("DELETE FROM decks WHERE xuid=?", (xuid,))
        orders = []
        for slot, deck in enumerate(decks):
            if not isinstance(deck, dict):
                raise ValueError
            cards = deck["cards"]
            if not isinstance(cards, dict) or sum(cards.values()) > 30 or not isinstance(deck["name"], str) or len(deck["name"]) > 128:
                raise ValueError
            for card, qty in cards.items():
                integer(qty, 1, owned.get(card, 0))
            order = deck.get("order")
            if order is not None and (not isinstance(order, list) or Counter(order) != cards):
                raise ValueError
            orders.append(order)
            db.execute("INSERT INTO decks VALUES(?,?,?,?)", (xuid, slot, deck["name"], json.dumps(cards)))
        state["deckOrders"] = orders
        state["activeDeck"] = integer(payload["activeDeck"], 0, len(decks) - 1)
    pulls = None
    if payload.get("booster") is True:
        if payload.keys() != {"booster", "request_id", "revision"}:
            raise ValueError
        pulls = open_booster(db, xuid, request_id, state, now=now)
    if payload.get("useBoosterItem") is True:
        if payload.keys() != {"useBoosterItem", "request_id", "revision"}:
            raise ValueError
        pulls = open_inventory_booster(db, xuid, request_id, state, now=now)
    if "weeklyCard" in payload:
        if payload.keys() != {"weeklyCard", "request_id", "revision"}:
            raise ValueError
        wc = payload["weeklyCard"]
        if not isinstance(wc, dict) or not ({"slot"} <= set(wc) <= {"slot", "weekKey"}):
            raise ValueError
        buy_weekly_card(db, xuid, request_id, wc["slot"], week_key=wc.get("weekKey"), now=now)
    if cart:
        details = ", ".join(f"{e['qty']} × {e['key']}" for e in cart)
        record_event(db, xuid, "purchase", now, details)
    db.execute("UPDATE room_edits SET revision=revision+1,state=? WHERE xuid=?", (json.dumps(state), xuid))
    db.execute("INSERT INTO edit_receipts(xuid, request_id, digest, created) VALUES(?,?,?,?)",
               (xuid, request_id, signature, now))
    if pulls is not None:
        db.execute("INSERT INTO booster_receipts VALUES(?,?,?)", (xuid, request_id, json.dumps(pulls)))
    return pulls


def digest(token):
    return hashlib.sha256(token.encode()).hexdigest()


def create_kofi_test_link(db, xuid, now):
    code = secrets.token_urlsafe(18)
    db.execute("DELETE FROM kofi_test_links WHERE expires<=?", (now,))
    db.execute("INSERT INTO kofi_test_links VALUES(?,?,?)", (digest(code), xuid, now + 900))
    return code


class KofiTestValidation(ValueError):
    pass


def credit_kofi_test_event(db, event, now, *, verified_webhook=False):
    """Apply a synthetic Ko-fi donation from the server console."""
    if event.get("type") not in ("Tip", "Donation"):
        raise KofiTestValidation("unsupported_event_type")
    event_id = event.get("kofi_transaction_id")
    code = event.get("message")
    test_id = r"test-[a-f0-9]{32}"
    webhook_id = r"[0-9a-fA-F]{8}(?:-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12}"
    allowed_id = f"(?:{test_id}|{webhook_id})" if verified_webhook else test_id
    if not isinstance(event_id, str) or not re.fullmatch(allowed_id, event_id):
        raise KofiTestValidation("test_transaction_id_required")
    if not isinstance(code, str) or not re.fullmatch(r"[A-Za-z0-9_-]{24}", code):
        raise KofiTestValidation("xbox_link_code_required")
    event_id = event_id.lower()
    link = digest(code)
    receipt = db.execute("SELECT link_digest,xuid FROM kofi_test_events WHERE event_id=?",
                         (event_id,)).fetchone()
    if receipt:
        if receipt[0] != link:
            raise Conflict("Event is already linked to another code")
        return {"credited": 0, "gold": balance(db, receipt[1])}
    row = db.execute("SELECT xuid FROM kofi_test_links WHERE digest=? AND expires>?",
                     (link, now)).fetchone()
    if not row:
        raise KofiTestValidation("xbox_link_code_unavailable")
    xuid = row[0]
    gold = 100
    db.execute("INSERT INTO kofi_test_events VALUES(?,?,?)", (event_id, link, xuid))
    db.execute("DELETE FROM kofi_test_links WHERE digest=?", (link,))
    db.execute("INSERT INTO ledger(xuid, ref, delta, created) VALUES(?,?,?,?)",
               (xuid, "kofi-test:" + event_id, gold, now))
    return {"credited": gold, "gold": balance(db, xuid)}


def kofi_rates():
    if os.environ.get("PSBOX_KOFI_PRODUCTION") != "1":
        return {}
    rates = json.loads(os.environ.get("PSBOX_KOFI_GOLD_PER_UNIT", "{}"))
    if not isinstance(rates, dict) or not all(
        re.fullmatch(r"[A-Z]{3}", currency) and type(rate) is int and 1 <= rate <= 100000
        for currency, rate in rates.items()
    ):
        raise ValueError("Invalid Ko-fi Gold rates")
    return rates


def kofi_link(db, xuid):
    db.execute("INSERT OR IGNORE INTO kofi_links VALUES(?,?)",
               (xuid, "PSBOX-" + secrets.token_hex(12).upper()))
    return db.execute("SELECT code FROM kofi_links WHERE xuid=?", (xuid,)).fetchone()[0]


def credit_kofi_payment(db, event, rates, now=None):
    if event.get("type") not in ("Tip", "Donation") or event.get("is_subscription_payment"):
        return 0
    message = event.get("message")
    code = re.fullmatch(r"PSBOX-[A-F0-9]{24}", message.strip().upper()) if isinstance(message, str) else None
    if not code:
        return 0
    row = db.execute("SELECT xuid FROM kofi_links WHERE code=?", (code[0],)).fetchone()
    if not row:
        return 0
    currency, amount, transaction = (event.get(key) for key in ("currency", "amount", "kofi_transaction_id"))
    if not isinstance(currency, str) or currency not in rates:
        return 0
    if not isinstance(amount, str) or not re.fullmatch(r"[0-9]{1,7}(?:\.[0-9]{1,2})?", amount):
        raise ValueError
    if not isinstance(transaction, str) or not re.fullmatch(r"[0-9a-fA-F]{8}(?:-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12}", transaction):
        raise ValueError
    units, _, cents = amount.partition(".")
    amount_minor = int(units) * 100 + int(cents.ljust(2, "0"))
    gold = amount_minor * rates[currency] // 100
    if not gold:
        return 0
    now = int(time()) if now is None else now
    transaction = transaction.lower()
    xuid = row[0]
    saved = db.execute("INSERT OR IGNORE INTO kofi_payments VALUES(?,?,?,?,?)",
                       (transaction, xuid, currency, amount_minor, gold))
    if not saved.rowcount:
        return 0
    db.execute("INSERT INTO ledger(xuid, ref, delta, created) VALUES(?,?,?,?)",
               (xuid, "kofi:" + transaction, gold, now))
    return gold


def parse_kofi_webhook(raw, content_type, *, enabled):
    secret = os.environ.get("PSBOX_KOFI_VERIFICATION_TOKEN", "")
    if not enabled or not secret:
        raise LookupError
    if content_type.split(";", 1)[0].strip() != "application/x-www-form-urlencoded":
        raise ValueError
    event = json.loads(parse_qs(raw.decode("utf-8"), strict_parsing=True,
                               max_num_fields=4)["data"][0])
    if not isinstance(event, dict):
        raise ValueError
    token = event.get("verification_token")
    if not isinstance(token, str) or not compare_digest(token.encode(), secret.encode()):
        raise PermissionError
    return event


STRIPE_TEST_MIN = 100
STRIPE_TEST_MAX = 100000
STRIPE_GOLD_PER_REAL = 100


def stripe_live_configured():
    return (os.environ.get("PSBOX_STRIPE_LIVE_KEY", "").startswith(("rk_live_", "sk_live_"))
            and os.environ.get("PSBOX_STRIPE_LIVE_WEBHOOK_SECRET", "").startswith("whsec_")
            and os.environ.get("PSBOX_STRIPE_LIVE_RETURN_URL", "").startswith("https://"))


def audit_paused_stripe_live():
    if not stripe_live_configured() or stripe_checkout_enabled(True):
        return
    try:
        with closing(http.client.HTTPSConnection("api.stripe.com", timeout=6)) as connection:
            connection.request("GET", "/v1/checkout/sessions?limit=1", headers={
                "Authorization": "Bearer " + os.environ["PSBOX_STRIPE_LIVE_KEY"],
            })
            status = connection.getresponse().status
        print(f"Stripe live credential read check: HTTP {status}", flush=True)
    except (OSError, http.client.HTTPException):
        print("Stripe live credential read check: connection failed", flush=True)


def stripe_test_enabled():
    if stripe_live_configured() and os.environ.get("PSBOX_STRIPE_ALLOW_MIXED_MODES") != "1":
        return False
    return (os.environ.get("PSBOX_STRIPE_TEST_KEY", "").startswith("sk_test_")
            and os.environ.get("PSBOX_STRIPE_TEST_WEBHOOK_SECRET", "").startswith("whsec_"))


def stripe_checkout_enabled(live):
    if live:
        return stripe_live_configured() and os.environ.get("PSBOX_STRIPE_LIVE_ENABLED") == "1"
    return stripe_test_enabled()


def stripe_live_public():
    return os.environ.get("PSBOX_STRIPE_LIVE_PUBLIC") == "1"


def stripe_live_pilot_allows(xuid):
    pilot_xuid = os.environ.get("PSBOX_STRIPE_LIVE_PILOT_XUID", "")
    return bool(re.fullmatch(r"[0-9]{1,20}", pilot_xuid)) and xuid == pilot_xuid


def create_stripe_checkout(reference, amount_minor, *, live=False):
    mode = "LIVE" if live else "TEST"
    key = os.environ[f"PSBOX_STRIPE_{mode}_KEY"]
    return_url = os.environ.get(f"PSBOX_STRIPE_{mode}_RETURN_URL", "")
    if not stripe_checkout_enabled(live) or not return_url.startswith("https://"):
        raise LookupError
    fields = {
        "mode": "payment", "success_url": return_url, "cancel_url": return_url,
        "client_reference_id": reference,
        "line_items[0][quantity]": 1,
        "line_items[0][price_data][currency]": "brl",
        "line_items[0][price_data][unit_amount]": amount_minor,
        "line_items[0][price_data][product_data][name]": "PSBox Loft — apoio" if live else "PSBox Loft — apoio de teste",
    }
    with closing(http.client.HTTPSConnection("api.stripe.com", timeout=8)) as connection:
        connection.request("POST", "/v1/checkout/sessions", urlencode(fields), {
            "Authorization": "Bearer " + key,
            "Content-Type": "application/x-www-form-urlencoded",
            "Idempotency-Key": f"psbox-{mode.lower()}-{reference}",
        })
        response = connection.getresponse()
        if response.status != 200:
            raise OSError("Stripe Checkout failed")
        session = json.loads(response.read(65536))
    url = session.get("url", "")
    parsed = urlsplit(url)
    if (session.get("livemode") is not live or session.get("amount_total") != amount_minor
            or session.get("currency") != "brl" or parsed.scheme != "https"
            or parsed.netloc != "checkout.stripe.com"):
        raise OSError("Invalid Stripe test session")
    return url


def verify_stripe_event(raw, header, *, live=False):
    # Keep processing already-open live checkouts when checkout creation is paused.
    if not (stripe_live_configured() if live else stripe_test_enabled()):
        raise LookupError
    parts = [entry.strip().partition("=") for entry in header.split(",")]
    timestamps = [value for key, _, value in parts if key == "t"]
    if len(timestamps) != 1 or not re.fullmatch(r"[0-9]{1,12}", timestamps[0]):
        raise PermissionError
    timestamp = timestamps[0]
    if abs(int(time()) - int(timestamp)) > 300:
        raise PermissionError
    mode = "LIVE" if live else "TEST"
    secret = os.environ[f"PSBOX_STRIPE_{mode}_WEBHOOK_SECRET"].encode()
    signature = hmac_digest(secret, timestamp.encode() + b"." + raw, "sha256").hex()
    if not any(compare_digest(signature.encode(), value.encode()) for key, _, value in parts if key == "v1"):
        raise PermissionError
    event = json.loads(raw)
    if not isinstance(event, dict) or event.get("livemode") is not live:
        raise PermissionError
    return event


def reconcile_stripe_refund(db, intent, *, live=False, now=None):
    mode = "live" if live else "test"
    row = db.execute(f"""
        SELECT orders.xuid, orders.amount_minor, payments.reversed_minor, refunds.refunded_minor
        FROM stripe_{mode}_payments AS payments
        JOIN stripe_{mode}_orders AS orders ON orders.reference=payments.reference
        JOIN stripe_{mode}_refunds AS refunds ON refunds.payment_intent=payments.payment_intent
        WHERE payments.payment_intent=?
    """, (intent,)).fetchone()
    if not row:
        return 0
    xuid, paid, reversed_minor, refunded = row
    target = min(paid, refunded)
    if target <= reversed_minor:
        return 0
    now = int(time()) if now is None else now
    delta = (target - reversed_minor) * STRIPE_GOLD_PER_REAL // 100
    db.execute(f"UPDATE stripe_{mode}_payments SET reversed_minor=? WHERE payment_intent=?", (target, intent))
    db.execute("INSERT INTO ledger(xuid, ref, delta, created) VALUES(?,?,?,?)",
               (xuid, f"stripe-{mode}-refund:{intent}:{target}", -delta, now))
    return delta


def record_stripe_refund(db, charge, *, live=False, now=None):
    mode = "live" if live else "test"
    intent, refunded = charge.get("payment_intent"), charge.get("amount_refunded")
    if (charge.get("livemode") is not live or charge.get("currency") != "brl"
            or not isinstance(intent, str) or not re.fullmatch(r"pi_[A-Za-z0-9]+", intent)
            or type(refunded) is not int or not 0 < refunded <= STRIPE_TEST_MAX):
        return 0
    db.execute(f"""
        INSERT INTO stripe_{mode}_refunds VALUES(?,?)
        ON CONFLICT(payment_intent) DO UPDATE SET refunded_minor=max(refunded_minor, excluded.refunded_minor)
    """, (intent, refunded))
    return reconcile_stripe_refund(db, intent, live=live, now=now)


def credit_stripe_payment(db, event, *, live=False, now=None):
    mode = "live" if live else "test"
    if event.get("type") not in ("checkout.session.completed", "checkout.session.async_payment_succeeded"):
        return 0
    session = event["data"]["object"]
    session_id = session.get("id", "")
    if (session.get("livemode") is not live or session.get("mode") != "payment"
            or session.get("payment_status") != "paid" or session.get("currency") != "brl"
            or not isinstance(session_id, str) or not re.fullmatch(rf"cs_{mode}_[A-Za-z0-9]+", session_id)):
        return 0
    reference = session.get("client_reference_id")
    if not isinstance(reference, str):
        return 0
    row = db.execute(f"SELECT xuid,amount_minor,credited_session FROM stripe_{mode}_orders WHERE reference=?",
                     (reference,)).fetchone()
    if not row or row[2] or type(session.get("amount_total")) is not int or session["amount_total"] != row[1]:
        return 0
    if db.execute(f"SELECT 1 FROM stripe_{mode}_orders WHERE credited_session=?", (session_id,)).fetchone():
        return 0
    intent = session.get("payment_intent")
    if not isinstance(intent, str) or not re.fullmatch(r"pi_[A-Za-z0-9]+", intent):
        return 0
    if db.execute(f"SELECT 1 FROM stripe_{mode}_payments WHERE payment_intent=?", (intent,)).fetchone():
        return 0
    now = int(time()) if now is None else now
    db.execute(f"INSERT INTO stripe_{mode}_payments(payment_intent,reference) VALUES(?,?)", (intent, reference))
    gold = row[1] * STRIPE_GOLD_PER_REAL // 100
    db.execute(f"UPDATE stripe_{mode}_orders SET credited_session=? WHERE reference=?", (session_id, reference))
    db.execute("INSERT INTO ledger(xuid, ref, delta, created) VALUES(?,?,?,?)",
               (row[0], f"stripe-{mode}:{session_id}", gold, now))
    return gold - reconcile_stripe_refund(db, intent, live=live, now=now)


def prune_old_receipts(db, now, *, force=False):
    if not force and not _should_run_gc(db, "receipts", now):
        return
    cutoff = now - 604800
    db.execute("""
        DELETE FROM booster_receipts WHERE EXISTS (
            SELECT 1 FROM edit_receipts
            WHERE edit_receipts.xuid = booster_receipts.xuid
              AND edit_receipts.request_id = booster_receipts.request_id
              AND edit_receipts.created > 0 AND edit_receipts.created < ?
        )
    """, (cutoff,))
    db.execute("DELETE FROM edit_receipts WHERE created > 0 AND created < ?", (cutoff,))


def application(env, respond):
    path = env["PATH_INFO"]
    if path == "/healthz" and env["REQUEST_METHOD"] in ("GET", "HEAD"):
        respond("200 OK", [("Content-Type", "text/plain; charset=utf-8"), ("Cache-Control", "no-store")])
        return [b"" if env["REQUEST_METHOD"] == "HEAD" else b"ok"]
    if path in ("/v1/stripe/test-return", "/v1/stripe/return") and env["REQUEST_METHOD"] == "GET":
        respond("200 OK", [("Content-Type", "text/plain; charset=utf-8"), ("Cache-Control", "no-store")])
        return ["Checkout encerrado. Volte ao Loft para consultar o saldo.".encode()]
    if path == "/v1/stripe/status" and env["REQUEST_METHOD"] == "GET":
        respond("200 OK", [("Content-Type", "application/json"), ("Cache-Control", "no-store")])
        return [json.dumps({"liveConfigured": stripe_live_configured(),
                            "liveCheckoutEnabled": stripe_checkout_enabled(True),
                            "livePublic": stripe_checkout_enabled(True) and stripe_live_public(),
                            "livePilotRestricted": not stripe_live_public() and bool(re.fullmatch(r"[0-9]{1,20}",
                                os.environ.get("PSBOX_STRIPE_LIVE_PILOT_XUID", ""))),
                            "sandboxEnabled": stripe_test_enabled()}).encode()]
    stripe_live = path in ("/v1/stripe/checkout", "/v1/stripe/webhook")
    stripe_mode = "live" if stripe_live else "test"
    stripe_checkout = path in ("/v1/stripe/test-checkout", "/v1/stripe/checkout")
    linked_webhook = re.fullmatch(r"/v1/kofi/test-webhook/([A-Za-z0-9_-]{24})", path)
    if linked_webhook:
        path = "/v1/kofi/test-webhook"
    status, result = "200 OK", {}
    try:
        is_authed_get = env["REQUEST_METHOD"] == "GET" and path in ("/v1/daily-spin", "/v1/me")
        if not is_authed_get and (env["REQUEST_METHOD"] != "POST" or path not in ("/v1/session", "/v1/presence", "/v1/uno", "/v1/poker", "/v1/kart", "/v1/tcg", "/v1/tcg/online", "/v1/tcg/weekly-buy", "/v1/daily-spin", "/v1/feedback", "/v1/purchase", "/v1/edit", "/v1/kofi/test-link", "/v1/kofi/test-webhook", "/v1/kofi/webhook", "/v1/stripe/test-checkout", "/v1/stripe/test-webhook", "/v1/stripe/checkout", "/v1/stripe/webhook")):
            raise LookupError
        auth = env.get("HTTP_AUTHORIZATION", "")
        limit = 300000 if path == "/v1/kart" else 131072
        if is_authed_get:
            raw = b""
        elif env.get("CONTENT_LENGTH"):
            size = integer(int(env["CONTENT_LENGTH"]), 0, limit)
            raw = env["wsgi.input"].read(size) if size else b""
        else:
            raw = env["wsgi.input"].read(limit + 1)
            if len(raw) > limit:
                raise ValueError
        stripe_webhook = path in ("/v1/stripe/test-webhook", "/v1/stripe/webhook")
        webhook = path in ("/v1/kofi/test-webhook", "/v1/kofi/webhook")
        rates = kofi_rates()
        if stripe_webhook:
            payload = verify_stripe_event(raw, env.get("HTTP_STRIPE_SIGNATURE", ""), live=stripe_live)
        elif webhook:
            enabled = bool(rates) if path == "/v1/kofi/webhook" else os.environ.get("PSBOX_KOFI_TEST") == "1"
            payload = parse_kofi_webhook(raw, env.get("CONTENT_TYPE", ""), enabled=enabled)
        else:
            payload = json.loads(raw) if raw else {}
        if linked_webhook:
            payload["message"] = linked_webhook[1]
        if not isinstance(payload, dict):
            raise ValueError
        if path == "/v1/session":
            if not XBOX_SEMAPHORE.acquire(timeout=10):
                raise OSError("Xbox verification busy")
            try:
                xuid, gamertag = verify_xbox(auth)
            finally:
                XBOX_SEMAPHORE.release()
        elif not stripe_webhook and not webhook:
            if not auth.startswith("Bearer ") or len(auth) <= 7:
                raise PermissionError
        native_game = {"/v1/poker": "poker", "/v1/kart": "kart", "/v1/tcg": "tcg"}.get(path)
        is_native_settle = (
            (native_game in ("poker", "tcg") and {"match", "moves"} <= set(payload) <= {"match", "moves", "durationSeconds"})
            or (native_game == "kart" and {"match", "replay"} <= set(payload) <= {"match", "replay", "durationSeconds"})
        )
        settle_client_seconds = None
        db = open_db()
        try:
            if is_native_settle:
                token_digest = digest(auth[7:])
                pre_now = int(time())
                session_row = db.execute("SELECT xuid FROM sessions WHERE digest=? AND expires>?",
                                         (token_digest, pre_now)).fetchone()
                if not session_row:
                    raise PermissionError
                if not replay_rewards_available():
                    raise LookupError
                settle_client_seconds = parse_match_duration_payload(
                    payload, {"match", "replay"} if native_game == "kart" else {"match", "moves"}
                )
                settle_match, computed_reward = prepare_native_settlement(
                    db, native_game, session_row[0], pre_now, payload
                )
            with db:
                db.execute("BEGIN IMMEDIATE")
                now = int(time())
                if stripe_webhook and payload.get("type") == "charge.refunded":
                    result["reversed"] = record_stripe_refund(db, payload["data"]["object"], live=stripe_live, now=now)
                elif stripe_webhook:
                    result["credited"] = credit_stripe_payment(db, payload, live=stripe_live, now=now)
                elif path == "/v1/kofi/webhook":
                    result["credited"] = credit_kofi_payment(db, payload, rates, now=now)
                elif webhook:
                    result["credited"] = credit_kofi_test_event(db, payload, now, verified_webhook=True)["credited"]
                elif path == "/v1/session":
                    provision(db, xuid, now)
                    sess_plat, sess_sub, sess_stream, sess_game = parse_presence_meta(payload)
                    db.execute("""INSERT INTO admin_presence(
                                      xuid,gamertag,last_seen,activity,activity_since,match_id,
                                      platform,subscription,stream_game)
                                  VALUES(?,?,?, ?,?,NULL, ?,?,?)
                                  ON CONFLICT(xuid) DO UPDATE SET
                                      gamertag=COALESCE(excluded.gamertag,admin_presence.gamertag),
                                      last_seen=MAX(admin_presence.last_seen,excluded.last_seen),
                                      activity=CASE WHEN excluded.activity='streaming' THEN 'streaming' ELSE admin_presence.activity END,
                                      activity_since=CASE WHEN excluded.activity='streaming' THEN excluded.activity_since ELSE admin_presence.activity_since END,
                                      match_id=CASE WHEN excluded.activity='streaming' THEN NULL ELSE admin_presence.match_id END,
                                      platform=COALESCE(excluded.platform,admin_presence.platform),
                                      subscription=COALESCE(excluded.subscription,admin_presence.subscription),
                                      stream_game=CASE WHEN excluded.activity='streaming'
                                          THEN COALESCE(excluded.stream_game,admin_presence.stream_game)
                                          WHEN admin_presence.activity='streaming' THEN admin_presence.stream_game
                                          ELSE NULL END""",
                               (xuid, gamertag, now,
                                "streaming" if sess_stream else None, now if sess_stream else None,
                                sess_plat, sess_sub, sess_game))
                    token = secrets.token_urlsafe(32)
                    token_digest = digest(token)
                    record_user_platform(db, xuid, sess_plat,
                                         clean_app_version((payload or {}).get("appVersion")), now)
                    record_client_screen(db, xuid, now, payload, token_digest)
                    if _should_run_gc(db, "sessions", now):
                        db.execute("DELETE FROM sessions WHERE expires<=?", (now,))
                    db.execute("INSERT INTO sessions(digest, xuid, expires) VALUES(?,?,?)",
                               (token_digest, xuid, now + 3600))
                    db.execute("INSERT INTO session_presence(digest, last_seen) VALUES(?,?)",
                               (token_digest, now))
                    db.execute("""
                        DELETE FROM sessions WHERE xuid=? AND digest NOT IN (
                            SELECT digest FROM sessions WHERE xuid=? ORDER BY expires DESC, rowid DESC LIMIT 8
                        )
                    """, (xuid, xuid))
                    prune_old_receipts(db, now)
                    result["token"] = token
                else:
                    token_digest = digest(auth[7:])
                    row = db.execute("SELECT xuid, expires FROM sessions WHERE digest=? AND expires>?",
                                     (token_digest, now)).fetchone()
                    if not row:
                        raise PermissionError
                    xuid, session_expires = row
                    if abs((now + 3600) - session_expires) >= SESSION_REFRESH_SECONDS:
                        db.execute("UPDATE sessions SET expires=? WHERE digest=?", (now + 3600, token_digest))
                if not webhook and not stripe_webhook:
                    initial_state(db, xuid)
                    passive_today = None
                    if path == "/v1/presence":
                        passive_today = heartbeat(db, xuid, token_digest, now, payload)
                    if path == "/v1/uno":
                        uno_match(db, xuid, now, payload, result)
                    if is_native_settle:
                        finish_native_settlement(
                            db, native_game, xuid, now, pre_now, settle_match, computed_reward, result,
                            settle_client_seconds
                        )
                    elif path == "/v1/poker":
                        poker_match(db, xuid, now, payload, result)
                    elif path == "/v1/kart":
                        kart_match(db, xuid, now, payload, result)
                    elif path == "/v1/tcg":
                        tcg_match(db, xuid, now, payload, result)
                    if path == "/v1/uno" or native_game:
                        game = native_game or "uno"
                        match = result.get(game + "Match")
                        if match:
                            db.execute("""INSERT INTO admin_presence(xuid,activity,activity_since,match_id,stream_game)
                                          VALUES(?,?,?,?,NULL) ON CONFLICT(xuid) DO UPDATE SET
                                          activity=excluded.activity, activity_since=excluded.activity_since,
                                          match_id=excluded.match_id, stream_game=NULL""", (xuid, game, now, match))
                            db.execute("""INSERT INTO admin_activity(xuid,game,starts) VALUES(?,?,1)
                                          ON CONFLICT(xuid,game) DO UPDATE SET starts=starts+1""", (xuid, game))
                        elif "match" in payload:
                            db.execute("""UPDATE admin_presence SET activity=NULL,activity_since=NULL,match_id=NULL
                                          WHERE xuid=? AND match_id=?""", (xuid, payload["match"]))
                    if path == "/v1/edit":
                        prune_old_receipts(db, now)
                        if "feedback" in payload:
                            if not ({"feedback", "request_id"} <= set(payload) <= {"feedback", "request_id", "revision"}):
                                raise ValueError
                            try:
                                result["feedback"] = submit_feedback(
                                    db, xuid, payload["request_id"], payload["feedback"], now=now
                                )
                            except RateLimited as rl:
                                result["feedbackError"] = "rate_limit"
                                result["feedbackLimitScope"] = str(rl)
                        elif "dailySpin" in payload:
                            if (
                                not ({"dailySpin", "request_id"} <= set(payload) <= {"dailySpin", "request_id", "revision"})
                                or payload["dailySpin"] is not True
                            ):
                                raise ValueError
                            result["dailySpinResult"] = perform_daily_spin(
                                db, xuid, payload["request_id"], now=now
                            )
                        else:
                            pulls = edit_account(db, xuid, payload, now=now)
                            if pulls is not None:
                                result["boosterPulls"] = pulls
                            if "sale" in payload:
                                result["saleGold"] = db.execute("SELECT delta FROM ledger WHERE xuid=? AND ref=?",
                                    (xuid, "sale:" + payload["request_id"])).fetchone()[0]
                            if "weeklyCard" in payload:
                                wrow = db.execute(
                                    "SELECT week_key, slot, card, price FROM tcg_weekly_purchases WHERE xuid=? AND request_id=?",
                                    (xuid, payload["request_id"]),
                                ).fetchone()
                                if wrow:
                                    result["weeklyPurchase"] = dict(
                                        weekKey=wrow[0], slot=wrow[1], card=wrow[2], price=wrow[3]
                                    )
                    if path == "/v1/daily-spin" and not is_authed_get:
                        if not set(payload).issubset({"dailySpin", "request_id", "requestId", "revision"}) or (
                            "request_id" in payload and "requestId" in payload
                        ):
                            raise ValueError
                        if "dailySpin" in payload and payload["dailySpin"] is not True:
                            raise ValueError
                        req_id = payload.get("request_id") if "request_id" in payload else payload.get("requestId", "")
                        result["dailySpinResult"] = perform_daily_spin(db, xuid, req_id, now=now)
                    if path == "/v1/feedback":
                        if "request_id" in payload and "requestId" in payload:
                            raise ValueError
                        req_id = payload.get("request_id") if "request_id" in payload else payload.get("requestId", "")
                        result["feedback"] = submit_feedback(db, xuid, req_id, payload, now=now)
                    if path == "/v1/tcg/weekly-buy":
                        allowed_keys = {"slot", "request_id"} | {"slot", "requestId"} | {"slot", "weekKey", "request_id"} | {"slot", "weekKey", "requestId"}
                        if not ({"slot"} < set(payload) <= allowed_keys) or ("request_id" in payload and "requestId" in payload):
                            raise ValueError
                        req_id = payload.get("request_id") if "request_id" in payload else payload.get("requestId", "")
                        result["weeklyPurchase"] = buy_weekly_card(
                            db, xuid, req_id, payload.get("slot"), week_key=payload.get("weekKey"), now=now
                        )
                    if path == "/v1/purchase":
                        purchase(db, xuid, payload.get("item"), payload.get("request_id", ""), now=now)
                    if is_authed_get and path == "/v1/daily-spin":
                        spin_status = daily_spin_status(db, xuid, now=now)
                        result.update(xuid=xuid, **spin_status, dailySpin=spin_status)
                    elif stripe_checkout:
                        if not stripe_checkout_enabled(stripe_live) or (stripe_live and not (stripe_live_public() or stripe_live_pilot_allows(xuid))):
                            raise LookupError
                        request_id = payload.get("request_id", "")
                        if not isinstance(request_id, str) or not re.fullmatch(r"[a-f0-9]{32}", request_id):
                            raise ValueError
                        amount_minor = payload.get("amountMinor")
                        if type(amount_minor) is not int or not STRIPE_TEST_MIN <= amount_minor <= STRIPE_TEST_MAX:
                            raise ValueError
                        if stripe_live and not stripe_live_public() and amount_minor != 100:
                            raise ValueError
                        if balance(db, xuid) < 0:
                            raise Conflict
                        reference = digest(xuid + ":" + request_id)
                        existing = db.execute(f"SELECT amount_minor,credited_session FROM stripe_{stripe_mode}_orders WHERE reference=?",
                                              (reference,)).fetchone()
                        if existing and (existing[0] != amount_minor or existing[1]):
                            raise Conflict
                        db.execute(f"INSERT OR IGNORE INTO stripe_{stripe_mode}_orders VALUES(?,?,?,NULL)",
                                   (reference, xuid, amount_minor))
                    elif path == "/v1/kofi/test-link":
                        if os.environ.get("PSBOX_KOFI_TEST") != "1":
                            raise LookupError
                        result["linkCode"] = create_kofi_test_link(db, xuid, now)
                    elif path == "/v1/tcg/online":
                        pres = db.execute("SELECT gamertag FROM admin_presence WHERE xuid=?", (xuid,)).fetchone()
                        online_gt = (clean_gamertag(pres[0]) if pres and pres[0] else None) or clean_gamertag(payload.get("gamertag")) or f"Duelist {xuid[-4:]}"
                        result = handle_tcg_online(db, xuid, online_gt, payload, now)
                        result.setdefault("xuid", xuid)
                    else:
                        result.update(snapshot(db, xuid, now=now, passive_today=passive_today))
                        if stripe_test_enabled():
                            result["stripeTestCheckout"] = True
                        if stripe_checkout_enabled(True) and (stripe_live_public() or stripe_live_pilot_allows(xuid)):
                            result["stripeLiveCheckout"] = True
                            result["stripeLivePilot"] = not stripe_live_public()
                        if rates and os.environ.get("PSBOX_KOFI_VERIFICATION_TOKEN"):
                            result["kofiLinkCode"] = kofi_link(db, xuid)
        finally:
            db.close()
        if stripe_checkout:
            result = {"xuid": xuid, "amountMinor": amount_minor,
                      "checkoutUrl": create_stripe_checkout(reference, amount_minor, live=True) if stripe_live
                      else create_stripe_checkout(reference, amount_minor)}
    except KofiTestValidation as error:
        print(f"Ko-fi test webhook rejected: {error}", file=sys.stderr, flush=True)
        status, result = "400 Bad Request", {"error": str(error)}
    except RateLimited as rl:
        status, result = "429 Too Many Requests", {"error": "rate_limit", "scope": str(rl)}
    except KeyError:
        status = "400 Bad Request"
    except LookupError:
        status = "404 Not Found"
    except PermissionError:
        status = "401 Unauthorized"
    except Forbidden as fb:
        status, result = "403 Forbidden", {"error": str(fb) or "403 Forbidden"}
    except Conflict:
        status = "409 Conflict"
    except (ValueError, TypeError):
        status = "400 Bad Request"
    except (sqlite3.Error, OSError, http.client.HTTPException):
        status = "503 Service Unavailable"
    respond(status, [("Content-Type", "application/json"), ("Cache-Control", "no-store")])
    err_body = {"error": result.get("error", status)}
    if "scope" in result:
        err_body["scope"] = result["scope"]
    return [json.dumps(result if status.startswith("200") else err_body).encode()]


def import_legacy_loft(db, xuid, source):
    source_digest = hashlib.sha256(source).hexdigest()
    previous = db.execute("SELECT source_digest FROM legacy_loft_imports WHERE xuid=?", (xuid,)).fetchone()
    if previous:
        if previous[0] != source_digest:
            raise ValueError("A different legacy profile was already imported")
        return False
    profile = json.loads(source)
    initial_state(db, xuid)
    before = snapshot(db, xuid)
    tcg = profile["tcgProfile"]

    def furniture_key(item):
        colors = [item.get(name, 0) for name in ("primaryColor", "secondaryColor")]
        primary, secondary = [f"#{c & 255:02X}{(c >> 8) & 255:02X}{(c >> 16) & 255:02X}" if c else ""
                              for c in colors]
        tint = (primary or "-") + ":" + secondary if secondary else primary
        return item["catalogId"] + ("@" + tint if tint else "")

    def card_key(card):
        return card["id"] + ("@fullart" if card.get("fullArt") else "@foil" if card.get("foil") else "")

    placement_keys = Counter(furniture_key(item) for item in profile["placedItems"])
    current_unplaced = Counter(before["inventory"])
    current_unplaced.subtract(row["item"] for row in before["placements"])
    inventory = {key: max(before["inventory"].get(key, 0),
                          max(current_unplaced[key], profile["inventory"].get(key, 0)) + placement_keys[key])
                 for key in current_unplaced.keys() | profile["inventory"].keys() | placement_keys.keys()}
    cards = dict(before["collection"])
    for entry in tcg["collection"]:
        key = card_key(entry)
        cards[key] = max(cards.get(key, 0), entry["count"])

    recovered_decks = []
    for deck in tcg["decks"]:
        order = [card_key(card) for card in deck["cards"]]
        recovered_decks.append({"name": deck["name"], "cards": dict(Counter(order)), "order": order})
    for existing in before["decks"]:
        if not existing["cards"] or (existing["slot"] == 0 and existing["cards"] == CATALOG["starter_deck"]):
            continue
        if any(deck["name"] == existing["name"] and deck["cards"] == existing["cards"]
               for deck in recovered_decks):
            continue
        slot = next((i for i, deck in enumerate(recovered_decks) if not deck["cards"]), None)
        if slot is None:
            raise ValueError("No free slot for an existing deck")
        recovered_decks[slot] = existing

    revision, raw_state = db.execute("SELECT revision,state FROM room_edits WHERE xuid=?", (xuid,)).fetchone()
    state = json.loads(raw_state)
    state["placements"] = [
        dict(instance=item["uid"], item=furniture_key(item), x=item["tx"], y=item["ty"],
             rot=item["rot"], surface=item.get("parentUid") if item.get("onSurface") else None)
        for item in profile["placedItems"]
    ]
    state["style"] = dict(profile["roomStyle"], roomLightOn=profile["wallet"]["roomLightOn"])
    state["activeDeck"] = tcg["activeDeckIdx"]
    state["deckOrders"] = [deck.get("order") for deck in recovered_decks]
    db.execute("INSERT INTO legacy_loft_imports VALUES(?,?,?)", (xuid, source_digest, json.dumps(before)))
    db.execute("DELETE FROM inventory WHERE xuid=?", (xuid,))
    db.executemany("INSERT INTO inventory VALUES(?,?,?)",
                   [(xuid, key, count) for key, count in inventory.items() if count > 0])
    db.execute("DELETE FROM collection WHERE xuid=?", (xuid,))
    db.executemany("INSERT INTO collection VALUES(?,?,?)", [(xuid, key, count) for key, count in cards.items()])
    db.execute("DELETE FROM decks WHERE xuid=?", (xuid,))
    db.executemany("INSERT INTO decks VALUES(?,?,?,?)",
                   [(xuid, slot, deck["name"], json.dumps(deck["cards"])) for slot, deck in enumerate(recovered_decks)])
    db.execute("UPDATE room_edits SET revision=?,state=? WHERE xuid=?", (revision + 1, json.dumps(state), xuid))
    return True


def run_configured_legacy_import(db):
    xuid = os.environ.get("PSBOX_LOFT_LEGACY_XUID", "")
    if not xuid:
        return
    source = Path("/app/loft-legacy-import.json").read_bytes()
    if (not re.fullmatch(r"[0-9]{1,20}", xuid) or
            not compare_digest(hashlib.sha256(source).hexdigest(), os.environ.get("PSBOX_LOFT_LEGACY_SHA256", ""))):
        raise ValueError("Legacy profile target or checksum is invalid")
    db.execute("PRAGMA foreign_keys=ON")
    with db:
        db.execute("BEGIN IMMEDIATE")
        if not db.execute("SELECT 1 FROM accounts WHERE xuid=?", (xuid,)).fetchone():
            raise ValueError("Legacy profile target account has not been provisioned")
        applied = import_legacy_loft(db, xuid, source)
    print("Loft legacy import: " + ("applied" if applied else "already applied"), flush=True)


def grant_set01_cards(db, xuid, *, include_fullart=True):
    if not re.fullmatch(r"[1-9][0-9]{0,19}", xuid):
        raise ValueError("Invalid XUID")
    db.execute("PRAGMA foreign_keys=ON")
    with db:
        db.execute("BEGIN IMMEDIATE")
        now = int(time())
        provision(db, xuid, now)
        initial_state(db, xuid)
        receipt = "admin:grant_set01_v1"
        if db.execute("SELECT 1 FROM ledger WHERE xuid=? AND ref=?", (xuid, receipt)).fetchone():
            return False
        targets = []
        for card_id, _rarity, _basic, has_full_art in CATALOG["booster"]["cards"]:
            targets.append(card_id)
            if include_fullart and has_full_art:
                targets.append(f"{card_id}@fullart")
        db.executemany(
            """INSERT INTO collection VALUES(?,?,1) ON CONFLICT(xuid,card)
               DO UPDATE SET quantity=MAX(collection.quantity, 1)""",
            [(xuid, key) for key in targets],
        )
        db.execute("INSERT INTO ledger(xuid, ref, delta, created) VALUES(?,?,0,?)", (xuid, receipt, now))
        db.execute("UPDATE room_edits SET revision=revision+1 WHERE xuid=?", (xuid,))
    return True


if __name__ == "__main__":
    with closing(open_db()) as database:
        if sys.argv[1:] == ["kofi-test"]:
            if os.environ.get("PSBOX_KOFI_TEST") != "1":
                sys.exit("Ko-fi test mode is disabled")
            try:
                event = json.load(sys.stdin)
                with database:
                    database.execute("BEGIN IMMEDIATE")
                    result = credit_kofi_test_event(database, event, int(time()))
                print(json.dumps(result))
            except (ValueError, TypeError, KeyError, Conflict) as error:
                sys.exit(str(error))
        elif len(sys.argv) == 3 and sys.argv[1] == "grant-set01":
            applied = grant_set01_cards(database, sys.argv[2])
            print("Loft Set #01 grant: " + ("applied" if applied else "already applied"), flush=True)
        elif not sys.argv[1:]:
            init_db(database)
            run_configured_legacy_import(database)
            owner_grant_xuid = os.environ.get("PSBOX_LOFT_OWNER_GRANT_SET01_XUID", "").strip()
            if owner_grant_xuid:
                applied = grant_set01_cards(database, owner_grant_xuid)
                print("Loft owner Set #01 grant: " + ("applied" if applied else "already applied"), flush=True)
            audit_paused_stripe_live()
        else:
            sys.exit("Usage: economy.py [kofi-test | grant-set01 <xuid>]")
