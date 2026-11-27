/* Bulwark engine - native UI: flyouts, Halo 3: ODST's leaf menus (the
 * co-op lobby's .mm-fly panels, games/coop/panorama/styles/coop/lobby.css
 * on the co-op branch), for the native screens' choices.
 *
 * A flyout opens from a row: a grey title tab on that row with its name,
 * the choices in a grey block starting on the same line with the current
 * one focused, a black bar that follows the cursor, a white gradient line
 * under the choices and a fade holding help text, and an optional dark
 * column at the right. Everything behind it, button hints included, is
 * dimmed. A picks, B closes.
 *
 * It is drawn in the 640 x 480 frame on whole pixels with the 16 px pixel
 * face, so interlaced lines don't split it, and it stays inside the title
 * safe area (uin_title_safe_rect). ISC licence, see LICENSE. */
#include "uin_local.h"

#include <math.h>
#include <stdio.h>

#define FLY_ROW_H 20.0f
#define FLY_TAB_W 104.0f
#define FLY_BLOCK_W 212.0f
#define FLY_SIDE_W 156.0f
#define FLY_FADE_H 46.0f /* two lines of help */
#define FLY_LINE_H 2.0f

#define COL_GREY 0xb2b8c0ffu
#define COL_FOCUS_BAR 0x121419ffu
#define COL_ITEM 0x1a1e24ffu
#define COL_HELP 0x1f2a36ffu
#define COL_SLOT 0x3a4049ffu
#define COL_SIDE_TEXT 0xa9c4e0ffu

void uin_fly_open(uin_flyout_t *f, const char *title, float row_x, float row_y)
{
	memset(f, 0, sizeof(*f));
	f->open = true;
	f->opened = uin_now();
	f->row_x = row_x;
	f->row_y = row_y;
	snprintf(f->title, sizeof(f->title), "%s:", title);
	uin_sound(UIN_SND_ACCEPT);
}

int uin_fly_add(uin_flyout_t *f, const char *label)
{
	if (f->n >= UIN_FLY_MAX)
		return -1;
	Str_Copy(f->items[f->n], label, sizeof(f->items[0]));
	return f->n++;
}

/* the frame rectangle inside title safe, in 640 x 480 units */
static void safe_frame(float *x0, float *y0, float *x1, float *y1)
{
	float sx, sy, sw, sh;
	int w, h;
	R_GetSize(&w, &h);
	uin_title_safe_rect(&sx, &sy, &sw, &sh);
	*x0 = sx * 640 / w, *y0 = sy * 480 / h;
	*x1 = (sx + sw) * 640 / w, *y1 = (sy + sh) * 480 / h;
}

static int visible_rows(void)
{
	float x0, y0, x1, y1;
	safe_frame(&x0, &y0, &x1, &y1);
	return BW_MAX(1, (int)((y1 - y0 - FLY_LINE_H - FLY_FADE_H) / FLY_ROW_H));
}

/* where the panel goes: the tab on the opening row, the block starting on
 * the same line unless that would run past title safe, when it moves up */
static void layout(const uin_flyout_t *f, float *x, float *tab_y, float *y, int *rows)
{
	float x0, y0, x1, y1, w = FLY_TAB_W + FLY_BLOCK_W + (f->side ? FLY_SIDE_W : 0), h;
	safe_frame(&x0, &y0, &x1, &y1);
	*rows = BW_MIN(BW_MAX(f->n, 1), visible_rows());
	h = *rows * FLY_ROW_H + FLY_LINE_H + FLY_FADE_H;
	*x = floorf(BW_MAX(x0, BW_MIN(f->row_x, x1 - w)));
	*tab_y = floorf(BW_MAX(y0, BW_MIN(f->row_y, y1 - FLY_ROW_H)));
	*y = floorf(BW_MAX(y0, BW_MIN(f->row_y, y1 - h)));
}

/* up to max_lines of text in face, broken between words, line_h apart */
void uin_text_wrap(int face, const char *text, float x, float y, float w, float line_h, int max_lines, uint32_t c)
{
	char line[96];
	const char *p = text;
	for (int n = 0; n < max_lines && *p; n++) {
		size_t len = 0, fit = 0;
		while (p[len]) {
			size_t next = len;
			while (p[next] && p[next] != ' ')
				next++;
			if (next >= sizeof(line))
				break;
			memcpy(line, p, next);
			line[next] = 0;
			if (d_text_width(face, line, 0) > w && fit)
				break;
			fit = next;
			len = next;
			if (!p[len])
				break;
			len++;
		}
		if (!fit)
			fit = BW_MIN(strlen(p), sizeof(line) - 1);
		memcpy(line, p, fit);
		line[fit] = 0;
		if (n == max_lines - 1 && p[fit]) /* more than fits: cut the last line */
			d_text_fit(face, p, w, line, sizeof(line));
		d_text(face, x, y + n * line_h, line, UIN_LEFT | UIN_TOP, c);
		p += fit;
		while (*p == ' ')
			p++;
	}
}

static void move(uin_flyout_t *f, int dir)
{
	int rows = visible_rows();
	if (f->n < 2)
		return;
	f->focus = (f->focus + dir + f->n) % f->n;
	if (f->focus < f->first)
		f->first = f->focus;
	else if (f->focus >= f->first + rows)
		f->first = f->focus - rows + 1;
	uin_sound(UIN_SND_MOVE);
}

void uin_fly_focus(uin_flyout_t *f, int item)
{
	if (item < 0 || item >= f->n)
		return;
	f->focus = item;
	f->first = BW_MAX(0, item - visible_rows() + 1);
}

