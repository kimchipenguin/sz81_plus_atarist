/* native_gem.c - the native front end's window: the ZX picture drawn with
 * vrt_cpyfm (any screen depth, the changed rows only), the AES's messages,
 * and the clock under the names the shared code uses (get_ticks). Not
 * built for the Mac test. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <gem.h>
#include <mint/osbind.h>
#include "sz81.h"
#include "emu.h"
#include "atari.h"
#include "pic.h"
#include "chroma.h"
#include "native.h"

static short vh, handle = -1, planes;
static short win = -1;
static char title[160] = " sz81 ";
static short gadgets = NAME | CLOSER | MOVER;
static int iconified;
static PIC icon;			/* what the iconified window shows */

/* the zoomed picture, 1 bit a pixel, and the rows it was made from */
static unsigned short *zoomed;
static unsigned char *shown, *shown_col;
static int in_colour;			/* shown_col goes with shown */
static short chroma_pens[16];
static int chroma_pens_set;
static int pic_w, pic_h, pic_scale, pic_stride, zoom_words, shown_valid;
static unsigned long pic_ink, pic_paper;
static short pens[2];

/* full screen (see native.h) */
static short scr_w, scr_h;
static int fs_on, fs_want, cursor_off;
static GRECT fs_pic, fs_scr, fs_desk, win_saved;
static void (*fs_hook)(int locked);
static PIC bar_icons;			/* the old sz81's icon bar, 14 icons */
static short bar_pen[256];
static int bar_pen_set, bar_vis, bar_inv, bar_s = 1;
static GRECT bar_box;

static unsigned short wide2[256];
static unsigned long wide3[256];

/* atari.c's hooks */
static int (*message_hook)(const short *message);
static void (*button_hook)(short x, short y, short state, short kstate, short clicks);

void nv_set_message_hook(int (*hook)(const short *message)) {
	message_hook = hook;
}

void nv_set_button_hook(void (*hook)(short x, short y, short state,
		short kstate, short clicks)) {
	button_hook = hook;
}

static long hz200(void) { return *(volatile long *)0x4ba; }

uint32_t get_ticks(void) {
	return (uint32_t)Supexec(hz200) * 5;
}

void delay_ms(uint32_t ms) {
	uint32_t t = get_ticks();

	while (get_ticks() - t < ms)
		;
}

static void tables(void) {
	int b, i;

	for (b = 0; b < 256; b++) {
		unsigned long two = 0, three = 0;

		for (i = 7; i >= 0; i--) {
			two = two << 2 | ((b >> i) & 1) * 3;
			three = three << 3 | ((b >> i) & 1) * 7;
		}
		wide2[b] = two;
		wide3[b] = three;
	}
}

int nv_init(void) {
	short work_in[11], work_out[57], ext[57], d;
	int i;

	if (appl_init() < 0) return FALSE;	/* wrapped: see atari.c */
	vh = handle = graf_handle(&d, &d, &d, &d);
	for (i = 0; i < 10; i++) work_in[i] = 1;
	work_in[10] = 2;
	v_opnvwk(work_in, &vh, work_out);
	if (!vh) return FALSE;
	scr_w = work_out[0] + 1;
	scr_h = work_out[1] + 1;
	vq_extnd(vh, 1, ext);
	planes = ext[4];
	graf_mouse(ARROW, NULL);
	tables();
	{
		short out1, out2, out3, out4;
		char path[64];

		/* Does the AES have WF_ICONIFY and the SMALLER gadget? */
		if (appl_xgetinfo(AES_WINDOW, &out1, &out2, &out3, &out4) &&
				(out1 & 0x0080) && (out3 & 0x0001))
			gadgets |= SMALLER;
		snprintf(path, sizeof(path), "%s", PACKAGE_DATA_DIR);
		strcatdelimiter(path);
		strcat(path, IMG_WM_ICON);
		if (pic_load_bmp8(path, &icon)) memset(&icon, 0, sizeof(icon));
		snprintf(path, sizeof(path), "%s", PACKAGE_DATA_DIR);
		strcatdelimiter(path);
		strcat(path, IMG_ICONS);
		if (pic_load_bmp8(path, &bar_icons)) memset(&bar_icons, 0, sizeof(bar_icons));
	}
	return TRUE;
}

void nv_desktop(int *w, int *h) {
	GRECT d;

	wind_get_grect(0, WF_WORKXYWH, &d);
	*w = d.g_w;
	*h = d.g_h + d.g_y;
}

/* A window whose work area starts on a word boundary: some VDIs (TT) are
 * much slower elsewhere */
