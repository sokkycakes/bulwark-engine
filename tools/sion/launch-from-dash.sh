#!/bin/sh
# Runs the native Linux Bulwark (Stiletto Proto) when the dashboard starts
# E:\Games\Bulwark: launch-title execs this in place of xbcompat, so
# xbox-session waits on it and brings the dashboard back when it quits.
# xbox-av, holding the dashboard's display and mode, hands it over (bw_run).
. /data/bulwark/bw-env.sh
bw_run
