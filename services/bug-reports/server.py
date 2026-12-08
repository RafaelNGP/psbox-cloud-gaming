#!/usr/bin/env python3
"""Bounded, anonymous PSBox report intake. Read reports locally on the NAS."""
import argparse
from contextlib import closing
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from threading import BoundedSemaphore, Lock
import json
import hashlib
import os
from pathlib import Path
import re
import sqlite3
import time

PATH = "/v1/bug-reports"
PLATFORMS = {"Android", "Linux", "PlayStation 4", "PlayStation 5", "Windows"}
KINDS = {"stall", "signal", "exception", "crash", "ui-error"}
STAGES = {
    "splash", "sign-in", "home", "game page", "launching", "streaming",
    "error", "settings", "updating", "return to catalog", "catalog render",
    "catalog present", "loft", "unknown",
}
FIELDS = ("id", "platform", "kind", "stage", "context", "release")
EVENTS = {"login-invalid-country", "login-http-429", "device-code-used", "invalid-grant", "device-code-timeout", "dns-failed",
          "server-stop", "session-stopped", "catalog-entered", "catalog-presented", "watchdog-stall"}
LOG_MESSAGES = {
    " [E] sign-in failed: HTTP 400 invalid_grant: AADSTS70000: The provided value for the input parameter 'device_code' has already been used.",
    " [I] post-stream: main loop returned to catalog",
    " [I] post-stream: first catalog frame completed",
    " [I] session stopped (ok)",
    ' [W] server disconnect: {"reason":"KickForStopCommand"}',
    " [W] device code poll: TLS read: SSL - The operation timed out (-26624)",
}


def valid_log(log):
    return (type(log) is str and len(log) <= 2048 and len(log.splitlines()) <= 12
            and all(re.fullmatch(r"[0-9]{2}:[0-9]{2}:[0-9]{2}", line[:8])
                    and line[8:] in LOG_MESSAGES for line in log.splitlines()))


RETENTION_SECONDS = 30 * 86400
MAX_EVENTS = 20000
MAX_SESSION_LOG = 4 * 1024 * 1024
MAX_BODY = 8 * 1024 * 1024
MAX_ATTACHMENT_BYTES = 256 * 1024 * 1024

MAX_PER_MINUTE = 120


def valid(report):
    return (
        type(report) is dict and set(report) - {"events", "log", "session_log"} == set(FIELDS)
        and all(type(report[field]) is str for field in FIELDS)
        and valid_log(report.get("log", ""))
        and type(report.get("session_log", "")) is str
        and len(report.get("session_log", "").encode("utf-8", errors="replace")) <= MAX_SESSION_LOG
        and type(report.get("events", [])) is list
        and len(report.get("events", [])) <= 12
        and all(type(event) is str and event in EVENTS for event in report.get("events", []))
        and re.fullmatch(r"[a-f0-9]{32}", report["id"])
        and report["platform"] in PLATFORMS
        and report["kind"] in KINDS
        and report["stage"] in STAGES
        and report["context"] in {"server-stop", "none"}
        and re.fullmatch(r"[0-9]{1,4}\.[0-9]{1,4}\.[0-9]{1,4}", report["release"])
    )


def connect(path):
    db = sqlite3.connect(path, timeout=5)
    db.execute("""CREATE TABLE IF NOT EXISTS reports (
        id TEXT PRIMARY KEY, platform TEXT NOT NULL, kind TEXT NOT NULL,
        stage TEXT NOT NULL, context TEXT NOT NULL, release TEXT NOT NULL, received INTEGER NOT NULL
    )""")
    if not any(column[1] == "events" for column in db.execute("PRAGMA table_info(reports)")):
        db.execute("ALTER TABLE reports ADD COLUMN events TEXT NOT NULL DEFAULT '[]'")
    if not any(column[1] == "log" for column in db.execute("PRAGMA table_info(reports)")):
        db.execute("ALTER TABLE reports ADD COLUMN log TEXT NOT NULL DEFAULT ''")
    db.execute("CREATE INDEX IF NOT EXISTS reports_received ON reports(received)")
    return db