static short snapped_x(short x) {
	GRECT b, w;

	b.g_x = x; b.g_y = 100; b.g_w = 200; b.g_h = 100;
	wind_calc_grect(WC_WORK, gadgets, &b, &w);
	return x - (w.g_x & 15) + ((w.g_x & 15) >= 8 ? 16 : 0);
}

int nv_open_window(int width, int height, int scale) {
	GRECT d, w, b;

	wind_get_grect(0, WF_WORKXYWH, &d);
	w.g_w = width * scale;
	w.g_h = height * scale;
	w.g_x = d.g_x + (d.g_w > w.g_w ? (d.g_w - w.g_w) / 2 : 0);
	w.g_y = d.g_y + (d.g_h > w.g_h ? (d.g_h - w.g_h) / 2 : 0);
	wind_calc_grect(WC_BORDER, gadgets, &w, &b);
	b.g_x = snapped_x(b.g_x < d.g_x ? d.g_x : b.g_x);
	if (b.g_y < d.g_y) b.g_y = d.g_y;
	if (fs_on) {			/* the window is closed: for later */
		win_saved = b;
		shown_valid = 0;
		return TRUE;
	}
	if (win >= 0 && iconified) {	/* the size changed: open up again */
		wind_set_grect(win, WF_UNICONIFY, &b);
		iconified = 0;
		wind_set_str(win, WF_NAME, title);
	} else if (win >= 0) {
		wind_set_grect(win, WF_CURRXYWH, &b);
	} else {
		win = wind_create_grect(gadgets, &d);
		if (win < 0) return FALSE;
		wind_set_str(win, WF_NAME, title);
		wind_open_grect(win, &b);
	}
	shown_valid = 0;
	return TRUE;
}

/* ------------------------------------------------------------ the picture */

/* The pen nearest to a colour 0xRRGGBB among the first n */
static short nearest_of(unsigned long rgb, short n) {
	short pen, best = G_BLACK, c[3];
	long bestd = 0x7fffffffL, d;
	int r = (rgb >> 16 & 0xff) * 1000L / 255, g = (rgb >> 8 & 0xff) * 1000L / 255,
		bl = (rgb & 0xff) * 1000L / 255;

	for (pen = 0; pen < n; pen++) {
		/* returns the pen, so 0 for white; -1 where there is none */
		if (vq_color(vh, pen, 1, c) < 0) continue;
		d = (long)(c[0] - r) * (c[0] - r) + (long)(c[1] - g) * (c[1] - g) +
			(long)(c[2] - bl) * (c[2] - bl);
		if (d < bestd) {
			bestd = d;
			best = pen;
		}
	}
	return best;
}

/* The nearest of the pens every screen has */
static short nearest(unsigned long rgb) {
	return nearest_of(rgb, planes >= 4 ? 16 : 1 << planes);
}

/* A pen with exactly this colour (true colour only) */
static void own_pen(short pen, unsigned long rgb) {
	short c[3];

	c[0] = (rgb >> 16 & 0xff) * 1000L / 255;
	c[1] = (rgb >> 8 & 0xff) * 1000L / 255;
	c[2] = (rgb & 0xff) * 1000L / 255;
	vs_color(vh, pen, c);
}

/* The pens of the 16 Chroma colours: our own in true colour, else the
 * nearest of the screen's 16 or 256 */
static void set_chroma_pens(void) {
	int i;

	for (i = 0; i < 16; i++) {
		if (planes > 8) {
			chroma_pens[i] = 232 + i;
			own_pen(chroma_pens[i], chroma_rgb[i]);
		} else {
			chroma_pens[i] = nearest_of(chroma_rgb[i], planes >= 8 ? 256 : 16);
		}
	}
	chroma_pens_set = 1;
}

/* The pens for ink and paper: in true colour two of our own with exactly
 * these colours, else the nearest the screen has */
static void set_colours(unsigned long ink, unsigned long paper) {
	unsigned long rgb[2];
	int i;

	pic_ink = ink;
	pic_paper = paper;
	rgb[0] = ink;
	rgb[1] = paper;
	for (i = 0; i < 2; i++) {
		if (planes > 8) {
			pens[i] = 250 + i;
			own_pen(pens[i], rgb[i]);
		} else {
			pens[i] = nearest(rgb[i]);
		}
	}
	if (pens[0] == pens[1]) {		/* never invisible */
		pens[0] = ink < paper ? G_BLACK : G_WHITE;
		pens[1] = ink < paper ? G_WHITE : G_BLACK;
	}
}

