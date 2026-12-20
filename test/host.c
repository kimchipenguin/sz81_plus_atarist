/* host.c - the test net: the whole of sz81 on the Mac, driven by a script
 *
 * The Atari build's sources with native.c; this file stands in for
 * atari.c and native_gem.c, and replaces what depends on time or an audio
 * device, so a run is repeatable. See
 * host_test.sh and readme.txt.
 *
 * Script lines: <poll> <command> [arguments]. A "poll" is one call of
 * check_events(), i.e. one emulated frame (also while sz81 holds the
 * emulator for a dialog).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <dirent.h>
#include <zlib.h>
#include "keys.h"
#include "sz81.h"
#include "common.h"
#include "sound.h"
#include "z80.h"
#include "sz81.h"
#include "atari.h"
#include "emu_sound.h"
#include "native.h"
#include "chroma.h"
int get_filename_next_highest(char *dir, char *format);

extern int signal_int_flag;
extern unsigned char *const scrnbmp;

static long polls;
static uint64_t sound_hash = 1469598103934665603ULL;
static long sound_samples, sound_loud;

static uint64_t fnv(uint64_t h, const void *p, size_t n) {
	const unsigned char *c = p;

	while (n--) h = (h ^ *c++) * 1099511628211ULL;
	return h;
}

/* ------------------------------------------------------ time, made steady */

uint32_t get_ticks(void) { return (uint32_t)(polls * 20); }
void delay_ms(uint32_t ms) { (void)ms; signal_int_flag = 1; }
/* instead of atari_sound.c: the samples stay as sz81 makes them */
void front_sound_lock(int on) { (void)on; }
int audio_init(int freq, int *stereo, int *sixteenbit) {
	(void)stereo;
	emu_sound_flush();
	emu_sound_opened(freq);
	*sixteenbit = 0;
	return 0;
}
void audio_end(void) { emu_sound_closed(); }
/* instead of native_gem.c */
int nv_init(void) { return 1; }
void nv_desktop(int *w, int *h) { *w = 1024; *h = 768; }
int nv_open_window(int width, int height, int scale) { (void)width; (void)height; (void)scale; return 1; }
void nv_picture(const unsigned char *bmp, const unsigned char *chroma, int width,
	int height, int stride, int scale, unsigned long ink, unsigned long paper) {
	(void)bmp; (void)chroma; (void)width; (void)height; (void)stride; (void)scale; (void)ink; (void)paper;
}
void nv_title(const char *title) { (void)title; }
int nv_focus(void) { return 1; }
void nv_pump(void) { }
void nv_alert(const char *text) { printf("alert %s\n", text); }
void nv_exit(void) { }
void atari_function_key(int sym) { printf("function key %d\n", sym == KEY_F1 ? 1 : 2); }

/* What the audio callback would have played since the last poll */
static void sound_drain(void) {
	while (audio.buffer_start != audio.buffer_end) {
		unsigned char s = audio.buffer[audio.buffer_start];

		sound_hash = fnv(sound_hash, &s, 1);
		sound_samples++;
		if (s != 128 && s != 0) sound_loud++;
		audio.buffer_start = (audio.buffer_start + 1) % SOUND_BUFFER_SIZE;
	}
}

/* ------------------------------------------------------------ the script */

#define MAXCMD 600
static struct { long poll; char line[160]; } cmds[MAXCMD];
static int ncmds, next_cmd;
static char file_request[256];

static const struct { const char *name; KeySym sym; } keys[] = {
	{ "return", KEY_RETURN }, { "space", KEY_SPACE }, { "shift", KEY_LSHIFT },
	{ "period", KEY_PERIOD }, { "up", KEY_UP }, { "down", KEY_DOWN },
	{ "left", KEY_LEFT }, { "right", KEY_RIGHT }, { "backspace", KEY_BACKSPACE },
	{ "escape", KEY_ESCAPE }, { "minus", KEY_MINUS }, { "equals", KEY_EQUALS },
	{ "f1", KEY_F1 }, { "f2", KEY_F2 }, { "f4", KEY_F4 }, { "f5", KEY_F5 },
	{ "f8", KEY_F8 }, { "f12", KEY_F12 },
};

static KeySym key_sym(const char *s) {
	unsigned i;

	if (strlen(s) == 1) return (KeySym)s[0];
	for (i = 0; i < sizeof(keys) / sizeof(*keys); i++)
		if (!strcmp(s, keys[i].name)) return keys[i].sym;
	fprintf(stderr, "host: unknown key %s\n", s);
	exit(2);
}

static void push_key(KeySym sym, int down) {
	InputEvent e;

	memset(&e, 0, sizeof(e));
	e.type = down ? EV_KEYDOWN : EV_KEYUP;
	e.key.state = down ? EV_PRESSED : EV_RELEASED;
	e.key.keysym.sym = sym;
	push_event(&e);
}

