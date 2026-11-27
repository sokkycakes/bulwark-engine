#!/bin/sh
# Stiletto Proto on the native Linux Bulwark, from a shell on the Sion: stops
# the Xbox dashboard, runs the game in the session's 15 kHz mode, and brings
# the dashboard back when it quits. Extra arguments go to the engine, e.g.
# +map lqdm1. (The dashboard's Bulwark entry starts it through
# launch-from-dash.sh; run-stiletto-480p.sh runs it in 720x480p.)
. /data/bulwark/bw-env.sh
/etc/init.d/S98xbox stop > /dev/null
trap '/usr/sbin/sion restart xbox > /dev/null 2>&1' EXIT INT TERM
# Stopping the dashboard stops xbox-av too; it comes back in KMS_MODE.
[ "$BULWARK_KMS_MODE" != 0 ] && bw_av_start
bw_run "$@"