static void zoom_row(const unsigned char *s, int y) {
	long stride = zoom_words * 2L;
	unsigned char *d = (unsigned char *)zoomed + (long)y * pic_scale * stride;
	int x, n = pic_w / 8, r;

	if (pic_scale == 2) {
		unsigned short *o = (unsigned short *)d;

		for (x = 0; x < n; x++) *o++ = wide2[s[x]];
	} else if (pic_scale >= 3) {
		unsigned char *o = d;

		for (x = 0; x < n; x++) {
			unsigned long v = wide3[s[x]];

			*o++ = v >> 16; *o++ = v >> 8; *o++ = v;
		}
	} else {
		memcpy(d, s, n);
	}
	for (r = 1; r < pic_scale; r++) memcpy(d + r * stride, d, stride);
}

static int clip(GRECT *r, const GRECT *c) {
	short x = r->g_x > c->g_x ? r->g_x : c->g_x;
	short y = r->g_y > c->g_y ? r->g_y : c->g_y;
	short x1 = r->g_x + r->g_w < c->g_x + c->g_w ? r->g_x + r->g_w : c->g_x + c->g_w;
	short y1 = r->g_y + r->g_h < c->g_y + c->g_h ? r->g_y + r->g_h : c->g_y + c->g_h;

	r->g_x = x; r->g_y = y; r->g_w = x1 - x; r->g_h = y1 - y;
	return r->g_w > 0 && r->g_h > 0;
}

/* The icon in the middle of the iconified window, in the nearest pens.
 * area: the part to draw, the clipping is set to it */
static void paint_icon(const GRECT *work, const GRECT *area) {
	short pxy[4], pen[256];
	int x, y, run, i;
	short left = work->g_x + (work->g_w - icon.w) / 2;
	short top = work->g_y + (work->g_h - icon.h) / 2;

	pxy[0] = area->g_x; pxy[1] = area->g_y;
	pxy[2] = area->g_x + area->g_w - 1; pxy[3] = area->g_y + area->g_h - 1;
	vs_clip(vh, 1, pxy);
	vswr_mode(vh, MD_REPLACE);
	vsf_interior(vh, FIS_SOLID);
	vsf_perimeter(vh, 0);
	vsf_color(vh, G_WHITE);
	vr_recfl(vh, pxy);
	for (i = 0; i < icon.ncolors; i++)
		pen[i] = nearest((unsigned long)icon.colors[i].r << 16 |
			(unsigned long)icon.colors[i].g << 8 | icon.colors[i].b);
	for (y = 0; y < icon.h; y++) {
		const unsigned char *s = icon.pixels + (long)y * icon.w;

		for (x = 0; x < icon.w; x += run) {
			for (run = 1; x + run < icon.w && s[x + run] == s[x]; run++)
				;
			if (s[x] >= icon.ncolors) continue;
			pxy[0] = left + x; pxy[1] = pxy[3] = top + y;
			pxy[2] = pxy[0] + run - 1;
			vsf_color(vh, pen[s[x]]);
			vr_recfl(vh, pxy);
		}
	}
	vs_clip(vh, 0, pxy);
}

/* One copy of the part r of the picture from zoomed, in two pens */
static void copy_part(const GRECT *r, const GRECT *work, short mode, short ink,
		short paper, MFDB *src, MFDB *screen) {
	short pen[2], pxy[8];

	pxy[0] = r->g_x - work->g_x; pxy[1] = r->g_y - work->g_y;
	pxy[2] = pxy[0] + r->g_w - 1; pxy[3] = pxy[1] + r->g_h - 1;
	pxy[4] = r->g_x; pxy[5] = r->g_y;
	pxy[6] = r->g_x + r->g_w - 1; pxy[7] = r->g_y + r->g_h - 1;
	pen[0] = ink;
	pen[1] = paper;
	vrt_cpyfm(vh, mode, pxy, src, screen, pen);
}

/* The part r of the screen, which the Chroma picture covers from work's
 * corner on, from shown and shown_col: the VDI copies one colour at a time
 * from a bitmap of that colour's pixels, made in zoomed. Two colours go in
 * the first copy, the others on top of it, each only over the rows it is
 * in. Rows with one colour byte (mostly all of them) need no such bitmap:
 * the picture itself is it */