static void check(void) {
	uint64_t seed = 1469598103934665603ULL;
	int y, bytes = disp.width / 8;
	uint64_t pic = seed, surf = seed;

	for (y = 0; y < disp.height; y++)
		pic = fnv(pic, scrnbmp + y * disp.stride_byte, bytes);
	printf("poll %ld picture %016llx surface %016llx %dx%d sound %016llx %ld/%ld model %d ram %d\n",
		polls, (unsigned long long)pic, (unsigned long long)surf,
		0, 0,
		(unsigned long long)sound_hash,
		sound_loud, sound_samples, *emulator.model, emulator.ramsize);
	if (chromamode) {		/* the colour bytes with the picture */
		uint64_t col = 1469598103934665603ULL;
		int y;

		for (y = 0; y < disp.height; y++)
			col = fnv(col, scrnbmpc + y * disp.stride_byte, disp.width / 8);
		printf("poll %ld chroma %d colours %016llx\n", polls, chromamode,
			(unsigned long long)col);
	}
	/* What the settings switched in the core */
	printf("poll %ld core wrx %d qsudg %d chr128 %d m1not %d lowram %d ay %d type %d vsync %d stereo %d acb %d invert %d\n",
		polls, useWRX, useQSUDG, chr128, m1not, LowRAM, sound_ay, sound_ay_type,
		sound_vsync, sound_stereo, sound_stereo_acb, emulator.invert);
}

