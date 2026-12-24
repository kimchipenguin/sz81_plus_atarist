/* native.h - the native front end (no SDL): what native.c, which has the
 * logic, asks of the screen side, native_gem.c (and the Mac test) */
#ifndef NATIVE_H
#define NATIVE_H

/* The window: opened at width x height ZX pixels, zoomed scale times */
int nv_init(void);			/* with the AES; returns FALSE on error */
void nv_desktop(int *w, int *h);
int nv_open_window(int width, int height, int scale);
/* The ZX picture: 1 bit a pixel, stride bytes a row, set bits in ink. With
 * Chroma colours chroma has a colour byte for each byte of bmp (chroma.h)
 * and ink and paper are for screens with too few colours; else it is NULL.
 * Only the rows that changed are drawn */
void nv_picture(const unsigned char *bmp, const unsigned char *chroma,
	int width, int height, int stride, int scale, unsigned long ink,
	unsigned long paper);
void nv_title(const char *title);
int nv_focus(void);			/* our window is the top one */
void nv_pump(void);			/* the AES's messages */
/* atari.c's: every message first (TRUE: taken), and the left button presses
 * evnt_multi reports */
void nv_set_message_hook(int (*hook)(const short *message));
void nv_set_button_hook(void (*hook)(short x, short y, short state,
	short kstate, short clicks));
void nv_alert(const char *text);	/* a GEM alert, one button */

/* Full screen: the window is closed and the AES locked (as SDL's GEM
 * driver does), the picture is centred on a black screen, as large as a
 * whole zoom factor allows (a screen with fewer rows than the picture
 * shows its middle). Nothing of the AES can be drawn while it lasts: before
 * an alert, a selector or a window dialog atari.c calls nv_fullscreen_pause(),
 * and after them nv_fullscreen_resume() */
int nv_fullscreen_active(void);		/* the screen is ours now */
int nv_fullscreen_wanted(void);		/* active, or paused for a dialog */
void nv_fullscreen_set(int want);	/* on or off, at once */
void nv_fullscreen_pause(void);		/* leaves the screen (a window again) */
void nv_fullscreen_resume(void);	/* takes it again, if it is wanted */
/* atari.c's: called with TRUE after the AES got locked, FALSE before it is
 * let go, and -1 after it was (the menu bar has to be put up again) */
void nv_set_fullscreen_hook(void (*hook)(int locked));
void nv_cursor(int show);		/* the mouse pointer, in full screen */

/* The icon bar at the top of the full screen, for what its icons do
 * (the old sz81's control bar) */
enum { BAR_EXIT, BAR_RESET, BAR_INVERT, BAR_SAVE, BAR_LOAD, BAR_FILE,
	BAR_OPTIONS, BAR_WINDOW, BAR_COUNT };
void nv_bar_show(int show);
int nv_bar_shown(void);
/* Which icon is at x, y (-1: none); inside is set when the point is in the
 * bar or just below it */
int nv_bar_hit(short x, short y, int *inside);
void nv_bar_refresh(void);		/* the inverse icon follows the setting */
void nv_exit(void);

/* atari.c: the GEM side of the keys sz81 uses itself (F1, F2) */
void atari_function_key(int sym);

#endif
