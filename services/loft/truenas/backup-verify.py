"""Back up the live Loft database and verify a separate restored copy."""
import argparse
from contextlib import closing
from datetime import datetime, timezone
from pathlib import Path
import os
import sqlite3
import tempfile


def copy_database(source, destination):
    with closing(sqlite3.connect(f"file:{source}?mode=ro", timeout=10, uri=True)) as original:
        original.execute("PRAGMA busy_timeout=10000")
        original.execute("PRAGMA temp_store=MEMORY")
        original.execute("PRAGMA cache_size=-4000")
        with closing(sqlite3.connect(destination, timeout=10)) as copy:
            copy.execute("PRAGMA synchronous=NORMAL")
            copy.execute("PRAGMA temp_store=MEMORY")
            original.backup(copy)


def inspect(database):
    with closing(sqlite3.connect(f"file:{database}?mode=ro", timeout=10, uri=True)) as connection:
        connection.execute("PRAGMA busy_timeout=10000")
        connection.execute("PRAGMA temp_store=MEMORY")
        connection.execute("PRAGMA cache_size=-4000")
        if connection.execute("PRAGMA integrity_check").fetchall() != [("ok",)]:
            raise RuntimeError("SQLite integrity check failed")
        if connection.execute("PRAGMA foreign_key_check").fetchone() is not None:
            raise RuntimeError("Foreign key check failed")
        return dict(connection.execute("""
            SELECT 'accounts', count(*) FROM accounts
            UNION ALL SELECT 'ledger', count(*) FROM ledger
            UNION ALL SELECT 'inventory', count(*) FROM inventory
            UNION ALL SELECT 'collection', count(*) FROM collection
            UNION ALL SELECT 'decks', count(*) FROM decks
            UNION ALL SELECT 'room_edits', count(*) FROM room_edits
            UNION ALL SELECT 'purchases', count(*) FROM purchases
            UNION ALL SELECT 'stripe_live_orders', count(*) FROM stripe_live_orders
            UNION ALL SELECT 'stripe_live_payments', count(*) FROM stripe_live_payments
            UNION ALL SELECT 'stripe_live_refunds', count(*) FROM stripe_live_refunds
        """))


def parse_args(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", nargs="?", type=Path, default=Path("/data/economy.sqlite"))
    parser.add_argument("target_dir", nargs="?", type=Path, default=Path("/data/backups"))
    parser.add_argument("--keep", type=int, default=0)
    args = parser.parse_args(argv)
    if args.keep < 0:
        parser.error("--keep must not be negative")
    return args


def run_backup(source, backups, keep=0):
    os.umask(0o077)
    source = Path(source)
    backups = Path(backups)
    backups.mkdir(mode=0o700, parents=True, exist_ok=True)
    timestamp = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%S%fZ")
    target = backups / f"economy-{timestamp}.sqlite"
    with tempfile.TemporaryDirectory(dir=backups) as staging:
        pending = Path(staging) / "backup.sqlite"
        copy_database(source, pending)
        expected = inspect(pending)
        with tempfile.TemporaryDirectory(dir="/tmp") as isolated:
            restored = Path(isolated) / "economy.sqlite"
            copy_database(pending, restored)
            if inspect(restored) != expected:
                raise RuntimeError("Restore counts differ from the backup")
        pending.rename(target)
    if keep > 0:
        archives = sorted(p for p in backups.glob("economy-*.sqlite") if p.is_file())
        for old in archives[:-keep]:
            old.unlink(missing_ok=True)
    print(f"LOFT_BACKUP_OK {target.name} RESTORE_OK {expected}", flush=True)
    return target, expected


def main(argv=None):
    args = parse_args(argv)
    run_backup(args.source, args.target_dir, keep=args.keep)


if __name__ == "__main__":
    main()