static unsigned long be32(const unsigned char *p) {
	return (unsigned long)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

/* The newest screenshot against the surface it was taken of: every pixel */
static void screenshot_compare(void) {
	static unsigned char file[1 << 20], comp[1 << 20], raw[1 << 22];
	char name[300], best[64] = "";
	unsigned char plte[3 * 16] = { 0 };
	int depth = 1;
	unsigned long n, pos = 8, clen = 0, w = 0, h = 0;
	uLongf rawlen = sizeof(raw);
	struct dirent *d;
	DIR *dir = opendir("local/scnsht");
	long x, y, bad = 0;
	FILE *f;

	while (dir && (d = readdir(dir)))
		if (strstr(d->d_name, ".png") && strcmp(d->d_name, best) > 0)
			snprintf(best, sizeof(best), "%s", d->d_name);
	if (dir) closedir(dir);
	snprintf(name, sizeof(name), "local/scnsht/%s", best);
	if (!best[0] || !(f = fopen(name, "rb"))) { printf("poll %ld screenshot missing\n", polls); return; }
	n = fread(file, 1, sizeof(file), f);
	fclose(f);
	while (pos + 12 <= n) {
		unsigned long len = be32(file + pos);
		const unsigned char *data = file + pos + 8;

		if (!memcmp(file + pos + 4, "IHDR", 4)) {
			w = be32(data); h = be32(data + 4);
			depth = data[8];
			if ((depth != 1 && depth != 4) || data[9] != 3) w = 0;
		} else if (!memcmp(file + pos + 4, "PLTE", 4) && len <= sizeof(plte))
			memcpy(plte, data, len);
		else if (!memcmp(file + pos + 4, "IDAT", 4)) { memcpy(comp + clen, data, len); clen += len; }
		if (be32(data + len) != crc32(0, file + pos + 4, len + 4)) bad++;
		pos += len + 12;
	}
	if (!w || uncompress(raw, &rawlen, comp, clen) != Z_OK || rawlen != h * (1 + (w * depth + 7) / 8) ||
		(long)w != disp.width * video.scale || (long)h != disp.height * video.scale) {
		printf("poll %ld screenshot %s unreadable or %lux%lu\n", polls, best, w, h);
		return;
	}
	for (y = 0; y < (long)h; y++)
		for (x = 0; x < (long)w; x++) {
			int bit = (raw[y * (1 + (w * depth + 7) / 8) + 1 + x * depth / 8] >>
				(8 - depth - x * depth % 8)) & ((1 << depth) - 1);
			/* against the ZX picture itself, and its two colours */
			long sx = x / video.scale, sy = y / video.scale;
			int want = (scrnbmp[sy * disp.stride_byte + sx / 8] >> (7 - sx % 8)) & 1;
			uint32_t ink = emulator.invert ? colours.emu_bg : colours.emu_fg;
			uint32_t pap = emulator.invert ? colours.emu_fg : colours.emu_bg;
			uint32_t rgb = (uint32_t)plte[bit * 3] << 16 | plte[bit * 3 + 1] << 8 | plte[bit * 3 + 2];

			if (chromamode) {
				unsigned char c = scrnbmpc[sy * disp.stride_byte + sx / 8];

				want = want ? c & 15 : c >> 4;
				rgb = (uint32_t)plte[bit * 3] << 16 | plte[bit * 3 + 1] << 8 | plte[bit * 3 + 2];
				if (depth != 4 || bit != want || rgb != chroma_rgb[want]) bad++;
			} else if (bit != want || rgb != (bit ? ink : pap)) bad++;
		}
	printf("poll %ld screenshot %s %lux%lu differing pixels %ld\n", polls, best, w, h, bad);
}

static void run_command(const char *line) {
	char cmd[32] = "", a[128] = "", b[32] = "";
	int n = sscanf(line, "%31s %127s %31s", cmd, a, b);

	if (n < 1) return;
	if (!strcmp(cmd, "check")) {
		check();
	} else if (!strcmp(cmd, "key")) {		/* key <name> down|up */
		push_key(key_sym(a), !strcmp(b, "down"));
	} else if (!strcmp(cmd, "joy")) {		/* joy <button> down|up */
		InputEvent e;

		memset(&e, 0, sizeof(e));
		e.type = !strcmp(b, "down") ? EV_JOYBUTTONDOWN : EV_JOYBUTTONUP;
		e.jbutton.button = atoi(a);
		e.jbutton.state = !strcmp(b, "down") ? EV_PRESSED : EV_RELEASED;
		push_event(&e);
	} else if (!strcmp(cmd, "load")) {		/* load <file>, as File > Open */
		snprintf(file_request, sizeof(file_request), "%s", a);
		toggle_ldfile_state();
	} else if (!strcmp(cmd, "savestate")) {		/* savestate <slot 0-8> */
		save_state_dialog_slots_populate();	/* makes the folders */
		printf("savestate %s -> %d\n", a, save_file(atoi(a), SAVE_FILE_METHOD_STATESAVE));
	} else if (!strcmp(cmd, "loadstate")) {
		save_state_dialog_slots_populate();
		printf("loadstate %s -> %d\n", a, load_file(atoi(a), LOAD_FILE_METHOD_STATELOAD));
		refresh_screen = 1;
	} else if (!strcmp(cmd, "set")) {		/* set <setting> <value> */
		int v = atoi(b);

		if (!strcmp(a, "model")) *emulator.model = v;
		else if (!strcmp(a, "ram")) emulator.ramsize = v;
		else if (!strcmp(a, "m1not")) emulator.m1not = v;
		else if (!strcmp(a, "wrx")) emulator.wrx = v;
		else if (!strcmp(a, "chrgen")) emulator.chrgen = v;
		else if (!strcmp(a, "invert")) emulator.invert = v;
		else if (!strcmp(a, "frameskip")) emulator.frameskip = v;
		else if (!strcmp(a, "device")) audio.device = v;
		else if (!strcmp(a, "stereo")) audio.stereo = v;
		else if (!strcmp(a, "volume")) audio.volume = v;
		else if (!strcmp(a, "repeat")) key_repeat.delay = v;
		else { fprintf(stderr, "host: unknown setting %s\n", a); exit(2); }
		rcfile.rewrite = TRUE;
	} else if (!strcmp(cmd, "poke")) {		/* poke <address> <byte,byte,...> */
		int addr = atoi(a);
		char *p = strchr(strchr(line, ' ') + 1, ' ');

		while (p) {
			store(addr, atoi(++p)); addr++;
			p = strchr(p, ',');
		}
	} else if (!strcmp(cmd, "screenshot")) {
		save_screenshot();
		screenshot_compare();
	} else if (!strcmp(cmd, "reset")) {
		emulator_reset();
	} else if (!strcmp(cmd, "quit")) {
		emulator_exit();
	} else {
		fprintf(stderr, "host: unknown command %s\n", cmd);
		exit(2);
	}
}

/* ------------------------------------------------------ instead of atari.c */

char *atari_file_request_retval;

int atari_aes_available(void) { return 1; }
void atari_dhst(const char *path) { (void)path; }

char *atari_file_request(const char *title) {
	(void)title;
	return atari_file_request_retval = file_request[0] ? file_request : NULL;
}

void atari_poll(void) {
	sound_drain();
	polls++;
	while (next_cmd < ncmds && cmds[next_cmd].poll <= polls)
		run_command(cmds[next_cmd++].line);
	if (polls > 100000) {
		fprintf(stderr, "host: the script did not quit\n");
		exit(2);
	}
}

void atari_idle(int ms) { (void)ms; signal_int_flag = 1; }
void atari_sound_poll(void) { }
void atari_sound_hush(void) { }
void atari_palette_load(const char *program) { (void)program; }
void atari_gem_exit(void) { }
int atari_sstate_dialog(int mode) { (void)mode; return 0; }

/* ------------------------------------------------------------------ main */

#undef main
int sz81_main(int argc, char *argv[]);
#define sz81_main sz81_main

int main(int argc, char *argv[]) {
	static char *args[] = { "sz81", NULL };
	char line[200];
	FILE *f;
	long poll;
	int used;

	if (argc != 2 || !(f = fopen(argv[1], "r"))) {
		fprintf(stderr, "usage: sz81host <script>\n");
		return 2;
	}
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\r\n")] = 0;
		if (line[0] == '#' || sscanf(line, "%ld %n", &poll, &used) < 1) continue;
		if (ncmds == MAXCMD) { fprintf(stderr, "host: script too long\n"); return 2; }
		cmds[ncmds].poll = poll;
		snprintf(cmds[ncmds].line, sizeof(cmds[ncmds].line), "%s", line + used);
		ncmds++;
	}
	fclose(f);
	setvbuf(stdout, NULL, _IOLBF, 0);
	return sz81_main(1, args);
}
