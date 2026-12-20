/* bench.c - headless Z80/ZX81 core benchmark for Atari ST.
 *
 * Links only the emulator core (z80.c, common.c, sound.c, loadp.c) with
 * stubs for the front-end hooks, boots the ROM, runs a fixed number
 * of emulated frames as fast as possible and reports the speed relative
 * to a real ZX81/ZX80 (50 frames per second).  The final screen bitmap
 * is written to BENCH.PBM so the emulation can be checked visually.
 *
 * usage: bench [frames] [zx80 | file.p [udg|chr128|wrx|chroma[-attr]...]]
 *
 * With a .p file the keys type LOAD "" from frame 200 and RUN from frame
 * 300, a display mode switches on at frame 400 (see testprog.c); the time
 * is taken over the frames after 350 (after 400 with a mode).
 *
 * build, in source/ (C core):
 *   m68k-atari-mint-gcc -m68000 -O2 -fomit-frame-pointer -fcommon -I. \
 *     -DVERSION=\"bench\" -DPACKAGE_DATA_DIR=\"data\" atari/bench.c z80.c \
 *     common.c sound.c loadp.c -o bench.tos
 * For the assembler core as in the program add -DZ80_ASM -DNO_Z80_REGVARS
 * (and -DZ80ASM_68000 on the 68000) and the output of
 * "python3 atari/gen_z80asm.py" as a .S file.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../common.h"
#include "../sound.h"
#include "../z80.h"
#include "../sz81.h"
#include "../loadp.h"


extern void mainloop(void);
extern void setDisplayBoundaries(void);

static long frames_wanted = 100, frames_done, frames_from;
static clock_t t0;

#include "testprog.c"

/* Front-end hooks the core calls */
void update_scrn(void) { }

void check_events(void)
{
	if (++frames_done >= frames_wanted)
		interrupted = INTERRUPT_EMULATOR_EXIT;
	if (pfile) {
		type_load(frames_done);
		if (frames_done == frames_from)
			t0 = clock();
	}
	if (dmode && frames_done == 400)
		switch_display();
}

/* frame_pause() spins on this until the timer says the next frame is due;
 * the benchmark runs unthrottled, so every frame is due at once. */
void delay_ms(uint32_t ms) { signal_int_flag = 1; }
void atari_idle(int ms) { signal_int_flag = 1; }

int save_file(int parameter, int method) { return 1; }
int filetype_casecmp(char *filename, char *filetype) { return 1; }
int audio_init(int freq, int *stereo, int *sixteenbit) { return 1; }
void audio_frame(unsigned char *data, int len) { }
void audio_end(void) { }

static int load(const char *name, unsigned char *buf, size_t len)
{
	FILE *f = fopen(name, "rb");
	size_t n = 0;

	if (f) {
		n = fread(buf, 1, len, f);
		fclose(f);
	}
	if (n != len) {
		printf("cannot read %s\n", name);
		return -1;
	}
	return 0;
}

static void dump_screen(const char *name)
{
	FILE *f = fopen(name, "wb");
	int y;

	if (!f)
		return;
	fprintf(f, "P4\n%d %d\n", disp.width, disp.height);
	for (y = 0; y < disp.height; y++)
		fwrite(scrnbmp + y * disp.stride_byte, 1, disp.width / 8, f);
	fclose(f);
}

int main(int argc, char *argv[])
{
	clock_t t1;
	long hundredths;
	static char line[80], *av[6];
	FILE *fa;

	/* under Hatari --auto: arguments from BENCH.ARG, output to BENCH.LOG */
	if (argc < 2 && (fa = fopen("BENCH.ARG", "r")) != NULL) {
		argc = 0;
		av[argc++] = "bench";
		if (fgets(line, sizeof line, fa)) {
			char *t = strtok(line, " \r\n");
			while (t && argc < 6) {
				av[argc++] = t;
				t = strtok(NULL, " \r\n");
			}
		}
		fclose(fa);
		argv = av;
		freopen("BENCH.LOG", "w", stdout);
		setvbuf(stdout, NULL, _IONBF, 0);
	}

	if (argc > 1)
		frames_wanted = atol(argv[1]);
	zx80 = argc > 2 && !strcmp(argv[2], "zx80");
	if (argc > 2 && !zx80) {
		pfile = argv[2];
		frames_from = 350;
		if (argc > 3) {
			dmode = argv[3];
			frames_from = 400;
		}
		frames_wanted += frames_from;
	}

	emulator.model = &zx80;
	emulator.wrx = HIRESWRX;
	emulator.chrgen = CHRGENSINCLAIR;
	emulator.ramsize = 16;
	emulator.speed = 20;
	emulator.state = 1;

	if (load("zx81.rom", zx81rom.data, 8192) || load("zx80.rom", zx80rom.data, 4096))
		return 1;

	initdisplay();
	setDisplayBoundaries();
	initmem();

	printf("sz81 core bench: %s, %ld frames\n", zx80 ? "ZX80" : "ZX81", frames_wanted);
	t0 = clock();
	mainloop();
	t1 = clock();

	hundredths = (long)(t1 - t0) * 100 / CLOCKS_PER_SEC;
	if (hundredths < 1)
		hundredths = 1;
	frames_done -= frames_from;
	printf("%ld frames in %ld.%02ld s\n", frames_done, hundredths / 100, hundredths % 100);
	/* real machine: 50 frames/s -> percent = frames * 200 / hundredths */
	printf("speed: %ld.%ld%% of real time\n",
		frames_done * 200 / hundredths, frames_done * 2000 / hundredths % 10);
	dump_screen("bench.pbm");
	printf("done\n");
	return 0;
}
