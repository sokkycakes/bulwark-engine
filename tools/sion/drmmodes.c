/* lists each connector's modes and each CRTC's mode, read-only */
#include <stdio.h>
#include <fcntl.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
static void pm(const char *t, drmModeModeInfo *m)
{
	printf("%s %s clock %u h %u %u %u %u v %u %u %u %u vrefresh %u flags %#x type %#x\n", t, m->name, m->clock,
	       m->hdisplay, m->hsync_start, m->hsync_end, m->htotal, m->vdisplay, m->vsync_start, m->vsync_end, m->vtotal,
	       m->vrefresh, m->flags, m->type);
}
int main(int argc, char **argv)
{
	int fd = open(argc > 1 ? argv[1] : "/dev/dri/card0", O_RDONLY);
	drmModeRes *r = drmModeGetResources(fd);
	if (!r) { perror("resources"); return 1; }
	for (int i = 0; i < r->count_connectors; i++) {
		drmModeConnector *c = drmModeGetConnector(fd, r->connectors[i]);
		if (!c || c->connection != DRM_MODE_CONNECTED) continue;
		printf("connector %u encoder %u\n", c->connector_id, c->encoder_id);
		for (int j = 0; j < c->count_modes; j++) { char t[16]; snprintf(t, sizeof t, "  mode[%d]", j); pm(t, &c->modes[j]); }
	}
	for (int i = 0; i < r->count_crtcs; i++) {
		drmModeCrtc *c = drmModeGetCrtc(fd, r->crtcs[i]);
		if (c && c->mode_valid) { printf("crtc %u fb %u ", c->crtc_id, c->buffer_id); pm("", &c->mode); }
	}
	return 0;
}