static void paint_chroma(const GRECT *r, const GRECT *work, MFDB *src, MFDB *screen) {
	static unsigned char mask[1024];
	static unsigned short seen[1024];	/* each row's colours */
	long used[16];
	int y0 = (r->g_y - work->g_y) / pic_scale;
	int y1 = (r->g_y + r->g_h - work->g_y + pic_scale - 1) / pic_scale;
	int n = pic_w / 8, y, c, i, first = -1, second = -1;

	int uniform = -1;

	if (y1 > 1024) y1 = 1024;
	if (y0 < y1) uniform = chroma_uniform(shown_col + (long)y0 * pic_stride, n);
	for (y = y0 + 1; y < y1 && uniform >= 0; y++)
		if (chroma_uniform(shown_col + (long)y * pic_stride, n) != uniform)
			uniform = -1;
	if (uniform >= 0) {
		for (y = y0; y < y1; y++)
			zoom_row(shown + (long)y * pic_stride, y);
		copy_part(r, work, MD_REPLACE, chroma_pens[uniform & 15],
			chroma_pens[uniform >> 4], src, screen);
		return;
	}
	memset(used, 0, sizeof(used));
	for (y = y0; y < y1; y++)
		seen[y] = chroma_scan(shown + (long)y * pic_stride,
			shown_col + (long)y * pic_stride, n, used);
	/* the two colours with the most bytes first */
	for (c = 0; c < 16; c++) {
		if (!used[c]) continue;
		if (first < 0 || used[c] > used[first]) {
			second = first;
			first = c;
		} else if (second < 0 || used[c] > used[second]) {
			second = c;
		}
	}
	for (i = -1; i < 16; i++) {
		int top, bottom;
		GRECT part, rows;

		/* -1: the second colour on a ground of the first */
		c = i < 0 ? (second >= 0 ? second : first) : i;
		if (c < 0 || !used[c] || (i >= 0 && (i == first || i == second))) continue;
		/* the rows to copy: all for the first copy, else those from
		 * the first to the last with this colour */
		top = y0;
		bottom = y1;
		if (i >= 0) {
			while (!(seen[top] & 1U << c)) top++;
			while (!(seen[bottom - 1] & 1U << c)) bottom--;
		}
		for (y = top; y < bottom; y++) {
			if (seen[y] & 1U << c)
				chroma_mask(shown + (long)y * pic_stride,
					shown_col + (long)y * pic_stride, n, c, mask);
			else
				memset(mask, 0, n);
			zoom_row(mask, y);
		}
		part = *r;
		if (i >= 0) {
			rows.g_x = r->g_x; rows.g_w = r->g_w;
			rows.g_y = work->g_y + top * pic_scale;
			rows.g_h = (bottom - top) * pic_scale;
			if (!clip(&part, &rows)) continue;
		}
		copy_part(&part, work, i < 0 ? MD_REPLACE : MD_TRANS, chroma_pens[c],
			chroma_pens[first], src, screen);
	}
}

/* The picture part pic (clipped, in the screen) of the zoomed picture
 * that has its corner at work's */
static void draw_pic(const GRECT *pic, const GRECT *work, MFDB *src, MFDB *screen) {
	short pxy[8];

	if (in_colour) {
		paint_chroma(pic, work, src, screen);
		return;
	}
	pxy[0] = pic->g_x - work->g_x; pxy[1] = pic->g_y - work->g_y;
	pxy[2] = pxy[0] + pic->g_w - 1; pxy[3] = pxy[1] + pic->g_h - 1;
	pxy[4] = pic->g_x; pxy[5] = pic->g_y;
	pxy[6] = pic->g_x + pic->g_w - 1; pxy[7] = pic->g_y + pic->g_h - 1;
	vrt_cpyfm(vh, MD_REPLACE, pxy, src, screen, pens);
}

/* What is left of r when b is taken out: up to four rectangles */
static int minus(const GRECT *r, const GRECT *b, GRECT out[4]) {
	GRECT in = *r;
	int n = 0;

	if (!clip(&in, b)) {
		out[0] = *r;
		return 1;
	}
	if (in.g_y > r->g_y) {		/* above */
		out[n] = *r;
		out[n].g_h = in.g_y - r->g_y;
		n++;
	}
	if (in.g_y + in.g_h < r->g_y + r->g_h) {	/* below */
		out[n] = *r;
		out[n].g_y = in.g_y + in.g_h;
		out[n].g_h = r->g_y + r->g_h - out[n].g_y;
		n++;
	}
	if (in.g_x > r->g_x) {		/* left */
		out[n].g_x = r->g_x;
		out[n].g_y = in.g_y;
		out[n].g_w = in.g_x - r->g_x;
		out[n].g_h = in.g_h;
		n++;
	}
	if (in.g_x + in.g_w < r->g_x + r->g_w) {	/* right */
		out[n].g_x = in.g_x + in.g_w;
		out[n].g_y = in.g_y;
		out[n].g_w = r->g_x + r->g_w - out[n].g_x;
		out[n].g_h = in.g_h;
		n++;
	}
	return n;
}

