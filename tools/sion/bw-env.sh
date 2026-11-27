# Sourced by run-stiletto.sh and launch-from-dash.sh: what the native Bulwark
# needs on the Sion. The system has GLES only, so it brings its own desktop
# GL (glvnd, Mesa, SDL2) in lib/, used by this process alone.
B=/data/bulwark
export HOME=/root SDL_VIDEODRIVER=kmsdrm SDL_AUDIODRIVER=alsa
export LD_LIBRARY_PATH=$B/lib LIBGL_DRIVERS_PATH=$B/lib/dri GBM_BACKENDS_PATH=$B/lib/gbm
export __EGL_VENDOR_LIBRARY_FILENAMES=$B/egl_vendor.d/50_mesa.json
unset GBM_DRIVERS_PATH PYTHONHOME
export SDL_GAMECONTROLLERCONFIG_FILE=/opt/xbcompat/share/gamecontrollerdb.txt
# The 2880x480i mode for the VGA transcoder has 4:1 pixels: draw at 640x480
# and stretch it (BULWARK_RENDER_SIZE= draws at the mode's own size).
export BULWARK_RENDER_SIZE=${BULWARK_RENDER_SIZE-640x480}
# The display mode sion-video picked (15 kHz 2880x480i for the VGA
# transcoder): Bulwark sets it, as xbcompat does, instead of the preferred one.
[ -z "$KMS_MODE" ] && [ -r /etc/default/kms ] && . /etc/default/kms
export KMS_MODE
# Sound: sion-audiod owns the outputs (USB card, HDMI) and mixes whatever
# plays into the Loopback card, so play there while it runs; otherwise the
# device xbox-env would pick (a USB card, else the Intel HD Audio's HDMI).
if [ -z "$AUDIODEV" ] && pidof sion-audiod > /dev/null && [ -e /proc/asound/Loopback ]; then
	export AUDIODEV=plughw:CARD=Loopback,DEV=0
fi
if [ -z "$AUDIODEV" ]; then
	for c in /proc/asound/card[0-9]*; do
		if [ -e "$c/usbid" ] && [ -e "$c/pcm0p" ]; then
			export AUDIODEV=plughw:CARD=$(cat "$c/id"),DEV=0
			break
		fi
	done
fi
if [ -z "$AUDIODEV" ] && ! grep -q '^00-00:.*playback' /proc/asound/pcm 2> /dev/null; then
	export AUDIODEV=hdmi:CARD=PCH,DEV=0
fi
export XBOX_AV_SOCKET=${XBOX_AV_SOCKET:-/var/run/xbox-av.sock}
# Bulwark opens its window at KMS_MODE's size (the 15 kHz 2880x480i), so SDL
# sets that mode. The display keeper (xbox-av) holds the mode and the VT
# between titles; avtitle tells it a title is starting, as xbcompat does, so
# the console never takes the display back in between. BULWARK_KMS_MODE=0 (run-stiletto-480p.sh)
# runs without it, in the screen's preferred 720x480p.
bw_av_start() {
	pidof xbox-av > /dev/null && [ -S "$XBOX_AV_SOCKET" ] && return 0
	LD_LIBRARY_PATH=/opt/xbcompat/lib setsid /opt/xbcompat/bin/xbox-av >> /var/log/xbox-av.log 2>&1 < /dev/null &
	for _ in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20; do
		[ -S "$XBOX_AV_SOCKET" ] && break
		sleep 0.1
	done
}
bw_run() {
	set -- "$B/game/bulwark/bulwark" -basedir "$B/game" -game base -game stbuilt $(cat $B/args.txt 2> /dev/null) "$@"
	if [ "$BULWARK_KMS_MODE" != 0 ] && [ -n "$KMS_MODE" ]; then
		# SDL's KMS/DRM sets the display mode closest to the window's size
		w=${KMS_MODE%%x*} h=${KMS_MODE#*x}
		set -- "$@" -width "$w" -height "${h%i}"
		[ -S "$XBOX_AV_SOCKET" ] && set -- "$B/avtitle" "$@"
	fi
	"$@" > $B/bulwark-run.log 2>&1 < /dev/null
}
