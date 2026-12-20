/* z80test.c - lockstep test of the 68k assembler Z80 core (z80asm.S)
 * against the C core (xz80 in z80.c), on the Atari.
 *
 * Every op (all prefixes) runs from many random states, once on each core;
 * registers, tstates and all 64K of memory must come out the same. Then
 * "frames" mode boots the ROM on one core for a number of frames and
 * prints hashes of the whole machine and the screen (compare two runs).
 *
 * usage: z80test [states per op] [ramsize]
 *        z80test frames <n> <c|asm> [file.p [udg|chr128|wrx|chroma[-attr]...]]
 *
 * Under Hatari --auto (no command line) the arguments come from
 * Z80TEST.ARG and the output goes to Z80TEST.LOG, ending with "done".
 * Needs ZX81.ROM next to it for "frames".
 *
 * build, in source/ (CPU flags as for the program; -DZ80ASM_68000 only for
 * the 68000; -DZ80ASM_STEP adds the single-step entry):
 *   python3 atari/gen_z80asm.py > /tmp/z80asm.S
 *   m68k-atari-mint-gcc -m68000 -DZ80ASM_68000 -DZ80ASM_STEP -O2 -fomit-frame-pointer \
 *     -fcommon -I. -DVERSION=\"test\" -DZ80_ASM -DNO_Z80_REGVARS \
 *     -DPACKAGE_DATA_DIR=\"data\" atari/z80test.c z80.c common.c sound.c \
 *     loadp.c /tmp/z80asm.S -o z80test.tos
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../common.h"
#include "../sound.h"
#include "../z80.h"
#include "../sz81.h"
#include "../loadp.h"

extern unsigned long z80_c_step(void);
extern unsigned long z80_asm_step(void);
extern int LastInstruction, NMI_generator, VSYNC_state, HSYNC_state;
extern int SYNC_signal, psync, hsync_pending, nmi_pending, hsync_counter;
extern int RasterX, RasterY, rowcounter, sync_len;
extern unsigned long frames;
extern unsigned char *const scrnbmp, *const scrnbmpc;
extern void setDisplayBoundaries(void);

static long frames_wanted = 100, frames_done;

void update_scrn(void) { }

#include "testprog.c"

static int trace;
static unsigned long machine_hash(void);

void check_events(void)
{
	if (++frames_done >= frames_wanted)
		interrupted = INTERRUPT_EMULATOR_EXIT;
	if (trace && frames_done > frames_wanted - 16)
		printf("%4ld machine %08lx pc %04x bc %02x%02x ry %d row %d hc %d t %lu\n", frames_done,
			machine_hash(), pc, b, c, RasterY, rowcounter, hsync_counter, tstates);
	if (trace && frames_done >= frames_wanted - 8 && frames_done <= frames_wanted - 6) {
		int q;
		printf("   af %02x%02x bc %02x%02x de %02x%02x hl %02x%02x sp %04x ix %04x iy %04x i %02x code",
			a, f, b, c, d, e, h, l, sp, ix, iy, i);
		for (q = 0; q < 12; q++) printf(" %02x", mem[(pc + q) & 0x7fff]);
		printf(" stk %02x%02x %02x%02x\n", mem[sp + 1], mem[sp], mem[sp + 3], mem[sp + 2]);
	}
	if (pfile)
		type_load(frames_done);
	if (dmode && frames_done == 400)
		switch_display();
}

void delay_ms(uint32_t ms) { signal_int_flag = 1; }
void atari_idle(int ms) { signal_int_flag = 1; }
int save_file(int parameter, int method) { return 1; }
int filetype_casecmp(char *filename, char *filetype) { return 1; }
int audio_init(int freq, int *stereo, int *sixteenbit) { return 1; }
void audio_frame(unsigned char *data, int len) { }
void audio_end(void) { }

static unsigned long seed = 12345;

static unsigned rnd(void)
{
	seed = seed * 1103515245UL + 12345UL;
	return (seed >> 8) & 0xffff;
}

struct z80state {
	unsigned char a, f, b, c, d, e, h, l, a1, f1, b1, c1, d1, e1, h1, l1;
	unsigned char i, iff1, iff2, im, r, radjust, intsample;
	unsigned short pc, sp, ix, iy;
};

static void get(struct z80state *s)
{
	memset(s, 0, sizeof *s);
	s->a = a; s->f = f; s->b = b; s->c = c; s->d = d; s->e = e;
	s->h = h; s->l = l; s->a1 = a1; s->f1 = f1; s->b1 = b1; s->c1 = c1;
	s->d1 = d1; s->e1 = e1; s->h1 = h1; s->l1 = l1; s->i = i;
	s->iff1 = iff1; s->iff2 = iff2; s->im = im; s->r = r;
	s->radjust = radjust; s->intsample = intsample;
	s->pc = pc; s->sp = sp; s->ix = ix; s->iy = iy;
}

static void set(const struct z80state *s)
{
	a = s->a; f = s->f; b = s->b; c = s->c; d = s->d; e = s->e;
	h = s->h; l = s->l; a1 = s->a1; f1 = s->f1; b1 = s->b1; c1 = s->c1;
	d1 = s->d1; e1 = s->e1; h1 = s->h1; l1 = s->l1; i = s->i;
	iff1 = s->iff1; iff2 = s->iff2; im = s->im; r = s->r;
	radjust = s->radjust; intsample = s->intsample;
	pc = s->pc; sp = s->sp; ix = s->ix; iy = s->iy;
}

static void show(const char *what, const struct z80state *s, unsigned long t)
{
	printf("%s pc=%04x af=%02x%02x bc=%02x%02x de=%02x%02x hl=%02x%02x "
		"sp=%04x ix=%04x iy=%04x\n   af'=%02x%02x bc'=%02x%02x de'=%02x%02x "
		"hl'=%02x%02x i=%02x r=%02x rad=%02x iff=%d%d im=%d is=%d t=%lu\n",
		what, s->pc, s->a, s->f, s->b, s->c, s->d, s->e, s->h, s->l,
		s->sp, s->ix, s->iy, s->a1, s->f1, s->b1, s->c1, s->d1, s->e1,
		s->h1, s->l1, s->i, s->r, s->radjust, s->iff1, s->iff2, s->im,
		s->intsample, t);
}

static unsigned char *m0, *mc;
static long bad;

/* one op (bytes code[0..n-1] at a random PC) from a random state */
static void test_op(const unsigned char *code, int n)
{
	struct z80state s0, sc, sa;
	unsigned long t0, tc, ta;
	unsigned addr;
	int k;

	/* random registers; pointers anywhere but the 0FFFFh edge */
	a = rnd(); f = rnd(); b = rnd(); c = rnd(); d = rnd(); e = rnd();
	h = rnd(); l = rnd(); a1 = rnd(); f1 = rnd(); b1 = rnd(); c1 = rnd();
	d1 = rnd(); e1 = rnd(); h1 = rnd(); l1 = rnd(); i = rnd();
	iff1 = iff2 = rnd() & 1; im = rnd() & 3; r = rnd(); radjust = rnd();
	intsample = rnd() & 1;
	ix = rnd(); iy = rnd();
	if (rnd() & 1) {	/* point into RAM more often */
		h = 0x40 | (h & 0x3f); d = 0x40 | (d & 0x3f);
		b = 0x40 | (b & 0x3f); ix = 0x4000 | (ix & 0x3fff);
		iy = 0x4000 | (iy & 0x3fff);
	}
	do sp = rnd(); while (sp == 0xffff);
	if (rnd() & 1)
		sp = 0x4000 | (sp & 0x3ffe);
	pc = 0x4000 + (rnd() & 0x3fef);
	for (k = 0; k < 8; k++)		/* a few random RAM bytes */
		store(0x4000 + (rnd() & 0x3fff), rnd());
	for (k = 0; k < n; k++)
		store(pc + k, code[k]);
	for (; k < n + 4; k++)
		store(pc + k, rnd());
	/* the operand must not be the 0FFFFh word either */
	addr = mem[pc + n - 1] | mem[pc + n] << 8;
	(void)addr;

	get(&s0);
	memcpy(m0, mem, 65536);
	t0 = tstates;

	LastInstruction = 0;
	z80_c_step();
	tc = tstates - t0;
	get(&sc);
	memcpy(mc, mem, 65536);

	set(&s0);
	memcpy(mem, m0, 65536);
	tstates = t0;
	LastInstruction = 0;
	z80_asm_step();
	ta = tstates - t0;
	get(&sa);

	if (memcmp(&sc, &sa, sizeof sc) || tc != ta || memcmp(mem, mc, 65536)) {
		if (bad++ < 30) {
			printf("MISMATCH op");
			for (k = 0; k < n; k++)
				printf(" %02x", code[k]);
			printf("\n");
			show("start", &s0, 0);
			show("C    ", &sc, tc);
			show("asm  ", &sa, ta);
			for (k = 0; k < 65536; k++)
				if (mem[k] != mc[k]) {
					printf("   mem %04x: C %02x asm %02x\n", k, mc[k], mem[k]);
					break;
				}
		}
	}
	memcpy(mem, m0, 65536);		/* keep memory from wandering off */
}

