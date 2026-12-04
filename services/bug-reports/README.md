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