static void fill_black(const GRECT *r) {
	short pxy[4];

	pxy[0] = r->g_x; pxy[1] = r->g_y;
	pxy[2] = r->g_x + r->g_w - 1; pxy[3] = r->g_y + r->g_h - 1;
	vswr_mode(vh, MD_REPLACE);
	vsf_interior(vh, FIS_SOLID);
	vsf_perimeter(vh, 0);
	vsf_color(vh, G_BLACK);
	vr_recfl(vh, pxy);
}

/* Full screen: what of dirty is in the picture, with black around it and
 * the icon bar (if it is up) left alone */
static void paint_fs(const GRECT *dirty, MFDB *src, MFDB *screen) {
	GRECT r = *dirty, part[4], pic;
	int n, i;

	if (!clip(&r, &fs_scr)) return;
	if (bar_vis) {
		n = minus(&r, &bar_box, part);
	} else {
		part[0] = r;
		n = 1;
	}
	graf_mouse(M_OFF, NULL);
	for (i = 0; i < n; i++) {
		GRECT in;

		pic = fs_pic;
		pic.g_w = src->fd_w;
		pic.g_h = src->fd_h;
		in = pic;
		/* black where the picture does not reach */
		if (!clip(&in, &part[i]) || in.g_w != part[i].g_w || in.g_h != part[i].g_h)
			fill_black(&part[i]);
		if (clip(&pic, &part[i])) draw_pic(&pic, &fs_pic, src, screen);
	}
	graf_mouse(M_ON, NULL);
}

/* Draws what of dirty (screen pixels) shows of the window */
static void paint(const GRECT *dirty) {
	GRECT work, desk, r, pic;
	MFDB src, screen;

	if (win < 0 || (!zoomed && !iconified)) return;
	memset(&screen, 0, sizeof(screen));
	memset(&src, 0, sizeof(src));
	src.fd_addr = zoomed;
	src.fd_w = pic_w * pic_scale;
	src.fd_h = pic_h * pic_scale;
	src.fd_wdwidth = zoom_words;
	src.fd_nplanes = 1;
	if (fs_on) {
		if (zoomed) paint_fs(dirty, &src, &screen);
		return;
	}
	wind_update(BEG_UPDATE);
	graf_mouse(M_OFF, NULL);
	wind_get_grect(0, WF_WORKXYWH, &desk);
	wind_get_grect(win, WF_WORKXYWH, &work);
	wind_get_grect(win, WF_FIRSTXYWH, &r);
	while (r.g_w > 0 && r.g_h > 0) {
		pic.g_x = work.g_x; pic.g_y = work.g_y;
		pic.g_w = src.fd_w; pic.g_h = src.fd_h;
		if (iconified) {
			if (clip(&r, dirty) && clip(&r, &desk) && clip(&r, &work))
				paint_icon(&work, &r);
		} else if (clip(&r, dirty) && clip(&r, &desk) && clip(&pic, &r)) {
			draw_pic(&pic, &work, &src, &screen);
		}
		wind_get_grect(win, WF_NEXTXYWH, &r);
	}
	graf_mouse(M_ON, NULL);
	wind_update(END_UPDATE);
}

static void paint_rows(int y0, int y1) {
	GRECT work, r;

	if (iconified) return;		/* it keeps its icon */
	if (fs_on)
		work = fs_pic;
	else
		wind_get_grect(win, WF_WORKXYWH, &work);
	r.g_x = work.g_x;
	r.g_w = pic_w * pic_scale;
	r.g_y = work.g_y + y0 * pic_scale;
	r.g_h = (y1 - y0) * pic_scale;
	paint(&r);
}

/* ------------------------------------------------------------ full screen */

/* The zoom factor and place of the picture on the screen: as large as a
 * whole factor allows (at most 3), in the middle, with its left edge on a
 * word boundary; a screen with fewer rows than the picture shows its
 * middle */
static int fs_layout(int width, int height) {
	int s = 3;

	while (s > 1 && (width * s > scr_w || height * s > scr_h)) s--;
	fs_pic.g_w = width * s;
	fs_pic.g_h = height * s;
	fs_pic.g_x = ((scr_w - fs_pic.g_w) / 2) & ~15;
	fs_pic.g_y = (scr_h - fs_pic.g_h) / 2;
	return s;
}