static void ops(int per)
{
	static const unsigned char pre[][2] = {
		{0}, {0xcb}, {0xed}, {0xdd}, {0xfd}, {0xdd, 0xcb}, {0xfd, 0xcb}
	};
	static const int npre[] = {0, 1, 1, 1, 1, 2, 2};
	static const char *const name[] = {"", "CB", "ED", "DD", "FD", "DDCB", "FDCB"};
	unsigned char code[8];
	int g, op, k, n;

	for (g = 0; g < 7; g++) {
		long before = bad;

		for (op = 0; op < 256; op++) {
			for (k = 0; k < per; k++) {
				n = 0;
				memcpy(code, pre[g], npre[g]);
				n = npre[g];
				if (g >= 5)
					code[n++] = rnd();	/* displacement */
				code[n++] = op;
				test_op(code, n);
			}
		}
		printf("%-4s ops: %ld bad\n", name[g], bad - before);
	}
}

static unsigned long hash(const unsigned char *p, long n)
{
	unsigned long h = 5381;

	while (n--)
		h = h * 33 + *p++;
	return h;
}

static unsigned long machine_hash(void)
{
	struct z80state s;
	unsigned long v;

	get(&s);
	v = hash(mem, 65536) ^ hash((unsigned char *)&s, sizeof s) * 7;
	v ^= tstates * 31 + frames * 131 + hsync_counter * 17 + RasterX * 3 +
		RasterY * 5 + rowcounter * 11 + sync_len * 13 + NMI_generator * 19 +
		VSYNC_state * 23 + HSYNC_state * 29 + hsync_pending * 37;
	return v;
}

