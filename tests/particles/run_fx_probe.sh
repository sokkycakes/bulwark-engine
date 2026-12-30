#!/bin/sh
# Runs one of the effect probes here on FTE or Bulwark and copies its screenshot.
# usage: run_fx_probe.sh <bulwark|fte> <engine binary> <nuclide checkout> <probe.qc> <out.png> [cl_maxfps]
#   beam_probe.qc   projectile beam trail + hitscan tracer (Nuclide's own effects)
#   size_probe.qc   normal quad size (sizeprobe.cfg)
#   rapid_probe.qc  Beaumont-rate tracers, for the particle pool
# Same needs as run_trail_probe.sh (fteqcc64 in the nuclide checkout, Xvfb).
set -e
kind=$1 engine=$2 nuclide=$3 probe=$4 out=$5 fps=${6:-60}
here=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d)
game=$work/probe
mkdir -p "$game/maps" "$game/particles" "$work/src"
cp "$nuclide/base/maps/b_shell1.bsp" "$game/maps/p.bsp"
cp "$nuclide/base/particles/weapon_nailgun.cfg" "$nuclide/base/particles/weapon_shotgun.cfg" "$here/sizeprobe.cfg" "$game/particles/"
cp "$here/$probe" "$nuclide/src/common/fteextensions.qc" "$work/src/"
cat > "$work/src/ss.qc" <<'QC'
#pragma target fte_5768
#define SSQC
#include "fteextensions.qc"
void main() {} void worldspawn() {} void StartFrame() {} void PlayerPreThink() {} void PlayerPostThink() {}
void ClientKill() {} void ClientConnect() {} void PutClientInServer() { self.movetype = MOVETYPE_NONE; }
void ClientDisconnect() {} void SetNewParms() {} void SetChangeParms() {}
QC
(cd "$work/src" && printf '../probe/csprogs.dat\n%s\n' "$probe" > progs.src && "$nuclide/Tools/fteqw-linux-extract/fteqcc64" -srcfile progs.src >/dev/null 2>&1 \
	&& printf '../probe/progs.dat\nss.qc\n' > progs.src && "$nuclide/Tools/fteqw-linux-extract/fteqcc64" -srcfile progs.src >/dev/null 2>&1)
Xvfb :91 -screen 0 1024x768x24 >/dev/null 2>&1 &
xvfb=$!
sleep 1
if [ "$kind" = fte ]; then
	printf 'FTEMANIFEST 1\nGAME probe\nNAME "Probe"\nBASEGAME probe\n' > "$work/default.fmf"
	DISPLAY=:91 timeout -s KILL 40 "$engine" -basedir "$work" -nohome -nosound -window -width 800 -height 600 \
		+set gl_clear 1 +set r_clearcolour "0 0 0" +set cl_maxfps "$fps" +set r_particlesystem script +map p > "$work/log" 2>&1 || true
	shot=$game/beamprobe.png
else
	DISPLAY=:91 timeout -s KILL 40 "$engine" -basedir "$work" -game probe -width 800 -height 600 \
		+set cl_maxfps "$fps" +map p > "$work/log" 2>&1 || true
	shot=$game/screenshots/beamprobe.png
fi
kill $xvfb 2>/dev/null || true
cp "$shot" "$out"
rm -rf "$work"
