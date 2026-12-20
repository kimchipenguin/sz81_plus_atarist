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

/* Draws what of dirty (screen pixels) shows of the window */
static void paint(const GRECT *dirty) {
	GRECT work, desk, r, pic;
	MFDB src, screen;
	short pxy[8];

	if (win < 0 || (!zoomed && !iconified)) return;
	memset(&screen, 0, sizeof(screen));
	memset(&src, 0, sizeof(src));
	src.fd_addr = zoomed;
	src.fd_w = pic_w * pic_scale;
	src.fd_h = pic_h * pic_scale;
	src.fd_wdwidth = zoom_words;
	src.fd_nplanes = 1;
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
			if (in_colour) {
				paint_chroma(&pic, &work, &src, &screen);
				wind_get_grect(win, WF_NEXTXYWH, &r);
				continue;
			}
			pxy[0] = pic.g_x - work.g_x; pxy[1] = pic.g_y - work.g_y;
			pxy[2] = pxy[0] + pic.g_w - 1; pxy[3] = pxy[1] + pic.g_h - 1;
			pxy[4] = pic.g_x; pxy[5] = pic.g_y;
			pxy[6] = pic.g_x + pic.g_w - 1; pxy[7] = pic.g_y + pic.g_h - 1;
			vrt_cpyfm(vh, MD_REPLACE, pxy, &src, &screen, pens);
		}
		wind_get_grect(win, WF_NEXTXYWH, &r);
	}
	graf_mouse(M_ON, NULL);
	wind_update(END_UPDATE);
}

static void paint_rows(int y0, int y1) {
	GRECT work, r;

	if (iconified) return;		/* it keeps its icon */
	wind_get_grect(win, WF_WORKXYWH, &work);
	r.g_x = work.g_x;
	r.g_w = pic_w * pic_scale;
	r.g_y = work.g_y + y0 * pic_scale;
	r.g_h = (y1 - y0) * pic_scale;
	paint(&r);
}

void nv_picture(const unsigned char *bmp, const unsigned char *chroma,
		int width, int height, int stride, int scale, unsigned long ink,
		unsigned long paper) {
	int y, first = -1, last = 0, all, colour;

	if (scale > 3) scale = 3;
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
	form_alert(1, text);
}

void nv_title(const char *t) {
	snprintf(title, sizeof(title), "%s", t);
	if (win >= 0 && !iconified) wind_set_str(win, WF_NAME, title);
}

int nv_focus(void) {
	short top, d;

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
	if (win >= 0) {
		wind_close(win);
		wind_delete(win);
		win = -1;
	}
	pic_free(&icon);
	v_clsvwk(vh);
	appl_exit();
	handle = -1;
}
