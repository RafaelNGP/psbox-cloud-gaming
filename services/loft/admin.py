"""Private Loft operations UI. Run as a separate WSGI service."""
import base64
import binascii
from contextlib import closing
from datetime import datetime, timezone
from functools import lru_cache
import hashlib
from html import escape
from hmac import compare_digest, digest
import json
import os
from pathlib import Path
import re
import secrets
import sqlite3
from time import time
from urllib.parse import parse_qs, urlencode

from economy import (CATALOG, MAX_SHOP_PRICE, PASSIVE_DAILY_GOLD_CAP, STARTER_AVATAR,
                     balance, describe_ledger_ref, passive_gold_today, shop_hidden_items, shop_price_overrides)
import admin_avatar
from admin_avatar import portrait, portrait_layers, render_data_uri
from admin_i18n import language, select_language, tr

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


def connect(write=False):
    path = Path(os.environ["PSBOX_ECONOMY_DB"]).resolve().as_uri()
    # Prefer the player API if a write transaction is already in progress.
    db = sqlite3.connect(path + ("?mode=rw" if write else "?mode=ro"), uri=True, timeout=0 if write else 2)
    try:
        db.row_factory = sqlite3.Row
        db.execute("PRAGMA foreign_keys=ON")
        db.execute("PRAGMA busy_timeout=" + ("0" if write else "2000"))
        if write:
            db.execute("PRAGMA synchronous=NORMAL")
        db.execute("PRAGMA temp_store=MEMORY")
        db.execute("PRAGMA cache_size=-4000")
        return db
    except Exception:
        db.close()
        raise


@lru_cache(maxsize=128)
def _read_cached_bytes(resolved_path):
    return Path(resolved_path).read_bytes()


def static_asset_bytes(path):
    if not path.is_file():
        raise LookupError
    return _read_cached_bytes(str(path.resolve()))


@lru_cache(maxsize=8)
def _card_options_html(_lang):
    return "".join(f'<option value="{key}">{escape(label_card(key))} ({key})</option>' for key in CARDS)


def label_card(card):
    key = card.split("@", 1)[0]
    variant = CARDS.get(card, "")
    return tr(CARD_NAMES.get(key, key)) + (f" · {tr(variant)}" if variant else "")


def timestamp(value):
    return datetime.fromtimestamp(value, timezone.utc).strftime("%d/%m/%Y %H:%M:%S") if value else "—"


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


def _has_table(db, name):
    return bool(db.execute("SELECT 1 FROM sqlite_master WHERE type='table' AND name=?", (name,)).fetchone())


def _schema_caps(db):
    has_pres, has_act, has_rooms, has_fb = db.execute(
        """SELECT
             (SELECT COUNT(*) FROM pragma_table_info('admin_presence') WHERE name='platform'),
             (SELECT COUNT(*) FROM pragma_table_info('admin_activity') WHERE name='finishes'),
             (SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name='room_edits'),
             (SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name='player_feedback')"""
    ).fetchone()
    return bool(has_pres), bool(has_act), bool(has_rooms), bool(has_fb)


@lru_cache(maxsize=1024)
def _layers_from_avatar_json(raw_json):
    if raw_json:
        try:
            parsed = json.loads(raw_json)
            if isinstance(parsed, dict):
                return portrait_layers({**STARTER_AVATAR, **parsed})
        except ValueError:
            pass
    return portrait_layers(STARTER_AVATAR)


def avatar_data_uri_from_json(raw_json):
    return render_data_uri(_layers_from_avatar_json(raw_json), str(admin_avatar.SPRITES))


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
    if is_active_streaming(row, now):
        stream_game = row["stream_game"] if "stream_game" in row.keys() else None
        label = f'{tr("Transmitindo")}: {escape(stream_game)}' if stream_game else escape(tr("Transmitindo"))
        return '<span class="state online">Online</span>', f'<span class="badge live">● {label}</span>'
    game = row["activity"]
    if game in GAMES and (row["activity_since"] or 0) >= now - 600:
        return '<span class="state online">Online</span>', GAMES[game] + " · " + tr("estimado")
    return '<span class="state online">Online</span>', tr("Chilling") + " · " + tr("estimado")