static int fs_enter(void) {
	if (fs_on || win < 0 || iconified || !pic_w) return FALSE;
	wind_get_grect(win, WF_CURRXYWH, &win_saved);
	wind_close(win);
	fs_scr.g_x = 0; fs_scr.g_y = 0; fs_scr.g_w = scr_w; fs_scr.g_h = scr_h;
	fs_desk = fs_scr;
	/* As SDL's GEM driver: the AES is locked (the menu bar is ours and
	 * keeps us in front), and the screen is reserved */
	wind_update(BEG_UPDATE);
	wind_update(BEG_MCTRL);
	form_dial(FMD_START, 0, 0, 0, 0, fs_desk.g_x, fs_desk.g_y, fs_desk.g_w, fs_desk.g_h);
	fs_on = TRUE;
	if (fs_hook) fs_hook(TRUE);
	graf_mouse(ARROW, NULL);
	graf_mouse(M_OFF, NULL);
	fill_black(&fs_scr);
	graf_mouse(M_ON, NULL);
	cursor_off = FALSE;
	bar_vis = FALSE;
	shown_valid = 0;
	return TRUE;
}

static void fs_leave(void) {
	if (!fs_on) return;
	/* The keys go back to the AES while it is still locked and quiet */
	if (fs_hook) fs_hook(FALSE);
	if (cursor_off) graf_mouse(M_ON, NULL);
	cursor_off = FALSE;
	bar_vis = FALSE;
	/* Restore the screen: the AES redraws everything */
	form_dial(FMD_FINISH, 0, 0, 0, 0, fs_desk.g_x, fs_desk.g_y, fs_desk.g_w, fs_desk.g_h);
	wind_update(END_MCTRL);
	wind_update(END_UPDATE);
	fs_on = FALSE;
	if (fs_hook) fs_hook(-1);		/* the menu bar again */
	wind_open_grect(win, &win_saved);
	shown_valid = 0;
}

int nv_fullscreen_active(void) { return fs_on; }
int nv_fullscreen_wanted(void) { return fs_want; }

void nv_set_fullscreen_hook(void (*hook)(int locked)) {
	fs_hook = hook;
}

void nv_fullscreen_pause(void) {
	fs_leave();
}

void nv_fullscreen_resume(void) {
	if (fs_want && !fs_on && !fs_enter()) fs_want = FALSE;
}

void nv_fullscreen_set(int want) {
	fs_want = want ? TRUE : FALSE;
	if (fs_want)
		nv_fullscreen_resume();
	else
		fs_leave();
}

void nv_cursor(int show) {
	if (!fs_on) return;
	if (show && cursor_off) {
		graf_mouse(M_ON, NULL);
		cursor_off = FALSE;
	} else if (!show && !cursor_off) {
		graf_mouse(M_OFF, NULL);
		cursor_off = TRUE;
	}
}

/* ------------------------------------------------------------ the icon bar */

/* The old sz81's control bar: icons 16 x 16 from data/sz81icons.bmp, side
 * by side on black, in the middle of the top edge of the screen, in groups.
 * The last one, to the window, is drawn here */
#define BAR_ICON_N 14			/* the icons in the bitmap */

static const struct {
	int id, x;			/* the icon bitmap's column; -1: drawn */
	int gap;			/* more space in front of it, in 1/3 of an icon */
} bar_items[BAR_COUNT] = {
	{ BAR_EXIT, 0, 0 }, { BAR_RESET, 16, 0 },
	{ BAR_INVERT, 96, 1 },
	{ BAR_SAVE, 160, 1 }, { BAR_LOAD, 176, 0 }, { BAR_FILE, 192, 0 },
	{ BAR_OPTIONS, 208, 1 }, { BAR_WINDOW, -1, 0 },
};

static void bar_slot(int i, int *x) {
	int k, pos = 0;

	for (k = 0; k <= i; k++)
		pos += bar_items[k].gap * 6 * bar_s + 18 * bar_s;
	*x = bar_box.g_x + pos - 18 * bar_s;
}

static void bar_pens(void) {
	int i;

	for (i = 0; i < bar_icons.ncolors && i < 18; i++) {
		unsigned long rgb = (unsigned long)bar_icons.colors[i].r << 16 |
			(unsigned long)bar_icons.colors[i].g << 8 | bar_icons.colors[i].b;

		if (planes > 8) {
			bar_pen[i] = 210 + i;
			own_pen(bar_pen[i], rgb);
		} else {
			bar_pen[i] = nearest_of(rgb, planes >= 8 ? 256 : 16);
		}
	}
	bar_pen_set = 1;
}

