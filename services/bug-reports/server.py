#!/usr/bin/env python3
"""Bounded, anonymous PSBox report intake. Read reports locally on the NAS."""
import argparse
from contextlib import closing
from http.server import BaseHTTPRequestHandler, HTTPServer
import json
import os
import re
import sqlite3
import time

PATH = "/v1/bug-reports"
PLATFORMS = {"Android", "Linux", "PlayStation 4", "PlayStation 5", "Windows"}
KINDS = {"stall", "signal", "exception", "crash", "ui-error"}
STAGES = {
    "splash", "sign-in", "home", "game page", "launching", "streaming",
    "error", "settings", "updating", "return to catalog", "catalog render",
    "catalog present", "unknown",
}
FIELDS = ("id", "platform", "kind", "stage", "context", "release")
RETENTION_SECONDS = 30 * 86400
MAX_EVENTS = 20000
MAX_PER_MINUTE = 120


def valid(report):
    return (
        type(report) is dict and set(report) == set(FIELDS)
        and all(type(value) is str for value in report.values())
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
    db.execute("CREATE INDEX IF NOT EXISTS reports_received ON reports(received)")
    return db


def store(db, report, now):
    with db:
        db.execute("DELETE FROM reports WHERE received < ?", (now - RETENTION_SECONDS,))
        if db.execute("SELECT 1 FROM reports WHERE id = ?", (report["id"],)).fetchone():
            return 204
        if db.execute("SELECT count(*) FROM reports WHERE received > ?", (now - 60,)).fetchone()[0] >= MAX_PER_MINUTE:
            return 429
        if db.execute("SELECT count(*) FROM reports").fetchone()[0] >= MAX_EVENTS:
            return 429
        db.execute("INSERT INTO reports VALUES (?, ?, ?, ?, ?, ?, ?)",
                   tuple(report[key] for key in FIELDS) + (now,))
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
            if not 0 < length <= 1024 or self.headers.get("Transfer-Encoding"):
                self.respond(400)
                return
            if self.headers.get_content_type() != "application/json":
                self.respond(415)
                return
            report = json.loads(self.rfile.read(length))
        except (ValueError, UnicodeError, OSError, RecursionError):
            self.respond(400)
            return
        if not valid(report):
            self.respond(400)
            return
        try:
            with closing(connect(self.server.database)) as db:
                result = store(db, report, int(time.time()))
        except sqlite3.Error:
            result = 503
        self.respond(result)

    def do_GET(self):
        self.respond(404)

    def respond(self, status):
        self.send_response(status)
        self.send_header("Content-Length", "0")
        self.send_header("Cache-Control", "no-store")
        self.end_headers()


def summary(path):
    with closing(connect(path)) as db:
        rows = db.execute("""SELECT platform, kind, stage, context, release, count(*) AS occurrences,
                                    min(received) AS first_seen, max(received) AS last_seen
                             FROM reports WHERE received >= ?
                             GROUP BY platform, kind, stage, context, release
                             ORDER BY last_seen DESC""", (int(time.time()) - RETENTION_SECONDS,))
        keys = [column[0] for column in rows.description]
        for row in rows:
            print(json.dumps(dict(zip(keys, row))))


if __name__ == "__main__":
    os.umask(0o077)
    parser = argparse.ArgumentParser()
    parser.add_argument("action", choices=("serve", "summary"))
    parser.add_argument("--db", default="/data/reports.sqlite3")
    args = parser.parse_args()
    if args.action == "summary":
        summary(args.db)
    else:
        with HTTPServer(("0.0.0.0", 8080), Handler) as server:
            server.database = args.db
            server.serve_forever()
