/* Rapid-fire tracer probe: 14 Beaumont-rate tracers on world (shared trail state). */
#pragma target fte_5768
#pragma forcecrc 54730
#define CSQC
#include "fteextensions.qc"
float fr, tracer, nextshot, shots;
void CSQC_Init(float apilevel, string enginename, float engineversion) {}
void CSQC_UpdateView(float w, float h, float focus)
{
	clearscene();
	setviewprop(VF_ORIGIN, '3000 3000 3000');
	setviewprop(VF_ANGLES, '0 0 0');
	setviewprop(VF_FOV, '90 73.74');
	setviewprop(VF_DRAWWORLD, 1);
	tracer = particleeffectnum("weapon_shotgun.tracer");
	fr++;
	/* Beaumont: one tracer every 0.07 s, each its own row, 1500 units long and going away from the view */
	if (fr > 30 && shots < 14 && time >= nextshot) {
		vector a = '3600 3750 3300' + '0 0 -40' * shots;
		trailparticles(tracer, world, a, a + '0 -1500 0');
		shots++;
		nextshot = time + 0.07;
	}
	if (shots == 14 && fr < 1000) { fr = 1000; }
	if (fr == 1003) localcmd("screenshot beamprobe.png\n");
	if (fr == 1015) localcmd("quit\n");
	addentities(MASK_ENGINE);
	renderscene();
}
