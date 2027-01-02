#!/bin/sh
# Trail-state probe: counts the dots trail_probe.qc leaves on screen.
# usage: run_trail_probe.sh <bulwark|fte> <engine binary> <nuclide checkout> [cl_maxfps]
# Needs fteqcc64 (from the nuclide checkout's Tools/fteqw-linux-extract),
# Xvfb and python3 with Pillow. Map: nuclide base/maps/b_shell1.bsp (the view
# sits outside it, so only the dots are drawn).
set -e
kind=$1 engine=$2 nuclide=$3 fps=${4:-60}
here=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d)
game=$work/probe
mkdir -p "$game/maps" "$game/particles" "$game/textures" "$work/src"
cp "$nuclide/base/maps/b_shell1.bsp" "$game/maps/p.bsp"
cp "$here/trailprobe.cfg" "$game/particles/"
python3 -c "from PIL import Image; Image.new('RGBA',(64,64),(255,255,255,255)).save('$game/textures/trailprobe_dot.png')"
cp "$here/trail_probe.qc" "$nuclide/src/common/fteextensions.qc" "$work/src/"
cat > "$work/src/ss.qc" <<'QC'
#pragma target fte_5768
#define SSQC
#include "fteextensions.qc"
void main() {} void worldspawn() {} void StartFrame() {} void PlayerPreThink() {} void PlayerPostThink() {}
void ClientKill() {} void ClientConnect() {} void PutClientInServer() { self.movetype = MOVETYPE_NONE; }
void ClientDisconnect() {} void SetNewParms() {} void SetChangeParms() {}
QC
(cd "$work/src" && printf '../probe/csprogs.dat\ntrail_probe.qc\n' > progs.src && "$nuclide/Tools/fteqw-linux-extract/fteqcc64" -srcfile progs.src >/dev/null 2>&1 \
	&& printf '../probe/progs.dat\nss.qc\n' > progs.src && "$nuclide/Tools/fteqw-linux-extract/fteqcc64" -srcfile progs.src >/dev/null 2>&1)
Xvfb :91 -screen 0 1024x768x24 >/dev/null 2>&1 &
xvfb=$!
sleep 1
if [ "$kind" = fte ]; then
	printf 'FTEMANIFEST 1\nGAME probe\nNAME "Probe"\nBASEGAME probe\n' > "$work/default.fmf"
	DISPLAY=:91 timeout -s KILL 30 "$engine" -basedir "$work" -nohome -nosound -window -width 800 -height 600 \
		+set gl_clear 1 +set r_clearcolour "0 0 0" +set cl_maxfps "$fps" +set r_particlesystem script +map p > "$work/log" 2>&1 || true
	shot=$game/trailprobe.png
else
	DISPLAY=:91 timeout -s KILL 30 "$engine" -basedir "$work" -game probe -width 800 -height 600 \
		+set cl_maxfps "$fps" +map p > "$work/log" 2>&1 || true
	shot=$game/screenshots/trailprobe.png
fi
kill $xvfb 2>/dev/null || true
grep -a TRAILPROBE "$work/log" || true
python3 - "$shot" <<'PY'
import sys
from PIL import Image
im = Image.open(sys.argv[1]).convert('L')
for y, what in ((260, 'step 10, one call'), (340, 'count 20, per frame'), (420, 'step 10, per frame'), (580, 'count 20 on world, per frame')):
    on = [im.getpixel((x, y)) > 100 for x in range(im.size[0])]
    dots = sum(1 for x in range(1, len(on)) if on[x] and not on[x - 1])
    print('%-30s dots %3d  lit pixels %4d' % (what, dots, sum(on)))
PY
rm -rf "$work"