static void bar_rect(short x, short y, short w, short h, short pen) {
	short pxy[4];

	pxy[0] = x; pxy[1] = y; pxy[2] = x + w - 1; pxy[3] = y + h - 1;
	vsf_color(vh, pen);
	vr_recfl(vh, pxy);
}

static void bar_draw_one(int i) {
	int x, xs = bar_items[i].x, y, run, px;
	short top = bar_box.g_y + bar_s;

	bar_slot(i, &x);
	x += bar_s;
	if (i == BAR_INVERT && emulator.invert) xs = 112;
	if (xs < 0) {			/* "back to the window": a small window */
		bar_rect(x, top, 16 * bar_s, 16 * bar_s, G_WHITE);
		bar_rect(x + 2 * bar_s, top + 5 * bar_s, 12 * bar_s, 9 * bar_s, G_BLACK);
		return;
	}
	if (!bar_icons.pixels) return;
	for (y = 0; y < 16; y++) {
		const unsigned char *s = bar_icons.pixels + (long)y * bar_icons.w + xs;

		for (px = 0; px < 16; px += run) {
			for (run = 1; px + run < 16 && s[px + run] == s[px]; run++)
				;
			bar_rect(x + px * bar_s, top + y * bar_s, run * bar_s, bar_s,
				bar_pen[s[px]]);
		}
	}
}

static void bar_geometry(void) {
	int x, last = BAR_COUNT - 1;

	bar_s = scr_w >= 640 && scr_h >= 400 ? 2 : 1;
	bar_box.g_x = 0;
	bar_slot(last, &x);
	bar_box.g_w = x + 18 * bar_s;
	bar_box.g_x = (scr_w - bar_box.g_w) / 2;
	bar_box.g_y = 0;
	bar_box.g_h = 18 * bar_s;
}

static void bar_draw(void) {
	int i;

	graf_mouse(M_OFF, NULL);
	vswr_mode(vh, MD_REPLACE);
	vsf_interior(vh, FIS_SOLID);
	vsf_perimeter(vh, 0);
	bar_rect(bar_box.g_x, bar_box.g_y, bar_box.g_w, bar_box.g_h, G_BLACK);
	for (i = 0; i < BAR_COUNT; i++) bar_draw_one(i);
	graf_mouse(M_ON, NULL);
	bar_inv = emulator.invert;
}

void nv_bar_show(int show) {
	if (!fs_on || show == bar_vis) return;
	if (show) {
		if (!bar_pen_set) bar_pens();
		bar_geometry();
		bar_vis = TRUE;
		bar_draw();
	} else {
		bar_vis = FALSE;
		paint(&bar_box);
	}
}

int nv_bar_shown(void) { return bar_vis; }

void nv_bar_refresh(void) {
	int x;

	if (!bar_vis || bar_inv == emulator.invert) return;
	bar_inv = emulator.invert;
	graf_mouse(M_OFF, NULL);
	bar_slot(BAR_INVERT, &x);
	bar_rect(x, bar_box.g_y, 18 * bar_s, bar_box.g_h, G_BLACK);
	bar_draw_one(BAR_INVERT);
	graf_mouse(M_ON, NULL);
}

int nv_bar_hit(short x, short y, int *inside) {
	int i, sx;

	*inside = bar_vis && y < bar_box.g_h + 8 * bar_s;
	if (!bar_vis || y >= bar_box.g_h || x < bar_box.g_x ||
			x >= bar_box.g_x + bar_box.g_w)
		return -1;
	for (i = 0; i < BAR_COUNT; i++) {
		bar_slot(i, &sx);
		if (x >= sx && x < sx + 18 * bar_s) return bar_items[i].id;
	}
	return -1;
}

