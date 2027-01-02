#!/bin/sh
# Stores the PurrNet secret key in the bwlive database (docs/spec/purr-accounts.md).
#   ./purr-configure.sh [database] [server]      (defaults: bulwark-live maincloud)
# Asks for the key without echoing it, so it lands in no file, history or
# process list. Run as the database owner (spacetime login). An empty key
# turns PurrNet linking off.
set -e
DB="${1:-bulwark-live}"
SERVER="${2:-maincloud}"
BACKEND="${PURR_BACKEND_URL:-https://backend.purrnet.dev}"
printf 'PurrNet secret key (sk_..., not shown): '
stty -echo 2>/dev/null || true
read -r KEY
stty echo 2>/dev/null || true
echo
spacetime call --server "$SERVER" "$DB" purr_configure "\"$BACKEND\"" "\"$KEY\"" '"production"' >/dev/null
KEY=
spacetime call --server "$SERVER" "$DB" purr_check
