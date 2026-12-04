# Automatic PSBox problem reports

Deploy this independent Compose project from a private NAS directory with a
writable `database/` owned by the service user. The service joins the existing
Loft reverse proxy network and has no published port of its own.

Include the contents of `Caddyfile.inc` within the public HTTPS site in the Loft
Caddyfile. The client uses the existing public HTTPS port and `/v1/bug-reports`.
Validate the Caddy configuration before reloading. Only the report POST is
accepted. Read grouped reports over SSH with
`sudo docker compose -p psbox-bug-reports exec -T reports python /app/server.py summary`.

The receiver records structured technical fields and deduplicates retries by
random event ID. The summary groups by platform, type, stage, context and app
version. It shows a 30-day window, and the receiver prunes expired events
when reports arrive. Storage and ingestion have fixed limits. There is no public read API. The client has a 32-event retry queue and
lets users turn off automatic reporting and clear the queue in Settings.

For the private Loft dashboard, create the summary directory under its
existing database mount at `/mnt/NAS/psbox/database/bug-reports`, with owner
3000, group 10001 and mode 2750. The collector publishes a bounded JSON
snapshot there every 15 seconds. The admin panel reads that snapshot at
`/relatorios` through its existing authenticated loopback listener. Keep the
raw reports database in the collector's private directory.

Automatic reports can carry the session log as an attachment up to 4 MiB
after client-side redaction. The collector accepts requests up to 8 MiB
and limits attachments to 256 MiB in total with 30-day retention.
Configure `/mnt/NAS/psbox/database/report-attachments` with owner 3000,
group 10001 and mode 2750. The private Loft dashboard can read and download
one log per occurrence. The public endpoint only accepts POST requests.