def table(headers, rows, empty="Nenhum registro."):
    if not rows:
        return f'<p class="muted">{tr(empty)}</p>'
    head = "".join(f"<th>{tr(value)}</th>" for value in headers)
    body = "".join("<tr>" + "".join(f"<td>{value}</td>" for value in row) + "</tr>" for row in rows)
    return f'<div class="table"><table><thead><tr>{head}</tr></thead><tbody>{body}</tbody></table></div>'


def page(title, content, *, refresh_seconds=None):
    title = tr(title)
    refresh = f'<meta http-equiv="refresh" content="{refresh_seconds}">' if refresh_seconds else ""
    return f'''<!doctype html><html lang="{language.get()}"><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">{refresh}
<title>{title} · PSBox Loft</title><link rel="stylesheet" href="/estilo.css">
<header><a href="/">PSBox Loft</a><nav><a href="/">{tr("Contas")}</a> · <a href="/feedback">{tr("Feedbacks")}</a> · <a href="/loja">{tr("Preços da loja")}</a> · <a href="/relatorios">{tr("Relatórios de falha")}</a></nav></header>
<main><h1>{title}</h1>{content}</main></html>'''


def card_activity(row, now):
    last_seen = row["last_seen"]
    if not last_seen or now - last_seen > 60:
        seen = f' · {escape(tr("visto %1").replace("%1", timestamp(last_seen)))}' if last_seen else ""
        return False, f'<span class="state">Offline{seen}</span>'
    if is_active_streaming(row, now):
        stream_game = row["stream_game"] if "stream_game" in row.keys() else None
        label = f'{tr("Transmitindo")}: {escape(stream_game)}' if stream_game else escape(tr("Transmitindo"))
        return True, f'<span class="badge live">● {label}</span>'
    game = row["activity"]
    if game in GAMES and (row["activity_since"] or 0) >= now - 600:
        playing = escape(tr("Jogando %1").replace("%1", GAMES[game]))
        return True, f'<span class="online account-live">● {playing}</span>'
    return True, f'<span class="online account-live">● {escape(tr("No Loft"))}</span>'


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
    has_telemetry, has_act_telemetry, has_rooms, has_feedback = _schema_caps(db)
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
    plat_expr = "COALESCE(p.platform,'')" if has_telemetry else "''"
    sub_expr = "COALESCE(p.subscription,'')" if has_telemetry else "''"
    avatar_col = (
        "CASE WHEN json_valid(r.state) THEN json_extract(r.state, '$.avatarConfig') END AS avatar_json"
        if has_rooms else "NULL AS avatar_json"
    )
    avatar_join = "LEFT JOIN room_edits r USING (xuid)" if has_rooms else ""
    rows = db.execute(
        f"""SELECT a.xuid,p.gamertag,p.last_seen,p.seconds,p.activity,p.activity_since,
                   {telemetry_cols},
                   COALESCE(g.gold, 0) AS gold,
                   {avatar_col}
            FROM accounts a
            LEFT JOIN admin_presence p USING (xuid)
            LEFT JOIN (SELECT xuid, COALESCE(SUM(delta), 0) AS gold FROM ledger GROUP BY xuid) g USING (xuid)
            {avatar_join}
            WHERE (?='' OR instr(lower(COALESCE(p.gamertag,'')), lower(?))>0
                        OR instr(a.xuid,?)>0)
              AND (?='todos'
                   OR (?='online' AND COALESCE(p.last_seen,0)>=?)
                   OR (?='streaming' AND COALESCE(p.last_seen,0)>=? AND p.activity='streaming' AND COALESCE(p.activity_since,0)>=?)
                   OR (?='offline' AND COALESCE(p.last_seen,0)<?))
              AND (?='todos'
                   OR (?='sem-plataforma' AND {plat_expr}='')
                   OR {plat_expr}=?)
              AND (?='todas'
                   OR (?='sem-assinatura' AND {sub_expr}='')
                   OR {sub_expr}=?)
            ORDER BY CASE WHEN COALESCE(p.last_seen,0)>=? THEN 0 ELSE 1 END,
                     COALESCE(p.last_seen,0) DESC,
                     a.xuid""",
        (search, search, search,
         view, view, now - 60, view, now - 60, now - 600, view, now - 60,
         plat_filter, plat_filter, plat_filter,
         sub_filter, sub_filter, sub_filter,
         now - 60),
    ).fetchall()
    cards_html = []
    for row in rows:
        xuid = row["xuid"]
        is_online, activity_html = card_activity(row, now)
        avatar_uri = avatar_data_uri_from_json(row["avatar_json"])
        gamertag = escape(row["gamertag"] or xuid)
        plat_html = (
            platform_badge(row["platform"])
            if row["platform"]
            else f'<span class="badge">{escape(tr("Sem plataforma"))}</span>'
        )
        sub_html = f' {subscription_badge(row["subscription"])}' if row["subscription"] else ""
        gold = row["gold"]
        gold_val = f"{gold:+,}" if gold < 0 else f"{gold:,}"
        online_cls = " is-online" if is_online else ""
        cards_html.append(
            f'<a class="account-card{online_cls}" href="/usuarios/{xuid}">'
            f'<img src="{avatar_uri}" width="64" height="64" alt="" decoding="async">'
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
    credits = db.execute("""SELECT l.xuid,p.gamertag,l.ref,l.delta,l.created
                            FROM ledger l LEFT JOIN admin_presence p USING (xuid)
                            WHERE l.delta>=100 AND l.ref!='starter'
                            ORDER BY l.created DESC LIMIT 20""").fetchall()
    large_credits = [(timestamp(row["created"]),
                      f'<a href="/usuarios/{row["xuid"]}#gold">{escape(row["gamertag"] or row["xuid"])}</a>',
                      escape(tr(describe_ledger_ref(row["ref"]))), f'<strong class="attention">+{row["delta"]:,}</strong>')
                     for row in credits]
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
<section><h2>{tr("Contas")}</h2>
<form class="filters" method="get" action="/"><label>{tr("Gamertag ou XUID")} <input name="q" value="{escape(search)}" maxlength="64"></label>
<label>{tr("Plataforma")} <select name="plataforma">{plat_options}</select></label>
<label>{tr("Assinatura")} <select name="assinatura">{sub_options}</select></label>
<label>{tr("Presença")} <select name="status">{options}</select></label><button>{tr("Buscar")}</button></form>
<p class="muted">{tr("A presença do PSBox expira após 60 s. Chilling indica ausência de partida recente (até 10 min). Horários em UTC.")}</p>
{accounts_block}</section>
<section><h2>{tr("Créditos recentes de 100 Gold ou mais")}</h2>
{table(("Data UTC", "Conta", "Origem", "Variação"), large_credits)}</section>""", refresh_seconds=60)


def avatar_config(db, xuid):
    if not db.execute("SELECT 1 FROM sqlite_master WHERE type='table' AND name='room_edits'").fetchone():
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
    gold = balance(db, xuid)
    passive_today = passive_gold_today(db, xuid, now)
    ledger = db.execute("""SELECT rowid,ref,delta,created FROM ledger
                           WHERE xuid=? AND delta!=0 AND rowid<?
                           ORDER BY rowid DESC LIMIT ?""",
                        (xuid, int(query.get("antes", [str(1 << 62)])[0]), PAGE_SIZE + 1)).fetchall()
    ledger_rows = []
    for item in ledger[:PAGE_SIZE]:
        ref, delta = item["ref"], item["delta"]
        source = tr("Tempo online") if ref.startswith("presence:") else tr(describe_ledger_ref(ref))
        delta_class = "attention" if delta >= 100 else "positive" if delta > 0 else ""
        ledger_rows.append((timestamp(item["created"]), escape(source), f'<code>{escape(ref)}</code>',
                            f'<strong class="{delta_class}">{delta:+,}</strong>'))
    more = f'<p><a href="?antes={ledger[PAGE_SIZE-1]["rowid"]}#gold">Transações anteriores →</a></p>' if len(ledger) > PAGE_SIZE else ""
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
    streaming_secs = row["streaming_seconds"] if "streaming_seconds" in row_keys else 0
    user_game_stats = _minigame_stats(db, xuid)
    user_feedback_html = user_feedback_section(db, xuid, password)
    return page(name, f"""
<p><a href="/">{tr("← Todas as contas")}</a></p>
<section class="profile"><img src="/usuarios/{xuid}/avatar.png" alt="{tr('Avatar do Loft')}" width="128" height="128">
<div><p>{presence} · {game}</p>
<p class="profile-meta">{tr("Plataforma")}: {platform_badge(user_plat)} · {tr("Assinatura")}: {subscription_badge(user_sub)}</p>
<p class="muted">XUID {xuid} · {tr("Último sinal")} {timestamp(row["last_seen"])} UTC</p>
<div class="metrics"><div><strong>{gold:,}</strong><span>Gold</span></div>
<div><strong>{passive_today:,} / {PASSIVE_DAILY_GOLD_CAP:,}</strong><span>{tr("Gold passivo hoje (UTC)")}</span></div>
<div><strong>{duration(row["seconds"])}</strong><span>{tr("Tempo online observado")}</span></div>
<div><strong>{duration(streaming_secs)}</strong><span>{tr("Tempo em transmissão")}</span></div>
<div><strong>{len(cards)}</strong><span>{tr("Cartas e variantes distintas")}</span></div></div></div></section>
<section id="minigames"><h2>{tr("Minigames")}</h2>{minigame_telemetry_table(user_game_stats)}</section>
<section id="ajustes"><h2>{tr("Ajuste de suporte")}</h2>{result}
<form method="post" action="/usuarios/{xuid}/ajuste" class="adjust">
<input type="hidden" name="request_id" value="{request_id}"><input type="hidden" name="csrf" value="{csrf}">
<label>{tr("Crédito")} <select name="card"><option value="">Gold</option>{options}</select></label>
<label>{tr("Quantidade")} <input required type="number" name="amount" min="1" max="1000000"></label>
<label>{tr("Motivo")} <input required name="reason" minlength="3" maxlength="240"></label>
<button>{tr("Aplicar ajuste positivo")}</button></form>
{table(("Data UTC", "Ajuste", "Motivo"), audit_rows, "Nenhum ajuste manual registrado.")}</section>
{user_feedback_html}
<section id="gold"><h2>{tr("Histórico de Gold")}</h2><p class="muted">{tr("Créditos individuais de pelo menos 100 Gold aparecem destacados para revisão.")}</p>
{table(("Data UTC", "Origem", "Referência", "Variação"), ledger_rows)}{more}</section>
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


def shop_token(password, request_id, version):
    return digest(password, f"shop-price:{request_id}:{version}".encode(), "sha256").hex()


def visibility_token(password, item, action):
    return digest(password, f"shop-visibility:{item}:{action}".encode(), "sha256").hex()


def shop_page(db, query, password):
    search = query.get("busca", [""])[0].strip()[:80]
    prices = shop_price_overrides(db)
    hidden_items = shop_hidden_items(db)
    versions = dict(db.execute("SELECT item, MAX(id) FROM shop_price_changes GROUP BY item"))
    columns = {False: [], True: []}
    search_field = f'<input type="hidden" name="busca" value="{escape(search)}">'
    for item, default in sorted(CATALOG["prices"].items()):
        original = SHOP_NAMES.get(item, item)
        label = tr(original)
        description = tr(SHOP_DESCRIPTIONS.get(item, ""))
        if search.casefold() not in f"{item} {label} {original}".casefold():
            continue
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
<script src="/loja.js" defer></script>
<section id="shop-history"><h2>{tr("Histórico de alterações")}</h2>
{table(("Data UTC", "Item", "Anterior", "Novo"), log)}</section>''')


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
    path = Path(os.environ["PSBOX_ECONOMY_DB"]).parent / "bug-reports" / "summary.json"
    with path.open("rb") as source:
        raw = source.read(768 * 1024 + 1)
    if len(raw) > 768 * 1024:
        raise ValueError
    summary = json.loads(raw)
    if not isinstance(summary["generated_at"], int) or not isinstance(summary["groups"], list) or len(summary["groups"]) > 200:
        raise ValueError
    return summary


def report_group_id(group):
    fields = ("platform", "release", "kind", "stage", "context")
    return hashlib.sha256(json.dumps([group[key] for key in fields]).encode()).hexdigest()


def report_token(password, group_id):
    return digest(password, f"report-triage:{group_id}".encode(), "sha256").hex()


def select_options(choices, selected):
    return "".join(f'<option value="{key}"{" selected" if key == selected else ""}>{tr(label)}</option>'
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
<p><a href="/relatorios?estado=all">Voltar aos relatórios</a> ·
<a href="{base}/baixar">Baixar xcloud.log completo</a></p>
<p class="muted">Ocorrência <code>{occurrence}</code></p>
<form class="filters" action="{base}">
<label>Buscar no log <input name="q" maxlength="160" value="{escape(term)}"></label>
<button>Buscar</button> <a href="{base}">Limpar</a>
</form>
<p>{matched} linhas encontradas · Página {requested_page} · {' · '.join(navigation)}</p>
<div class="table"><pre>{lines}</pre></div>""")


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
        if db.execute("SELECT 1 FROM sqlite_master WHERE type='table' AND name='bug_report_triage'").fetchone():
            ids = [report_group_id(group) for group in summary["groups"]]
            if ids:
                placeholders = ",".join("?" for _ in ids)
                overrides = {row["group_id"]: row for row in db.execute(
                    f"SELECT * FROM bug_report_triage WHERE group_id IN ({placeholders})", ids)}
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
    rows = []
    for group in sorted(summary["groups"], key=keys[order]):
        group_id = report_group_id(group)
        meta = overrides.get(group_id)
        current_state, current_category, custom_title, note = (
            (meta["state"], meta["category"], meta["title"], meta["note"]) if meta else ("open", "", "", ""))
        if state != "all" and current_state != state or category != "all" and current_category != category:
            continue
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
        full_logs = []
        for path in sorted(report_log_directory(group_id).glob("*.log"), reverse=True):
            if not re.fullmatch(r"[a-f0-9]{32}", path.stem):
                continue
            href = f"/relatorios/log/{group_id}/{path.stem}"
            date_label = timestamp(int(path.stat().st_mtime))
            full_logs.append(f'<li><a href="{href}">Abrir xcloud.log completo</a> · {date_label} UTC</li>')
        attachments = ("<ul>" + "".join(full_logs) + "</ul>") if full_logs else ""
        caption = f"<strong>{escape(custom_title)}</strong><br>" if custom_title else ""
        rows.append((
            caption + escape(group["platform"]) + " · " + escape(group["release"]),
            " · ".join(escape(group[key]) for key in ("kind", "stage", "context")),
            str(group["occurrences"]), timestamp(group["first_seen"]), timestamp(group["last_seen"]),
            tr(REPORT_STATES[current_state]) + "<br>" + tr(REPORT_CATEGORIES[current_category]) + (attachments or original_log or trace) + edit,
        ))
    filters = f'''<form class="filters" action="/relatorios">
<label>{tr("Estado")} <select name="estado">{select_options({"all": "Todos", **REPORT_STATES}, state)}</select></label>
<label>{tr("Classificação")} <select name="categoria">{select_options({"all": "Todas", **REPORT_CATEGORIES}, category)}</select></label>
<label>{tr("Ordenar por")} <select name="ordem">{select_options(REPORT_ORDER, order)}</select></label>
<button>{tr("Aplicar filtros")}</button></form>'''
    stale = f'<p class="muted">{tr("Resumo desatualizado.")}</p>' if now - date > 60 else ""
    limit = f'<p class="muted">{tr("Exibindo os 200 grupos mais recentes.")}</p>' if summary.get("truncated") else ""
    headers = ("Plataforma", "Diagnóstico", "Ocorrências", "Primeiro registro", "Último registro", "Triagem")
    return page(title, f'<p class="muted">{tr("Últimos 30 dias")} · {updated} UTC</p>' + stale + limit + filters +
                table(headers, rows, "Nenhum relatório para os filtros selecionados."))


def update_report_triage(form, password):
    group_id = form["id"]
    if not re.fullmatch(r"[a-f0-9]{64}", group_id) or not compare_digest(form["csrf"], report_token(password, group_id)):
        return False
    if (form["action"] not in {"save", *REPORT_STATES} or form["category"] not in REPORT_CATEGORIES or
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
        + table(("Data UTC", "Plataforma", "Categoria", "Mensagem", "Estado"), rows, "Nenhum feedback enviado.")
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
            ("Data UTC", "Conta", "Plataforma", "Categoria", "Mensagem", "Estado"),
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


def handle_request(env, respond):
    def reply(status, body=b"", kind="text/html; charset=utf-8", extra=()):
        respond(status, [
            ("Content-Type", kind), ("Cache-Control", "no-store"), ("Content-Language", language.get()),
            ("X-Content-Type-Options", "nosniff"), ("Referrer-Policy", "no-referrer"),
            ("Content-Security-Policy", "default-src 'none'; style-src 'self'; script-src 'self'; connect-src 'self'; img-src 'self' data:; form-action 'self'; base-uri 'none'; frame-ancestors 'none'"),
            *extra,
        ])
        return [body.encode() if isinstance(body, str) else body]

    path, method = env["PATH_INFO"], env["REQUEST_METHOD"]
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
            return reply("303 See Other", extra=(("Location", "/relatorios?estado=all"),))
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
        if method == "GET" and path == "/estilo.css":
            return reply("200 OK", static_asset_bytes(ROOT / "admin.css"), "text/css; charset=utf-8")
        if method == "GET" and path == "/loja.js":
            return reply("200 OK", static_asset_bytes(ROOT / "admin_shop.js"), "text/javascript; charset=utf-8")
        sprite = re.fullmatch(r"/loja/sprite/([a-z0-9_]+)\.png", path)
        if method == "GET" and sprite and sprite[1] in CATALOG["prices"]:
            thumbnail = ROOT / "admin-assets" / "shop-sprites" / f"{sprite[1]}.png"
            return reply("200 OK", static_asset_bytes(thumbnail), "image/png")
        if method == "GET":
            query = parse_qs(env.get("QUERY_STRING", ""), max_num_fields=8)
            with closing(connect()) as db:
                # Keep each page internally consistent while the player API writes to WAL.
                db.execute("BEGIN")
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
                    config = avatar_config(db, match[1])
                else:
                    raise LookupError
            return reply("200 OK", portrait(config), "image/png")
        if method == "POST" and path == "/loja/visibilidade":
            size = int(env.get("CONTENT_LENGTH") or 0)
            if not 0 < size <= 1024 or env.get("CONTENT_TYPE", "").partition(";")[0].strip().lower() != "application/x-www-form-urlencoded":
                raise ValueError
            data = parse_qs(env["wsgi.input"].read(size).decode(), max_num_fields=4)
            if set(data) - {"busca"} != {"item", "action", "csrf"} or any(len(value) != 1 for value in data.values()):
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
            return reply("303 See Other", extra=(("Location", "/loja?" + urlencode({"salvo": action, "busca": data.get("busca", [""])[0][:80]}) + "#item-" + item),))
        if method == "POST" and path == "/loja":
            size = int(env.get("CONTENT_LENGTH") or 0)
            if not 0 < size <= 4096 or env.get("CONTENT_TYPE", "").partition(";")[0].strip().lower() != "application/x-www-form-urlencoded":
                raise ValueError
            data = parse_qs(env["wsgi.input"].read(size).decode(), keep_blank_values=True, max_num_fields=8)
            fields = {"item", "request_id", "version", "csrf", "price", "action"}
            if set(data) - {"busca"} != fields or any(len(value) != 1 for value in data.values()):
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
            return reply("303 See Other", extra=(("Location", "/loja?" + urlencode({"salvo": 1, "busca": form.get("busca", "")[:80]}) + "#item-" + item),))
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
