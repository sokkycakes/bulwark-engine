#!/bin/sh
# run-stiletto.sh without kmsmode: the screen's preferred 720x480p (31 kHz),
# the setup Bulwark ran with before the 15 kHz mode.
BULWARK_KMS_MODE=0 exec sh /data/bulwark/run-stiletto.sh "$@"
