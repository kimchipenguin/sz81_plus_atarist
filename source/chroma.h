/* chroma.h - the Chroma 80/81 colour picture of the core: a bitmap
 * (scrnbmp) and, for each of its bytes, a colour byte (scrnbmpc): set bits
 * are drawn in the colour of its low nibble, clear ones of its high one */
#ifndef CHROMA_H
#define CHROMA_H

/* The 16 colours, 0xRRGGBB */
extern const unsigned long chroma_rgb[16];

/* Counts into used[] the bytes of a row of n that show each colour, and
 * returns those colours as bits */
unsigned chroma_scan(const unsigned char *bmp, const unsigned char *col, int n,
	long used[16]);

/* The colour byte of a row of n bytes if they all have the same, else -1 */
int chroma_uniform(const unsigned char *col, int n);

/* The pixels of colour c in a row of n bytes, as a bitmap of n bytes.
 * On exit: returns FALSE (0) if there are none */
int chroma_mask(const unsigned char *bmp, const unsigned char *col, int n,
	int c, unsigned char *mask);

#endif
