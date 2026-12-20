/* testprog.c - a ZX81 program for the core tests (z80test.c, bench.c),
 * included by both.
 *
 * <file.p>: from frame 200 (the ROM is ready) the keys type LOAD "" NEWLINE (J,
 * shift+P twice, NEWLINE), load_file() reads the file into RAM as sz81
 * does, then from frame 300 RUN NEWLINE; 6 frames down, 6 up each key */
static const char *pfile;
static const char *dmode;
extern unsigned char keyports[9];

static void type_load(long fr)
{
	static const unsigned char keys[][3] = {	/* port, bits, shift */
		{ 6, 0x08, 0 }, { 5, 0x01, 1 }, { 5, 0x01, 1 }, { 6, 0x01, 0 },
		{ 2, 0x08, 0 }, { 6, 0x01, 0 }
	};
	long k;
	int i;

	for (i = 0; i < 9; i++)
		keyports[i] = 0xff;
	if (dmode && strstr(dmode, "key1") && fr >= 500 && fr < 512)
		keyports[3] &= ~0x01;		/* the 1 key */
	if (fr >= 300)
		fr -= 100 - 4 * 12;
	if (fr < 200 || (fr - 200) % 12 >= 6)
		return;
	k = (fr - 200) / 12;
	if (k >= 6)
		return;
	keyports[keys[k][0]] &= ~keys[k][1];
	if (keys[k][2])
		keyports[0] &= ~0x01;
}

/* <mode>: at frame 400 the display switches to
 * another source, with the same data for both cores:
 *   udg     QS UDG RAM (a pattern) on
 *   chr128  CHR$128 with I = 21h, tables in LowRAM at 2000h
 *   wrx     WRX with I = 40h (the display reads RAM from 4000h by R)
 *   chroma  Chroma 81, colours from C000h by character code
 *   chroma  with "attr" in the name: colours from the attribute file
 * the names combine: chroma-attr-wrx */
extern unsigned char *udg_mem(void);

static bool udg0, lowram0, chr1280, wrx0;
static int chroma0;

static void save_display(void)
{
	udg0 = UDGEnabled; lowram0 = LowRAM; chr1280 = chr128; wrx0 = useWRX;
	chroma0 = chromamode;
}

static void restore_display(void)
{
	UDGEnabled = udg0; LowRAM = lowram0; chr128 = chr1280; useWRX = wrx0;
	chromamode = chroma0;
}

static void switch_display(void)
{
	int n;

	if (strstr(dmode, "udg")) {
		for (n = 0; n < 1024; n++)
			udg_mem()[0x8400 + n] = (unsigned char)(n * 37 + (n >> 3));
		UDGEnabled = 1;
	}
	if (strstr(dmode, "chr128")) {
		for (n = 0; n < 1024; n++)
			mem[0x2000 + n] = (unsigned char)(n * 53 + 7);
		LowRAM = 1;
		chr128 = 1;
		i = 0x21;
	}
	if (strstr(dmode, "wrx")) {
		useWRX = 1;
		i = 0x40;
	}
	if (strstr(dmode, "chroma")) {
		for (n = 0; n < 1024; n++)
			mem[0xc000 + n] = (unsigned char)(n * 29 + 3);
		if (strstr(dmode, "out")) {	/* as a program does: OUT 7FEFh */
			emulator.ramsize = 56;
			out(0x7f, 0xef, strstr(dmode, "attr") ? 0x30 : 0x20);
		} else
			chromamode = strstr(dmode, "attr") ? 0x30 : 0x20;
	}
}

int load_file(int parameter, int method)
{
	FILE *fp;

	if (!pfile || (fp = fopen(pfile, "rb")) == NULL)
		return 1;
	fread(mem + 0x4009, 1, 16 * 1024 - 9, fp);
	fclose(fp);
	return 0;
}