def attach_log(directory, report, now):
    log = report.get("session_log", "")
    if not log:
        return
    if directory is None:
        raise OSError("attachment directory is not configured")
    data = log.encode("utf-8", errors="replace")
    size = 0
    for attachment in directory.glob("*/*.log"):
        stat = attachment.stat()
        if stat.st_mtime < now - RETENTION_SECONDS:
            attachment.unlink()
        else:
            size += stat.st_size
    if size + len(data) > MAX_ATTACHMENT_BYTES:
        raise OSError("report attachment storage limit")
    fields = ("platform", "release", "kind", "stage", "context")
    group = hashlib.sha256(json.dumps([report[field] for field in fields]).encode()).hexdigest()
    target = directory / group
    if not target.exists():
        target.mkdir(mode=0o750)
        target.chmod(0o2750)
    destination = target / (report["id"] + ".log")
    temporary = destination.with_suffix(".tmp")
    try:
        temporary.write_bytes(data)
        temporary.chmod(0o640)
        temporary.replace(destination)
    finally:
        temporary.unlink(missing_ok=True)


def occurrence_context(report):
    # Earlier attempts share the same xcloud.log. Only classify a terminal
    # message for the reported screen; keep crashes and ambiguous logs intact.
    context = report["context"]
    if report["kind"] != "ui-error" or report["stage"] not in {"streaming", "launching"}:
        return context
    tail = report.get("session_log", "").rstrip().rsplit("\n", 2)
    last = tail[-1]
    # A background Loft presence update can land just after the error.
    if len(tail) >= 2 and re.match(r"^\d{2}:\d{2}:\d{2} \[I\] Loft online: ", last):
        last = tail[-2]
    if report["stage"] == "launching":
        failure = re.match(r"^\d{2}:\d{2}:\d{2} \[I\] session start failed: HTTP \d{3}: "
                           r"code=(NoEntitlement|CloudHoursExhausted|DuplicateSessionRequest)(?:,|$)", last)
        if failure:
            return failure[1]
    elif re.fullmatch(r"\d{2}:\d{2}:\d{2} \[I\] ERROR: .*the server ended the session "
                      r"\(KickForOutOfStreamingTime\)", last):
        return "KickForOutOfStreamingTime"
    return context


def legacy_free_session(log):
    # Old clients attached one log spanning several games. Check the latest
    # launch and its subscription evidence before acknowledging without storage.
    starts = list(re.finditer(r"^\d{2}:\d{2}:\d{2} \[I\] starting [^\n]+ \([^\n]+\)$", log, re.M))
    if not starts:
        return False
    start = starts[-1].start()
    plans = re.findall(r"^\d{2}:\d{2}:\d{2} \[[IW]\] subscription: ([^\n]*)$", log[:start], re.M)
    if not plans or plans[-1] != "none":
        return False
    session = log[start:]
    return ("cloud time:" not in session and
            re.search(r"^\d{2}:\d{2}:\d{2} \[I\] session summary: (?:29|30|31|32) min,", session, re.M) is not None)


def store(db, report, now, attachments=None):
    context = occurrence_context(report)
    if context == "KickForOutOfStreamingTime" and legacy_free_session(report["session_log"]):
        return 204
    with db:
        db.execute("DELETE FROM reports WHERE received < ?", (now - RETENTION_SECONDS,))
        if db.execute("SELECT 1 FROM reports WHERE id = ?", (report["id"],)).fetchone():
            return 204
        if db.execute("SELECT count(*) FROM reports WHERE received > ?", (now - 60,)).fetchone()[0] >= MAX_PER_MINUTE:
            return 429
        if db.execute("SELECT count(*) FROM reports").fetchone()[0] >= MAX_EVENTS:
            return 429
        report = dict(report, context=context)
        db.execute("INSERT INTO reports VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)",
                   tuple(report[key] for key in FIELDS) + (now, json.dumps(report.get("events", [])), report.get("log", "")))
        attach_log(attachments, report, now)
    return 204