void nv_picture(const unsigned char *bmp, const unsigned char *chroma,
		int width, int height, int stride, int scale, unsigned long ink,
		unsigned long paper) {
	int y, first = -1, last = 0, all, colour;

	if (scale > 3) scale = 3;
	if (fs_on) scale = fs_layout(width, height);
	/* Fewer than 16 colours would merge Chroma's: then black and white */
	colour = chroma && planes >= 4 && width / 8 <= 1024;
	if (width != pic_w || height != pic_h || scale != pic_scale || stride != pic_stride) {
		pic_w = width; pic_h = height; pic_scale = scale; pic_stride = stride;
		zoom_words = (width * scale + 15) / 16;
		free(zoomed);
		free(shown);
		free(shown_col);
		zoomed = calloc((long)zoom_words * 2, (long)height * scale);
		shown = malloc((long)stride * height);
		shown_col = malloc((long)stride * height);
		if (!zoomed || !shown || !shown_col) {
			free(zoomed);
			zoomed = NULL;
			pic_w = 0;
			return;
		}
		shown_valid = 0;
	}
	all = !shown_valid || colour != in_colour;
	in_colour = colour;
	if (colour && !chroma_pens_set) set_chroma_pens();
	if (all || ink != pic_ink || paper != pic_paper) {
		set_colours(ink, paper);
		all = 1;
	}
	/* Zoom the rows that changed, and draw them in bands: rows close
	 * together go in one */
	for (y = 0; y < height; y++) {
		const unsigned char *s = bmp + (long)y * stride;
		int changed = all || memcmp(shown + (long)y * stride, s, width / 8) ||
			(colour && memcmp(shown_col + (long)y * stride,
				chroma + (long)y * stride, width / 8));

		if (changed) {
			memcpy(shown + (long)y * stride, s, width / 8);
			if (colour)
				memcpy(shown_col + (long)y * stride,
					chroma + (long)y * stride, width / 8);
			else
				zoom_row(s, y);
			if (first >= 0 && y - last > 8) {
				paint_rows(first, last);
				first = -1;
			}
			if (first < 0) first = y;
			last = y + 1;
		}
	}
	if (first >= 0) paint_rows(first, last);
	shown_valid = 1;
}

/* ------------------------------------------------------------ the AES */

void nv_alert(const char *text) {
	nv_fullscreen_pause();		/* no alert over a locked screen */
	form_alert(1, text);
}

void nv_title(const char *t) {
	snprintf(title, sizeof(title), "%s", t);
	if (win >= 0 && !iconified) wind_set_str(win, WF_NAME, title);
}

int nv_focus(void) {
	short top, d;

	if (fs_on) return TRUE;
	wind_get(0, WF_TOP, &top, &d, &d, &d);
	return win >= 0 && top == win;
}

static void window_message(const short *msg) {
	GRECT r;

	if (msg[0] == AP_TERM) {
		emulator_exit();
		return;
	}
	if (msg[3] != win) return;
	r.g_x = msg[4]; r.g_y = msg[5]; r.g_w = msg[6]; r.g_h = msg[7];
	switch (msg[0]) {
		case WM_REDRAW:
			paint(&r);
			break;
		case WM_TOPPED:
			wind_set(win, WF_TOP, 0, 0, 0, 0);
			break;
		case WM_MOVED:
			if (!iconified) r.g_x = snapped_x(r.g_x);
			wind_set_grect(win, WF_CURRXYWH, &r);
			break;
		case WM_ICONIFY:
		case WM_ALLICONIFY:
			wind_set_grect(win, WF_ICONIFY, &r);
			wind_set_str(win, WF_NAME, " sz81 ");
			iconified = 1;
			break;
		case WM_UNICONIFY:
			wind_set_grect(win, WF_UNICONIFY, &r);
			wind_set_str(win, WF_NAME, title);
			iconified = 0;
			shown_valid = 0;	/* draw it all, also without a WM_REDRAW */
			break;
		case WM_CLOSED:
			emulator_exit();
			break;
	}
}

/* All that the AES has waiting. The keys come from the IKBD hook, so those
 * the AES reports are only taken away; a button press goes to atari.c */
void nv_pump(void) {
	short msg[8], mx, my, mb, ks, key, br, got, flags;
	int n;

	for (n = 0; n < 32; n++) {
		flags = MU_MESAG | MU_KEYBD | MU_TIMER;
		graf_mkstate(&mx, &my, &mb, &ks);
		if (n == 0 && !(mb & 1)) flags |= MU_BUTTON;
		got = evnt_multi(flags, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, msg, 0,
			&mx, &my, &mb, &ks, &key, &br);
		if ((got & MU_BUTTON) && button_hook) button_hook(mx, my, mb, ks, br);
		if ((got & MU_MESAG) && !(message_hook && message_hook(msg)))
			window_message(msg);
		if (!(got & (MU_MESAG | MU_KEYBD))) break;
	}
}

void nv_exit(void) {
	if (handle < 0) return;
	fs_want = FALSE;
	fs_leave();
	if (win >= 0) {
		wind_close(win);
		wind_delete(win);
		win = -1;
	}
	pic_free(&icon);
	pic_free(&bar_icons);
	v_clsvwk(vh);
	appl_exit();
	handle = -1;
}
