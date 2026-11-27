"""Back up the live Loft database and verify a separate restored copy."""
from contextlib import closing
from datetime import datetime, timezone
from pathlib import Path
import os
import sqlite3
import tempfile


def copy_database(source, destination):
    with closing(sqlite3.connect(f"file:{source}?mode=ro", uri=True)) as original:
        with closing(sqlite3.connect(destination)) as copy:
            original.backup(copy)


def inspect(database):
    with closing(sqlite3.connect(f"file:{database}?mode=ro", uri=True)) as connection:
        if connection.execute("PRAGMA integrity_check").fetchall() != [("ok",)]:
            raise RuntimeError("SQLite integrity check failed")
        if connection.execute("PRAGMA foreign_key_check").fetchone() is not None:
            raise RuntimeError("Foreign key check failed")
        return dict(connection.execute("""
            SELECT 'accounts', count(*) FROM accounts
            UNION ALL SELECT 'ledger', count(*) FROM ledger
            UNION ALL SELECT 'collection', count(*) FROM collection
            UNION ALL SELECT 'decks', count(*) FROM decks
            UNION ALL SELECT 'room_edits', count(*) FROM room_edits
            UNION ALL SELECT 'purchases', count(*) FROM purchases
            UNION ALL SELECT 'stripe_live_payments', count(*) FROM stripe_live_payments
            UNION ALL SELECT 'stripe_live_refunds', count(*) FROM stripe_live_refunds
        """))


def main():
    os.umask(0o077)
    root = Path("/data")
    source = root / "economy.sqlite"
    backups = root / "backups"
    backups.mkdir(mode=0o700, exist_ok=True)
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
    print(f"LOFT_BACKUP_OK {target.name} RESTORE_OK {expected}", flush=True)


if __name__ == "__main__":
    main()
