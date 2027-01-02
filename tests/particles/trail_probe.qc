/* Trail-state probe (docs/spec/particles.md "Trail state"). CSQC only.
 * Rows of long-lived dots, counted in a screenshot by run_trail_probe.sh:
 *   y=260  step 10, one 200-unit call            (FTE: 20)
 *   y=340  count 20, 100 calls of 2 units        (FTE: about 20 a second)
 *   y=420  step 10, 100 calls of 2 units         (FTE: 20)
 *   y=580  count 20 on world, 100 calls          (FTE: about 20 a second)
 * The row at y=180 (count 20, one call on a fresh entity) is above the
 * view and only kept for the frame layout. */
#pragma target fte_5768
#pragma forcecrc 54730
#define CSQC
#include "fteextensions.qc"
float fr, t0, pc, ps;
entity e1, e2, e3, e4;
void CSQC_Init(float apilevel, string enginename, float engineversion)
{
	e1 = spawn(); e2 = spawn(); e3 = spawn(); e4 = spawn();
}
void CSQC_UpdateView(float w, float h, float focus)
{
	vector a, b;
	clearscene();
	setviewprop(VF_ORIGIN, '3000 3000 3000');
	setviewprop(VF_ANGLES, '0 0 0');
	setviewprop(VF_FOV, '90 73.74');
	setviewprop(VF_DRAWWORLD, 1);
	/* name the effects every frame: FTE needs a frame to load the file */
	pc = particleeffectnum("trailprobe.pc");
	ps = particleeffectnum("trailprobe.ps");
	fr++;
	if (fr == 20) {
		t0 = time;
		trailparticles(pc, e1, '3200 3100 3060', '3200 2900 3060');
		trailparticles(ps, e3, '3200 3100 3020', '3200 2900 3020');
	}
	if (fr > 20 && fr <= 120) {
		a = '3200 3100 2980' - '0 2 0' * (fr - 21);
		b = a - '0 2 0';
		trailparticles(pc, e2, a, b);
		trailparticles(ps, e4, a + '0 0 -40', b + '0 0 -40');
		trailparticles(pc, world, a + '0 0 -120', b + '0 0 -120');
	}
	if (fr == 121)
		print(sprintf("TRAILPROBE seconds %f\n", time - t0));
	if (fr == 140)
		localcmd("screenshot trailprobe.png\n");
	if (fr == 150)
		localcmd("quit\n");
	addentities(MASK_ENGINE);
	renderscene();
}