int uin_fly_key(uin_flyout_t *f, int action)
{
	if (!f->open)
		return UIN_FLY_NONE;
	switch (action) {
	case UIN_A_UP:
		move(f, -1);
		return UIN_FLY_NONE;
	case UIN_A_DOWN:
		move(f, 1);
		return UIN_FLY_NONE;
	case UIN_A_ACCEPT:
		if (!f->n || f->disabled)
			return UIN_FLY_NONE;
		f->open = false;
		uin_sound(UIN_SND_ACCEPT);
		return UIN_FLY_PICKED;
	case UIN_A_BACK:
		f->open = false;
		uin_sound(UIN_SND_BACK);
		return UIN_FLY_CLOSED;
	default:
		return UIN_FLY_NONE;
	}
}

void uin_fly_dim(float w, float h)
{
	d_xf(NULL);
	d_fill(0, 0, w, h, UIN_HEXA(0x282828, 0.72f));
}

void uin_fly_draw(const uin_flyout_t *f, float w, float h)
{
	uin_xf_t xf;
	float x, tab_y, y, bx, sx, a = BW_CLAMP((float)((uin_now() - f->opened) / UIN_FADE_S), 0.0f, 1.0f);
	float block_h, line_y;
	int rows;
	char fit[64];
	if (!f->open)
		return;
	uin_xf_stretch(&xf, 640, 480, 0, 0, w, h);
	d_xf(&xf);
	layout(f, &x, &tab_y, &y, &rows);
	bx = x + FLY_TAB_W;
	sx = bx + FLY_BLOCK_W;
	line_y = y + rows * FLY_ROW_H;
	block_h = rows * FLY_ROW_H + FLY_LINE_H + FLY_FADE_H;

	/* long_skinny: the title tab on the opening row */
	d_fill(x, tab_y, FLY_TAB_W, FLY_ROW_H, uin_col_alpha(COL_GREY, a));
	d_text(UIN_F_STD16, x + 7, tab_y + FLY_ROW_H / 2, d_text_fit(UIN_F_STD16, f->title, FLY_TAB_W - 10, fit, sizeof(fit)),
	       UIN_LEFT | UIN_MIDDLE, uin_col_alpha(0xffffffffu, a));

	/* large_block: the choices, the focused one on black_bar */
	d_fill(bx, y, FLY_BLOCK_W, rows * FLY_ROW_H, uin_col_alpha(COL_GREY, a));
	if (!f->n) {
		d_text(UIN_F_STD16, bx + 12, y + FLY_ROW_H / 2, f->empty[0] ? f->empty : "NONE", UIN_LEFT | UIN_MIDDLE,
		       uin_col_alpha(COL_ITEM, a));
	}
	for (int r = 0; r < rows && f->first + r < f->n; r++) {
		int i = f->first + r;
		float ry = y + r * FLY_ROW_H;
		bool focused = i == f->focus;
		if (focused)
			d_fill(bx, ry, FLY_BLOCK_W, FLY_ROW_H, uin_col_alpha(COL_FOCUS_BAR, a));
		d_text(UIN_F_STD16, bx + 12, ry + FLY_ROW_H / 2,
		       d_text_fit(UIN_F_STD16, f->items[i], FLY_BLOCK_W - 20, fit, sizeof(fit)), UIN_LEFT | UIN_MIDDLE,
		       uin_col_alpha(focused ? 0xffffffffu : COL_ITEM, a));
	}
	/* more above or below than fits: a notch on the block's edge */
	if (f->first > 0)
		d_fill(bx + FLY_BLOCK_W - 8, y + 2, 4, 2, uin_col_alpha(COL_ITEM, a));
	if (f->first + rows < f->n)
		d_fill(bx + FLY_BLOCK_W - 8, line_y - 4, 4, 2, uin_col_alpha(COL_ITEM, a));

	/* white_gradient_bar, then menu_fade with the help */
	d_grad_h(bx, line_y, FLY_BLOCK_W, FLY_LINE_H, UIN_HEXA(0xffffff, 0.9f * a), UIN_HEXA(0xffffff, 0.1f * a));
	d_grad_v(bx, line_y + FLY_LINE_H, FLY_BLOCK_W, FLY_FADE_H, UIN_HEXA(0xb2b8c0, 0), UIN_HEXA(0x1e2228, 0.55f * a));
	if (f->help[0])
		uin_text_wrap(UIN_F_STD16, f->help, bx + 12, line_y + FLY_LINE_H + 6, FLY_BLOCK_W - 20, 18, 2,
		              uin_col_alpha(COL_HELP, a));

	/* black_50: the dark column, with an image slot and the focused
	 * choice's details */
	if (f->side) {
		float ty = y + 6;
		d_fill(sx, y, FLY_SIDE_W, block_h, UIN_HEXA(0x000000, 0.6f * a));
		if (f->side_slot) {
			d_fill(sx + 8, ty, FLY_SIDE_W - 16, 56, uin_col_alpha(COL_SLOT, a));
			ty += 62;
		}
		for (int i = 0; i < UIN_FLY_SIDE_LINES && f->side_text[i][0]; i++, ty += FLY_ROW_H)
			d_text(UIN_F_STD16, sx + 8, ty, d_text_fit(UIN_F_STD16, f->side_text[i], FLY_SIDE_W - 16, fit, sizeof(fit)),
			       UIN_LEFT | UIN_TOP, uin_col_alpha(COL_SIDE_TEXT, a));
	}
	d_xf(NULL);
}