class Handler(BaseHTTPRequestHandler):
    def setup(self):
        self.request.settimeout(5)
        super().setup()

    def log_message(self, *_):
        pass  # Requests are anonymous, including at the logging layer.

    def do_POST(self):
        if self.path != PATH:
            self.respond(404)
            return
        try:
            length = int(self.headers.get("Content-Length", "0"))
            if not 0 < length <= MAX_BODY or self.headers.get("Transfer-Encoding"):
                self.respond(400)
                return
            if self.headers.get_content_type() != "application/json":
                self.respond(415)
                return
            body = self.rfile.read(length)
        except (ValueError, UnicodeError, OSError, RecursionError):
            self.respond(400)
            return
        # Slow uploads can overlap. Decode and store one payload at a time
        # within the collector's memory budget.
        with self.server.intake_lock:
            try:
                report = json.loads(body)
            except (ValueError, UnicodeError, RecursionError):
                self.respond(400)
                return
            del body
            self.accept_report(report)

    def accept_report(self, report):
        if not valid(report):
            self.respond(400)
            return
        try:
            with closing(connect(self.server.database)) as db:
                result = store(db, report, int(time.time()), self.server.attachments)
        except (sqlite3.Error, OSError):
            result = 503
        self.respond(result)

    def do_GET(self):
        self.respond(404)

    def respond(self, status):
        self.send_response(status)
        self.send_header("Content-Length", "0")
        self.send_header("Cache-Control", "no-store")
        self.end_headers()


def grouped(path, now, limit=-1):
    with closing(connect(path)) as db:
        rows = db.execute("""SELECT platform, kind, stage, context, release, count(*) AS occurrences,
                                    min(received) AS first_seen, max(received) AS last_seen,
                                    (SELECT sample.events FROM reports AS sample
                                     WHERE sample.platform = reports.platform AND sample.kind = reports.kind
                                       AND sample.stage = reports.stage AND sample.context = reports.context
                                       AND sample.release = reports.release AND sample.events != '[]'
                                       AND sample.received >= ?
                                     ORDER BY sample.received DESC, sample.id LIMIT 1) AS events,
                                    (SELECT sample.log FROM reports AS sample
                                     WHERE sample.platform = reports.platform AND sample.kind = reports.kind
                                       AND sample.stage = reports.stage AND sample.context = reports.context
                                       AND sample.release = reports.release AND sample.log != ''
                                       AND sample.received >= ?
                                     ORDER BY sample.received DESC, sample.id LIMIT 1) AS log
                             FROM reports WHERE received >= ?
                             GROUP BY platform, kind, stage, context, release
                             ORDER BY last_seen DESC, platform, kind, stage, context, release LIMIT ?""",
                          (now - RETENTION_SECONDS, now - RETENTION_SECONDS, now - RETENTION_SECONDS, limit))
        keys = [column[0] for column in rows.description]
        groups = [dict(zip(keys, row)) for row in rows]
        for group in groups:
            group["events"] = json.loads(group["events"] or "[]")
        return groups


class ReportServer(ThreadingHTTPServer):
    snapshot = None
    next_export = 0

    request_queue_size = 64

    def __init__(self, *args, **kwargs):
        self.upload_slots = BoundedSemaphore(3)
        self.intake_lock = Lock()
        super().__init__(*args, **kwargs)

    def process_request(self, request, client_address):
        self.upload_slots.acquire()
        try:
            super().process_request(request, client_address)
        except BaseException:
            self.upload_slots.release()
            raise

    def process_request_thread(self, request, client_address):
        try:
            super().process_request_thread(request, client_address)
        finally:
            self.upload_slots.release()

    def service_actions(self):
        if not self.snapshot or time.monotonic() < self.next_export:
            return
        self.next_export = time.monotonic() + 15
        now = int(time.time())
        try:
            groups = grouped(self.database, now, 201)
            payload = {"generated_at": now, "groups": groups[:200], "truncated": len(groups) > 200}
            temporary = self.snapshot.with_suffix(".tmp")
            temporary.write_text(json.dumps(payload), encoding="utf-8")
            temporary.chmod(0o640)
            temporary.replace(self.snapshot)
        except (OSError, sqlite3.Error) as error:
            print(f"Could not refresh report summary: {type(error).__name__}", flush=True)


if __name__ == "__main__":
    os.umask(0o077)
    parser = argparse.ArgumentParser()
    parser.add_argument("action", choices=("serve", "summary"))
    parser.add_argument("--db", default="/data/reports.sqlite3")
    parser.add_argument("--snapshot", type=Path)
    parser.add_argument("--attachments", type=Path)
    args = parser.parse_args()
    if args.action == "summary":
        for row in grouped(args.db, int(time.time())):
            print(json.dumps(row))
    else:
        with ReportServer(("0.0.0.0", 8080), Handler) as server:
            server.database = args.db
            server.snapshot = args.snapshot
            server.attachments = args.attachments
            server.serve_forever()
