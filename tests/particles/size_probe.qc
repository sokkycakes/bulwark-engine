/* Normal quad size probe: sizeprobe.a (scalefactor 0.1) and .b (1) at 300 and 800 units. */
#pragma target fte_5768
#pragma forcecrc 54730
#define CSQC
#include "fteextensions.qc"
float fr, ea, eb;
void CSQC_Init(float apilevel, string enginename, float engineversion) {}
void CSQC_UpdateView(float w, float h, float focus)
{
	clearscene();
	setviewprop(VF_ORIGIN, '3000 3000 3000');
	setviewprop(VF_ANGLES, '0 0 0');
	setviewprop(VF_FOV, '90 73.74');
	setviewprop(VF_DRAWWORLD, 1);
	ea = particleeffectnum("sizeprobe.a");
	eb = particleeffectnum("sizeprobe.b");
	fr++;
	if (fr == 30) {
		pointparticles(ea, '3100 3150 3050', '0 0 0', 1);
		pointparticles(ea, '3300 3150 3000', '0 0 0', 1);
		pointparticles(ea, '3800 3150 2900', '0 0 0', 1);
		pointparticles(eb, '3100 2850 3050', '0 0 0', 1);
		pointparticles(eb, '3300 2850 3000', '0 0 0', 1);
		pointparticles(eb, '3800 2850 2900', '0 0 0', 1);
	}
	if (fr == 40) localcmd("screenshot beamprobe.png\n");
	if (fr == 50) localcmd("quit\n");
	addentities(MASK_ENGINE);
	renderscene();
}