static void run_frames(long n, int core_c, unsigned long *mh, unsigned long *sh)
{
	frames_wanted = n;
	frames_done = 0;
	interrupted = 0;
	restore_display();
	z80_reset();
	initmem();
	z80_core_c = core_c;
	mainloop();
	*mh = machine_hash();
	*sh = hash(scrnbmp, disp.length);
	if (chromamode)
		*sh ^= hash(scrnbmpc, disp.length) * 3;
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

static int load(const char *name, unsigned char *buf, size_t len)
{
	FILE *fp = fopen(name, "rb");
	size_t n = 0;

	if (fp) {
		n = fread(buf, 1, len, fp);
		fclose(fp);
	}
	if (n != len) {
		printf("cannot read %s\n", name);
		return -1;
	}
	return 0;
}

int main(int argc, char *argv[])
{
	int per = 4;
	static char line[80], *av[6];
	FILE *fa;

	/* under Hatari --auto: arguments from Z80TEST.ARG, output to Z80TEST.LOG */
	if (argc < 2 && (fa = fopen("Z80TEST.ARG", "r")) != NULL) {
		argc = 0;
		av[argc++] = "z80test";
		if (fgets(line, sizeof line, fa)) {
			char *t = strtok(line, " \r\n");
			while (t && argc < 6) {
				av[argc++] = t;
				t = strtok(NULL, " \r\n");
			}
		}
		fclose(fa);
		argv = av;
		freopen("Z80TEST.LOG", "w", stdout);
		setvbuf(stdout, NULL, _IONBF, 0);
	}

	emulator.model = &zx80;
	emulator.wrx = HIRESWRX;
	emulator.chrgen = CHRGENSINCLAIR;
	emulator.ramsize = 16;
	emulator.speed = 20;
	emulator.state = 1;
	zx80 = 0;

	if (load("zx81.rom", zx81rom.data, 8192))
		return 1;
	initdisplay();
	setDisplayBoundaries();

	/* frames <n> <c|asm>: boot the ROM and run n frames on one core,
	 * hashes of the machine and the screen at five points on the way */
	if (argc > 3 && !strcmp(argv[1], "frames")) {
		unsigned long mh, sh;
		long nf = atol(argv[2]), step;
		int core_c = !strcmp(argv[3], "c");

		if (argc > 4)
			pfile = argv[4];
		if (argc > 5)
			dmode = argv[5];
		if (dmode && strstr(dmode, "ram56"))
			emulator.ramsize = 56;
		save_display();

		if (dmode && strstr(dmode, "stepcmp")) {
			unsigned long mh, sh;
			long n;

			run_frames(nf, 1, &mh, &sh);
			for (n = 0; n < 30000; n++) {
				unsigned char op0 = mem[pc & 0x7fff];

				if ((pc & 0x8000) && !(op0 & 0x40)) {	/* shown, a NOP */
					pc++; radjust++; tstates += 4;
					continue;
				}
				printf("%04x %02x%02x %02x%02x %02x%02x %02x%02x %04x %04x %04x %02x %lu\n", pc, a, f, b, c, d, e, h, l, sp, ix, iy, radjust, tstates);
				LastInstruction = 0;
				if (core_c) z80_c_step(); else z80_asm_step();
			}
			printf("done\n");
			return 0;
		}
		if (dmode && strstr(dmode, "trace")) {
			unsigned long mh, sh;

			trace = 1;
			run_frames(nf, core_c, &mh, &sh);
			printf("done\n");
			return 0;
		}
		for (step = nf / 5; step <= nf; step += nf / 5) {
			run_frames(step, core_c, &mh, &sh);
			printf("%5ld frames %s: machine %08lx screen %08lx\n", step,
				core_c ? "C  " : "asm", mh, sh);
			printf("   mem %08lx pc %04x sp %04x af %02x%02x bc %02x%02x de %02x%02x hl %02x%02x"
				" ix %04x iy %04x r %02x rad %02x iff %d\n   t %lu fr %lu hc %d rx %d ry %d row %d"
				" syl %d nmi %d vs %d hs %d hp %d ps %d\n",
				hash(mem, 65536), pc, sp, a, f, b, c, d, e, h, l, ix, iy, r, radjust, iff1,
				tstates, frames, hsync_counter, RasterX, RasterY, rowcounter, sync_len,
				NMI_generator, VSYNC_state, HSYNC_state, hsync_pending, psync);
		}
		dump_screen("Z80TEST.PBM");
		printf("done\n");
		return 0;
	}
	if (argc > 1)
		per = atoi(argv[1]);
	if (argc > 2)
		emulator.ramsize = atoi(argv[2]);
	initmem();
	m0 = malloc(65536);
	mc = malloc(65536);
	if (!m0 || !mc)
		return 1;
	printf("lockstep test, %d states per op, %dK RAM\n", per, emulator.ramsize);
	ops(per);
	printf("total: %ld bad\n", bad);
	printf("done\n");
	return bad != 0;
}
