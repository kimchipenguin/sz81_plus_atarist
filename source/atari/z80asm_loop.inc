| z80asm_loop.inc - the hand-written part of z80asm.S (gen_z80asm.py puts
| it in front of the generated ops): entry points, the slow path that does
| what zx81_loop() in z80.c does around each op, and the calls into C.
|
| An op ends with d1 = its tstates and a1 += d1. Below a2 nothing but the
| op counters changes (no ULA event, no frame end, no interrupt, PC below
| 8000h), so the next op follows at once; else z_slow runs.
|
| tstates = z_tbase + a1, RasterX = z_rxbase + 2 * a1 while the core runs.

HLEN		= 207
HSYNC_START	= 16
TSMAX		= 65000
| from z80.c (keep in step): HSYNC_END, MAX_JMP, HSYNC_TOLERANCEMIN/MAX,
| HSYNC_MINLEN, HSYNC_MAXLEN, VSYNC_MINLEN
HSYNC_END	= 32
MAX_JMP		= 8
HTOLMIN		= 2*HLEN-30
HTOLMAX		= 2*HLEN+30
HSMIN		= 8
HSMAX		= 32
VSMIN		= 170

	.globl	_zx81_asm_loop
#ifdef Z80ASM_STEP
	.globl	_z80_asm_step
#endif

| ---------------------------------------------------------------- entries

| void zx81_asm_loop(void): runs until the UI asks for a reset or exit
_zx81_asm_loop:
	movem.l	%d2-%d7/%a2-%a6,-(%sp)
	bsr	z_setup
	bra	z_top

| unsigned long z80_asm_step(void): one op at PC (as z80_c_step() in
| z80.c), no ULA; returns its tstates. For the lockstep test only (built
| with -DZ80ASM_STEP, which costs the program a test in the slow path).
_z80_asm_step:
	movem.l	%d2-%d7/%a2-%a6,-(%sp)
	bsr	z_setup
	st	z_step
	moveq	#0,%d0
	move.w	%a0,%d0
	cmp.w	#0xc000,%d0
	bcs.s	1f
	and.w	#0x7fff,%d0
1:	moveq	#0,%d2
	move.b	(%a5,%d0.l),%d2
	add.w	#0x100,%d6
	addq.l	#1,%a0
	add.w	%d2,%d2
	move.w	(%a4,%d2.w),%d2
	jmp	(%a4,%d2.w)

z_step_exit:
	sf	z_step
	move.l	%d1,-(%sp)
	moveq	#0,%d1
	bsr	z_flush
	move.l	(%sp)+,%d0
	movem.l	(%sp)+,%d2-%d7/%a2-%a6
	rts

z_setup:
	clr.l	z_rtkey
	clr.l	z_rtkey+4
	clr.l	z_rtkey+8
	clr.l	z_rtkey+12
	clr.l	z_rtkey+16
	clr.l	z_rtkey+20
	clr.l	z_rtkey+24
	clr.l	z_rtkey+28
	move.l	_mem,%a5
	lea	z_tab,%a6
	lea	z_tab_main,%a4
	moveq	#0,%d1
	bra	z_reload

z_exit:
	moveq	#0,%d1
	bsr	z_flush
	movem.l	(%sp)+,%d2-%d7/%a2-%a6
	rts

| ---------------------------------------------------------------- slow path

z_slow:
#ifdef Z80ASM_STEP
	tst.b	z_step
	bne	z_step_exit
#endif
	move.l	%d1,_z_lastts
	| The ULA's sync state. The common cases in a few steps, the same as
	| zx81_sync() would do, then on to the next op knowing the next limit
	| (z_resume); the rest in z_sync_asm. Until a case commits, d1 = ts
	| and a1 = the counter after the op, as z_sync_c needs them.
	| a2 is free here: z_resume and z_fetch set it again.
	tst.w	_VSYNC_state+2
	bne	z_sl_vsync
	move.w	_hsync_pending+2,%d0
	subq.w	#1,%d0
	bgt	z_sl_pulse
	tst.w	_HSYNC_state+2
	bne	z_sync_c
	tst.w	_SYNC_signal+2
	beq	z_sync_c
	tst.w	_psync+2
	beq	z_sync_c
	tst.w	%d0
	bmi.s	1f
	| HSYNC pending: nothing before HSYNC_START
	cmpa.w	#HSYNC_START,%a1
	bge	z_hs_start
	moveq	#HSYNC_START,%d2
	bra	z_resume
1:	| no HSYNC pending: nothing before the end of the line
	cmpa.w	#HLEN,%a1
	bge.s	2f
	move.l	#HLEN,%d2
	bra	z_resume
2:	cmpa.w	#HLEN+HSYNC_START,%a1
	bge	z_sync_c
	| the line ends, the next HSYNC is pending
	suba.w	#HLEN,%a1
	add.l	#HLEN,z_tbase
	sub.l	#HLEN,z_tleft
	add.l	#2*HLEN,z_rxbase
	moveq	#1,%d0
	move.l	%d0,_hsync_pending
	moveq	#HSYNC_START,%d2
	bra	z_resume

| HSYNC starts in this op, with the NMI wait if the generator is on. The
| step that starts it ends at cs = c0 + 8 * ceil((16 - c0) / 8), at most
| a1 (c0 = a1 - d1); the rest of the op (and the wait) then runs as if it
| were an op from cs, through z_pulse_go.
z_hs_start:
	move.l	_RasterY,%d0
	cmp.l	_VSYNC_TOLERANCEMAX,%d0
	bge	z_sync_c
	move.l	%a1,%d2
	sub.l	%d1,%d2
	moveq	#HSYNC_START+MAX_JMP-1,%d0
	sub.l	%d2,%d0
	and.w	#-MAX_JMP,%d0
	add.l	%d0,%d2
	cmpa.l	%d2,%a1
	bge.s	1f
	move.l	%a1,%d2
1:	| d0 = the NMI wait: 14, or for a 4 tstate op
	| 14 + (3 - states_remaining - (cs - HSYNC_START)) = 33 - a1
	moveq	#0,%d0
	tst.w	_NMI_generator+2
	beq.s	2f
	moveq	#14,%d0
	cmp.w	#4,%d1
	bne.s	2f
	moveq	#14+3+HSYNC_START,%d0
	sub.l	%a1,%d0
2:	move.l	%d0,%a2
	add.l	%a1,%d0			| where the op now ends
	cmp.l	#HLEN,%d0
	bge	z_sync_c
	add.l	%d0,%d0
	add.l	z_rxbase,%d0
	cmp.l	#HTOLMAX,%d0
	bge	z_sync_c
	| no way back from here
	move.l	%a2,%d0
	beq.s	3f
	add.l	%d0,%d1
	move.l	%d1,_z_lastts
	adda.l	%d0,%a1
	moveq	#1,%d0
	move.l	%d0,_nmi_pending
3:	move.l	%d2,%d0
	sub.l	#HSYNC_START-1,%d0	| since_hstart
	move.l	%d0,_sync_len
	moveq	#1,%d0
	move.l	%d0,_HSYNC_state
	moveq	#2,%d0
	move.l	%d0,_hsync_pending
	clr.l	_SYNC_signal
	clr.l	_psync
	tst.b	_rowcounter_hold
	bne.s	4f
	move.l	_rowcounter,%d0
	addq.l	#1,%d0
	and.l	#7,%d0
	move.l	%d0,_rowcounter
	bra.s	z_pulse_go
4:	clr.l	_rowcounter
	clr.b	_rowcounter_hold
	bra.s	z_pulse_go

| an op in the HSYNC pulse (not in VSYNC)
z_sl_pulse:
	subq.w	#1,%d0
	bne	z_sync_c
	tst.w	_HSYNC_state+2
	beq	z_sync_c
	tst.w	_SYNC_signal+2
	bne	z_sync_c
	tst.w	_psync+2
	bne	z_sync_c
	move.l	_RasterY,%d0
	cmp.l	_VSYNC_TOLERANCEMAX,%d0
	bge	z_sync_c
	cmpa.w	#HLEN,%a1
	bge	z_sync_c
	move.l	%a1,%d0
	add.l	%d0,%d0
	add.l	z_rxbase,%d0
	cmp.l	#HTOLMAX,%d0
	bge	z_sync_c
	| sync_len grows by at most d1 + 7: stay below VSYNC_MINLEN
	moveq	#MAX_JMP-1,%d0
	add.l	%d1,%d0
	add.l	_sync_len,%d0
	cmp.l	#VSMIN,%d0
	bge	z_sync_c
	move.l	%a1,%d2
	sub.l	%d1,%d2
| The rest of an op in the pulse, from d2 (steps start there) to a1, all
| checks done: sync_len grows by MAX_JMP a step; at HSYNC_END the sync
| rises and the TV may start a new line.
z_pulse_go:
	cmpa.w	#HSYNC_END,%a1
	bge.s	z_pulse_end
	move.l	%a1,%d0
	sub.l	%d2,%d0
	addq.l	#MAX_JMP-1,%d0
	and.w	#-MAX_JMP,%d0
	add.l	%d0,_sync_len
	moveq	#-1,%d2
	bra	z_resume_n
z_pulse_end:
	| the step that ends it ends at ce = c0 + 8 * ceil((32 - c0) / 8), at
	| most a1; one MAX_JMP for each step before
	moveq	#HSYNC_END+MAX_JMP-1,%d0
	sub.l	%d2,%d0
	and.w	#-MAX_JMP,%d0
	add.l	%d0,%d2
	cmpa.l	%d2,%a1
	bge.s	1f
	move.l	%a1,%d2
1:	subq.l	#MAX_JMP,%d0
	add.l	_sync_len,%d0
	move.l	%d0,_sync_len
	clr.l	_HSYNC_state
	clr.l	_hsync_pending
	moveq	#1,%d1
	move.l	%d1,_SYNC_signal
	move.l	%d1,_psync
	| checkhsync(0)
	moveq	#HSMIN,%d1
	cmp.l	%d1,%d0
	blt.s	3f
	moveq	#HSMAX+MAX_JMP,%d1
	cmp.l	%d1,%d0
	bgt.s	3f
	move.l	%d2,%d0
	add.l	%d0,%d0
	add.l	z_rxbase,%d0
	cmp.l	#HTOLMIN,%d0
	blt.s	3f
	| a new line on the TV: RasterX from ce, RasterY++, dest += stride
	moveq	#0,%d0
	moveq	#-HSYNC_END,%d1
	add.l	%d2,%d1
	cmp.w	#MAX_JMP,%d1
	bge.s	2f
	move.l	%d1,%d0
	add.l	%d0,%d0
2:	sub.l	%d2,%d0
	sub.l	%d2,%d0
	move.l	%d0,z_rxbase
	addq.l	#1,_RasterY
	move.l	_asm_stride_bit,%a2
	moveq	#0,%d0
	move.w	(%a2),%d0
	add.l	%d0,_dest
3:	move.l	#HLEN,%d2
	bra	z_resume_n

| VSYNC: the sync stays low. An op that meets no line event only adds
| MAX_JMP a step to sync_len.
z_sl_vsync:
	tst.w	_psync+2
	bne	z_sync_c
	tst.w	_SYNC_signal+2
	bne	z_sync_c
	move.w	_hsync_pending+2,%d0
	beq.s	1f
	subq.w	#1,%d0
	beq.s	2f
	subq.w	#1,%d0
	bne	z_sync_c
	cmpa.w	#HSYNC_END,%a1
	bra.s	3f
2:	cmpa.w	#HSYNC_START,%a1
	bra.s	3f
1:	cmpa.w	#HLEN,%a1
3:	bge	z_sync_c
	move.l	_RasterY,%d0
	cmp.l	_VSYNC_TOLERANCEMAX,%d0
	bge	z_sync_c
	move.l	%a1,%d0
	add.l	%d0,%d0
	add.l	z_rxbase,%d0
	cmp.l	#HTOLMAX,%d0
	bge	z_sync_c
	moveq	#MAX_JMP-1,%d0
	add.l	%d1,%d0
	and.w	#-MAX_JMP,%d0
	add.l	%d0,_sync_len
	moveq	#-1,%d2

| After the sync: on to the next op. d2 = the limit the ULA allows
| (-1: every op slow); the same checks as z_synced, z_top and z_fetch.
| nmi_pending can only have been set by z_hs_start: the pulse paths come
| in at z_resume_n.
z_resume:
	cmpa.l	z_tleft,%a1
	bge	z_frame
	tst.w	_interrupted+2
	bne	z_frame
z_resume_2:
	tst.b	_iff1
	bne	z_top
	move.b	#1,_intsample
	move.w	%a0,%d0
	bmi	z_highpc
	tst.l	%d2
	bmi.s	2f
	move.l	z_tleft,%d0
	cmp.l	%d2,%d0
	bge.s	1f
	move.l	%d0,%d2
1:	move.w	%d2,%a2
	bra	z_go
2:	move.w	#0x8000,%a2
	bra	z_go
z_resume_n:
	cmpa.l	z_tleft,%a1
	bge	z_frame
	tst.w	_interrupted+2
	bne	z_frame
	tst.w	_nmi_pending+2
	bne	z_nmi
	bra.s	z_resume_2

z_sync_c:
	suba.w	%d1,%a1
	bsr	z_sync_asm
z_synced:
	| end of frame, UI requests
	cmpa.l	z_tleft,%a1
	bge	z_frame
	tst.w	_interrupted+2
	bne	z_frame

| top of zx81_loop()
z_top:
	tst.w	_nmi_pending+2
	bne	z_nmi
	tst.b	_iff1
	beq.s	z_fetch
	tst.b	_intsample
	beq.s	z_fetch
	move.w	%d6,%d0
	sub.w	#0x100,%d0
	btst	#14,%d0
	beq	z_int
z_fetch:
	move.b	#1,_intsample
	move.w	%a0,%d0
	bmi	z_highpc
	| may the next ops run without the slow path? a2 = how far
	move.w	#0x8000,%a2
	tst.b	_iff1
	bne.s	z_go
	tst.l	_interrupted
	bne.s	z_go
	move.l	_hsync_pending,%d0
	beq.s	1f
	subq.l	#1,%d0
	bne.s	z_go
	moveq	#HSYNC_START,%d0
	bra.s	2f
1:	move.l	#HLEN,%d0
2:	tst.w	_VSYNC_state+2
	bne.s	z_go
	tst.w	_HSYNC_state+2
	bne.s	z_go
	tst.w	_SYNC_signal+2
	beq.s	z_go
	tst.w	_psync+2
	beq.s	z_go
	move.l	z_tleft,%d2
	cmp.l	%d0,%d2
	bge.s	3f
	move.l	%d2,%d0
3:	move.w	%d0,%a2
z_go:
#ifdef Z80ASM_NOFAST
	move.w	#0x8000,%a2
#endif
	move.l	_z_lastts,%d1
	add.w	#0x100,%d6
	moveq	#0,%d0
	move.b	(%a0)+,%d0
	add.w	%d0,%d0
	move.w	(%a4,%d0.w),%d0
	jmp	(%a4,%d0.w)

| PC at 8000h or above: d0.w = pc
z_highpc:
	and.l	#0xffff,%d0
	lea	(%a5,%d0.l),%a0
	moveq	#0,%d2
	move.w	%d0,%d2
	cmp.w	#0xc000,%d2
	bcs.s	1f
	and.w	#0x7fff,%d2
1:	move.b	(%a5,%d2.l),%d2		| op (fetchm)
	cmp.b	#0x76,%d2
	beq	z_halt
	btst	#6,%d2
	bne	z_hexec
	tst.b	_m1not
	beq.s	z_dispnop
	btst	#14,%d0
	beq	z_hexec

| The CPU sees NOPs and the ULA shows bytes. If nothing else can happen
| for a while, run a burst of them (as many C loop rounds that change only
| counters and the picture); else one at a time. d2 = op, d0 = pc.
z_dispnop:
	cmp.w	#0xc000,%d0
	bcs	z_disp1
	bsr	z_burst_n
	tst.w	%d0
	beq	z_disp1
	move.w	%d0,%d1			| steps
	| Where the bytes come from (as zx81_display()): z_bbase = the table,
	| z_binv = what inverse characters add to the index; -1: WRX
	moveq	#0,%d0
	move.b	_i,%d0
	clr.w	z_binv
	clr.b	z_tabok
	cmp.b	#0x20,%d0
	bcs.s	5f
	cmp.b	#0x40,%d0
	bcc.s	6f
	tst.b	_LowRAM
	beq.s	6f
	tst.b	_useWRX
	bne.s	6f
	| characters from 2000h-3FFFh; CHR$128: odd I above 20h, inverse
	| characters have their own 64
	tst.b	_chr128
	beq.s	7f
	cmp.b	#0x20,%d0
	bls.s	7f
	btst	#0,%d0
	beq.s	7f
	move.w	#0x200,z_binv
	bra.s	7f
5:	| QS UDG: I = 1Eh or 1Fh reads 1E00h-1FFFh, which the UDG RAM
	| replaces (8400h-85FFh, inverse 8600h-87FFh)
	tst.b	_UDGEnabled
	beq.s	z_dt7
	cmp.b	#0x1e,%d0
	bcs.s	z_dt7
	movem.l	%d1/%a0-%a1,-(%sp)
	jsr	_udg_mem
	movem.l	(%sp)+,%d1/%a0-%a1
	add.l	#0x8400,%d0
	move.l	%d0,z_bbase
	move.w	#0x200,z_binv
	bra.s	8f
6:	| no characters: WRX reads (I << 8) | (R & 80h) | (R + step) & 7Fh;
	| without WRX the byte is FFh (one at a time)
	tst.b	_useWRX
	beq	z_disp1
	lsl.w	#8,%d0
	tst.b	_r
	bpl.s	1f
	or.w	#0x80,%d0
1:	add.l	%a5,%d0
	move.l	%d0,z_bbase
	move.w	#-1,z_binv
	bra.s	8f
z_dt7:	| ROM characters (I below 20h): the burst may use a table by op
	st	z_tabok
7:	and.b	#0xfe,%d0
	lsl.w	#8,%d0
	add.l	%a5,%d0
	move.l	%d0,z_bbase
8:	movem.l	%d3-%d5/%d7/%a3-%a4/%a6,-(%sp)
	| characters: a6 = the table + rowcounter, d7 = z_binv; WRX: a6 = the
	| table, d7 = R (for the low 7 bits)
	move.l	z_bbase,%a6
	move.w	z_binv,%d7
	bpl.s	1f
	move.w	%d6,%d7
	lsr.w	#8,%d7
	bra.s	2f
1:	move.l	_rowcounter,%d0
	adda.l	%d0,%a6
2:
	| steps before the window (d4), in it (d5)
	moveq	#0,%d4
	moveq	#0,%d5
	move.l	_RasterY,%d0
	cmp.l	_startY,%d0
	blt.s	3f
	cmp.l	_endY,%d0
	bge.s	3f
	move.l	%a1,%d0
	add.l	%d0,%d0
	add.l	z_rxbase,%d0		| RasterX
	move.l	_startX,%d2
	sub.l	%d0,%d2
	ble.s	2f
	addq.l	#7,%d2
	lsr.l	#3,%d2
	move.w	%d2,%d4			| skip
	lsl.l	#3,%d2
	add.l	%d2,%d0			| RasterX of the first drawn byte
2:	move.l	_endX,%d5
	sub.l	%d0,%d5
	bgt.s	4f
	moveq	#0,%d5
	bra.s	3f
4:	addq.l	#7,%d5
	lsr.l	#3,%d5			| drawn
	add.l	_dest,%d0		| k
	moveq	#7,%d3
	and.w	%d0,%d3			| kl
	asr.l	#3,%d0
	move.l	_scrnbmp_new,%a4
	adda.l	%d0,%a4
3:	lea	-0x8000(%a0),%a3	| op at mem + (pc & 7FFFh)
	tst.l	_chromamode
	bne	z_chroma
	tst.w	z_binv
	bmi	z_wburst
	tst.b	z_tabok
	beq.s	z_burst
	bsr	z_rowtab
	bra	z_tburst
z_burst:
	move.b	(%a3),%d2
	btst	#6,%d2
	bne	z_burst_end
	addq.l	#1,%a3
	tst.w	%d4
	beq.s	1f
	subq.w	#1,%d4
	bra.s	3f
1:	tst.w	%d5
	beq.s	3f
	subq.w	#1,%d5
	moveq	#0x3f,%d0
	and.b	%d2,%d0
	lsl.w	#3,%d0
	tst.b	%d2
	bpl.s	5f
	add.w	%d7,%d0
	move.b	(%a6,%d0.w),%d0
	not.b	%d0
	bra.s	2f
5:	move.b	(%a6,%d0.w),%d0
2:	tst.w	%d3
	bne.s	4f
	move.b	%d0,(%a4)+
	bra.s	3f
4:	and.w	#0xff,%d0
	ror.w	%d3,%d0
	or.b	%d0,(%a4)+
	move.w	%d0,-(%sp)
	move.b	(%sp)+,(%a4)
3:	subq.w	#1,%d1
	bne.s	z_burst
	bra.s	z_burst_end

| the same for WRX: the byte at a6 + (R & 7Fh), R one up a step
z_wburst:
	move.b	(%a3),%d2
	btst	#6,%d2
	bne.s	z_burst_end
	addq.l	#1,%a3
	tst.w	%d4
	beq.s	1f
	subq.w	#1,%d4
	bra.s	3f
1:	tst.w	%d5
	beq.s	3f
	subq.w	#1,%d5
	moveq	#0x7f,%d0
	and.w	%d7,%d0
	move.b	(%a6,%d0.w),%d0
	tst.b	%d2
	bpl.s	2f
	not.b	%d0
2:	tst.w	%d3
	bne.s	4f
	move.b	%d0,(%a4)+
	bra.s	3f
4:	and.w	#0xff,%d0
	ror.w	%d3,%d0
	or.b	%d0,(%a4)+
	move.w	%d0,-(%sp)
	move.b	(%sp)+,(%a4)
3:	addq.w	#1,%d7
	subq.w	#1,%d1
	bne.s	z_wburst
z_burst_end:
	move.l	%a3,%d0
	sub.l	%a0,%d0
	add.l	#0x8000,%d0		| steps done
	movem.l	(%sp)+,%d3-%d5/%d7/%a3-%a4/%a6
	adda.l	%d0,%a0

| d0 = steps of 4 tstates done (NOPs or HALTs): PC, R and the counter
z_burst_done:
	move.w	%d0,%d1
	lsl.w	#8,%d1
	add.w	%d1,%d6
	add.w	%d0,%d0
	add.w	%d0,%d0
	adda.w	%d0,%a1
	moveq	#4,%d1
	cmpa.w	%a2,%a1
	bge	z_slow
	move.l	%d1,_z_lastts
	bra	z_top

| ROM characters, one table of 256 bytes by op for each row of the
| character: the byte to show, inverse already applied (ops with bit 6
| clear). a6 = the characters at the row; returns a6 = the table. The
| tables are kept while the ROM stays (z_setup forgets them), keyed by the
| address of the row. Uses d0, d2, d7.
z_rowtab:
	move.l	%a3,-(%sp)
	move.l	_rowcounter,%d0
	lea	z_rtkey,%a3
	move.w	%d0,%d7
	lsl.w	#2,%d7
	lsl.w	#8,%d0
	cmpa.l	(%a3,%d7.w),%a6
	bne.s	2f
	lea	z_rtab,%a6
	adda.w	%d0,%a6
	move.l	(%sp)+,%a3
	rts
2:	move.l	%a6,(%a3,%d7.w)
	lea	z_rtab,%a3
	adda.w	%d0,%a3
	moveq	#0,%d0
3:	move.b	(%a6),%d2
	addq.l	#8,%a6
	move.b	%d2,(%a3,%d0.w)
	not.b	%d2
	move.w	%d0,%d7
	add.w	#128,%d7
	move.b	%d2,(%a3,%d7.w)
	addq.w	#1,%d0
	cmp.w	#64,%d0
	bne.s	3b
	move.l	%a3,%a6
	move.l	(%sp)+,%a3
	rts

| The burst with that table, in three runs: the steps before the window
| (d4), in it (d5) and after it (d1). Each stops before an op with bit 6.
z_tburst:
	moveq	#0,%d2
	cmp.w	%d1,%d4
	bls.s	1f
	move.w	%d1,%d4
1:	sub.w	%d4,%d1
	cmp.w	%d1,%d5
	bls.s	2f
	move.w	%d1,%d5
2:	sub.w	%d5,%d1
	subq.w	#1,%d4
	bmi.s	4f
3:	move.b	(%a3)+,%d2
	btst	#6,%d2
	dbne	%d4,3b
	bne.s	z_tb_stop
4:	subq.w	#1,%d5
	bmi.s	7f
	tst.w	%d3
	bne.s	6f
5:	move.b	(%a3)+,%d2
	btst	#6,%d2
	bne.s	z_tb_stop
	move.b	(%a6,%d2.w),(%a4)+
	dbra	%d5,5b
	bra.s	7f
6:	move.b	(%a3)+,%d2
	btst	#6,%d2
	bne.s	z_tb_stop
	moveq	#0,%d0
	move.b	(%a6,%d2.w),%d0
	ror.w	%d3,%d0
	move.w	%d0,%d7
	or.b	%d0,(%a4)+
	lsr.w	#8,%d7
	move.b	%d7,(%a4)
	dbra	%d5,6b
7:	subq.w	#1,%d1
	bmi.s	9f
8:	move.b	(%a3)+,%d2
	btst	#6,%d2
	dbne	%d1,8b
	bne.s	z_tb_stop
9:	bra	z_burst_end
z_tb_stop:
	subq.l	#1,%a3
	bra	z_burst_end

| Chroma: the pictures are byte aligned (a4 pixels, a2 colours, no
| shifting), and each byte's colour comes from mem[pc] (attribute file,
| mode bit 4; d3 != 0) or from the table at C000h, by character code
| (a1 = the table + rowcounter)
z_chroma:
	movem.l	%a1-%a2,-(%sp)
	move.l	_asm_chroma_new,%a2
	suba.l	_scrnbmp_new,%a2
	adda.l	%a4,%a2
	move.w	_chromamode+2,%d3
	and.w	#0x10,%d3
	move.l	%a5,%a1
	adda.l	_rowcounter,%a1
	adda.l	#0xc000,%a1
	tst.w	z_binv
	bmi	z_cwburst

	| d2 = op, a3 just past it; leaves d0 = (op & 3Fh) * 8
	.macro	z_colour
	moveq	#0x3f,%d0
	and.b	%d2,%d0
	lsl.w	#3,%d0
	tst.w	%d3
	bne.s	.Lattr\@
	tst.b	%d2
	bmi.s	.Linv\@
	move.b	(%a1,%d0.w),(%a2)+
	bra.s	.Lcol\@
.Linv\@:
	add.w	#0x200,%d0
	move.b	(%a1,%d0.w),(%a2)+
	sub.w	#0x200,%d0
	bra.s	.Lcol\@
.Lattr\@:
	move.b	0x7fff(%a3),(%a2)+	| mem[pc]
.Lcol\@:
	.endm

z_cburst:
	move.b	(%a3),%d2
	btst	#6,%d2
	bne	z_cburst_end
	addq.l	#1,%a3
	tst.w	%d4
	beq.s	1f
	subq.w	#1,%d4
	bra.s	3f
1:	tst.w	%d5
	beq.s	3f
	subq.w	#1,%d5
	z_colour
	tst.b	%d2
	bpl.s	5f
	add.w	%d7,%d0
	move.b	(%a6,%d0.w),%d0
	not.b	%d0
	move.b	%d0,(%a4)+
	bra.s	3f
5:	move.b	(%a6,%d0.w),(%a4)+
3:	subq.w	#1,%d1
	bne.s	z_cburst
	bra.s	z_cburst_end

z_cwburst:
	move.b	(%a3),%d2
	btst	#6,%d2
	bne.s	z_cburst_end
	addq.l	#1,%a3
	tst.w	%d4
	beq.s	1f
	subq.w	#1,%d4
	bra.s	3f
1:	tst.w	%d5
	beq.s	3f
	subq.w	#1,%d5
	z_colour
	moveq	#0x7f,%d0
	and.w	%d7,%d0
	move.b	(%a6,%d0.w),%d0
	tst.b	%d2
	bpl.s	2f
	not.b	%d0
2:	move.b	%d0,(%a4)+
3:	addq.w	#1,%d7
	subq.w	#1,%d1
	bne.s	z_cwburst
z_cburst_end:
	movem.l	(%sp)+,%a1-%a2
	bra	z_burst_end

| HALT above 7FFFh (end of a display line): repeats until the interrupt
| or the next ULA event, in one step
z_halt:
	bsr	z_burst_n
	tst.w	%d0
	beq	z_hexec
	bra	z_burst_done		| PC stays on the HALT

| How many 4 tstate steps may follow from here with nothing but counters
| changing (and the first may be taken at once)? d0.w = that many (0: none
| or unsure), a2 = the counter limit. Keeps d2.
z_burst_n:
	moveq	#0,%d0
#ifdef Z80ASM_NOBURST
	rts
#endif
#ifdef Z80ASM_STEP
	tst.b	z_step
	bne	9f
#endif
	tst.w	_interrupted+2
	bne	9f
	move.l	_hsync_pending,%d1
	beq.s	1f
	subq.l	#1,%d1
	bne	9f
	moveq	#HSYNC_START,%d1
	bra.s	2f
1:	move.l	#HLEN,%d1
2:	tst.w	_VSYNC_state+2
	bne	9f
	tst.w	_HSYNC_state+2
	bne	9f
	tst.w	_SYNC_signal+2
	beq	9f
	tst.w	_psync+2
	beq	9f
	move.l	z_tleft,%d0
	cmp.l	%d1,%d0
	bge.s	3f
	move.l	%d0,%d1
3:	move.w	%d1,%a2
	move.l	%d1,%d0
	sub.l	%a1,%d0
	addq.l	#3,%d0
	asr.l	#2,%d0			| steps up to the limit
	ble	8f
	tst.b	_iff1
	beq	9f
	| interrupt when (radjust - 1) & 40h is clear, checked before each step
	move.w	%d6,%d1
	lsr.w	#8,%d1
	and.w	#0x7f,%d1
	btst	#6,%d1
	bne.s	4f
	moveq	#1,%d1
	bra.s	5f
4:	neg.w	%d1
	add.w	#0x81,%d1
5:	cmp.w	%d1,%d0
	ble	9f
	move.w	%d1,%d0
9:	rts
8:	moveq	#0,%d0
	rts

| one display byte at a time: d2 = op
z_disp1:
	move.l	%a1,%d1
	add.l	%d1,%d1
	add.l	z_rxbase,%d1		| RasterX
	cmp.l	_startX,%d1
	blt	z_dispdone
	cmp.l	_endX,%d1
	bge	z_dispdone
	move.l	_RasterY,%d0
	cmp.l	_startY,%d0
	blt	z_dispdone
	cmp.l	_endY,%d0
	bge	z_dispdone
	tst.l	_chromamode
	bne	z_disp_c
	move.b	_i,%d0
	cmp.b	#0x20,%d0
	bcs.s	z_dchar
	cmp.b	#0x40,%d0
	bcc.s	z_dnochar
	tst.b	_LowRAM
	beq.s	z_dnochar
	tst.b	_useWRX
	bne.s	z_dnochar
	tst.b	_chr128
	beq.s	z_dchar
	cmp.b	#0x20,%d0
	bls.s	z_dchar
	btst	#0,%d0
	bne	z_disp_c
z_dchar:
	tst.b	_UDGEnabled
	bne	z_disp_c
	| addr = ((i & 0xfe) << 8) | ((op & 0x3f) << 3) | rowcounter
	move.b	%d0,-(%sp)
	move.w	(%sp)+,%d0
	and.w	#0xfe00,%d0
	move.w	%d2,-(%sp)
	and.w	#0x3f,%d2
	lsl.w	#3,%d2
	or.w	%d2,%d0
	or.w	_rowcounter+2,%d0
	move.w	(%sp)+,%d2
	and.l	#0xffff,%d0
	move.b	(%a5,%d0.l),%d0
	bra.s	z_dbyte
z_dnochar:
	tst.b	_useWRX
	beq.s	z_dff
	| WRX: v = mem[(i << 8) | (r & 0x80) | (radjust & 0x7f)]
	move.b	_i,-(%sp)
	move.w	(%sp)+,%d0
	move.w	%d6,-(%sp)
	move.b	(%sp)+,%d0
	and.b	#0x7f,%d0
	tst.b	_r
	bpl.s	1f
	bset	#7,%d0
1:	and.l	#0xffff,%d0
	move.b	(%a5,%d0.l),%d0
	bra.s	z_dbyte
z_dff:
	moveq	#-1,%d0
z_dbyte:
	tst.b	%d2
	bpl.s	1f
	not.b	%d0
1:	| k = dest + RasterX; write v at bit k of scrnbmp_new
	add.l	_dest,%d1
	move.l	%a3,-(%sp)
	move.l	_scrnbmp_new,%a3
	moveq	#7,%d2
	and.w	%d1,%d2			| kl
	asr.l	#3,%d1			| kh
	adda.l	%d1,%a3
	tst.w	%d2
	bne.s	2f
	move.b	%d0,(%a3)
	bra.s	3f
2:	and.w	#0xff,%d0
	ror.w	%d2,%d0			| v >> kl in the low byte, the rest on top
	or.b	%d0,(%a3)+
	lsr.w	#8,%d0
	move.b	%d0,(%a3)
3:	move.l	(%sp)+,%a3
z_dispdone:
	addq.l	#1,%a0
	add.w	#0x100,%d6
	moveq	#4,%d1
	adda.w	%d1,%a1
	bra	z_slow

| the display byte in C (Chroma, UDG, CHR$128)
z_disp_c:
	move.b	%d2,_op
	moveq	#0,%d1
	bsr	z_flush
	movem.l	%a0-%a1,-(%sp)
	jsr	_asm_display
	movem.l	(%sp)+,%a0-%a1
	bra.s	z_dispdone

| a real op above 7FFFh (bit 6 set, or M1NOT): d2 = op
z_hexec:
	move.l	_z_lastts,%d1
	move.w	#0x8000,%a2
	add.w	#0x100,%d6
	addq.l	#1,%a0
	and.w	#0xff,%d2
	add.w	%d2,%d2
	move.w	(%a4,%d2.w),%d2
	jmp	(%a4,%d2.w)

| d0 = the byte at PC as fetchm() reads it
z_fetchm:
	moveq	#0,%d0
	move.w	%a0,%d0
	cmp.w	#0xc000,%d0
	bcs.s	1f
	and.w	#0x7fff,%d0
1:	move.b	(%a5,%d0.l),%d0
	rts

| NMI (nmi_interrupt)
z_nmi:
	clr.l	_nmi_pending
	clr.b	_iff1
	bsr	z_fetchm
	cmp.b	#0x76,%d0
	bne.s	1f
	addq.l	#1,%a0
1:	move.w	%a0,%d1
	subq.w	#2,%a3
	moveq	#0,%d0
	move.w	%a3,%d0
	bsr	z_push_d1
	add.w	#0x100,%d6
	lea	0x66(%a5),%a0
	moveq	#11,%d1
	adda.w	%d1,%a1
	bra	z_slow

| maskable interrupt (z80_interrupt); the INT ACK starts a new line
z_int:
	bsr	z_fetchm
	cmp.b	#0x76,%d0
	bne.s	1f
	addq.l	#1,%a0
1:	clr.b	_iff1
	clr.b	_iff2
	move.w	%a0,%d1
	subq.w	#2,%a3
	moveq	#0,%d0
	move.w	%a3,%d0
	bsr	z_push_d1
	add.w	#0x100,%d6
	move.b	_im,%d0
	cmp.b	#3,%d0
	beq.s	2f
	cmp.b	#1,%d0
	beq.s	3f
	lea	0x38(%a5),%a0
	moveq	#13,%d1
	bra.s	4f
2:	moveq	#0,%d0			| IM 2
	move.b	_i,-(%sp)
	move.w	(%sp)+,%d0
	move.b	#0xff,%d0
	moveq	#0,%d1
	move.b	1(%a5,%d0.l),-(%sp)
	move.w	(%sp)+,%d1
	move.b	(%a5,%d0.l),%d1
	lea	(%a5,%d1.l),%a0
	moveq	#19,%d1
	bra.s	4f
3:	moveq	#12,%d1
4:	| hsync_counter = -2, hsync_pending = 1; tstates and RasterX go on
	move.l	%a1,%d0
	add.l	%d0,z_tbase
	addq.l	#2,z_tbase
	sub.l	%d0,z_tleft
	subq.l	#2,z_tleft
	add.l	%d0,%d0
	add.l	%d0,z_rxbase
	addq.l	#4,z_rxbase
	move.w	#-2,%a1
	move.l	#1,_hsync_pending
	adda.w	%d1,%a1
	bra	z_slow

| push d1.w at Z80 address d0 (as push2(): store2 rules)
z_push_d1:
	moveq	#-1,%d2
	move.w	%d0,%d2
	move.b	(%a5,%d2.l),-(%sp)
	addq.w	#1,%d2
	move.b	(%a5,%d2.l),%d2
	cmp.b	(%sp)+,%d2
	bne.s	3f
	tst.b	%d2
	bmi.s	2f
	bne.s	3f
	move.b	%d1,(%a5,%d0.l)
	move.w	%d1,-(%sp)
	move.b	(%sp)+,1(%a5,%d0.l)
	rts
2:	move.l	%d0,%d2
	move.b	%d1,(%a5,%d2.l)
	move.w	%d1,-(%sp)
	move.b	(%sp),1(%a5,%d2.l)
	bchg	#15,%d2
	move.b	%d1,(%a5,%d2.l)
	move.b	(%sp)+,1(%a5,%d2.l)
	rts
3:	moveq	#0,%d2
	move.w	%d1,%d2
	move.l	%d2,-(%sp)
	moveq	#0,%d2
	move.w	%d0,%d2
	move.l	%d2,-(%sp)
	bsr	z_store2_slow
	addq.l	#8,%sp
	rts

| end of frame and the UI (zx81_frame)
z_frame:
	moveq	#0,%d1
	bsr	z_flush
	jsr	_asm_frame
	move.l	%d0,-(%sp)
	moveq	#0,%d1
	bsr	z_reload
	move.l	(%sp)+,%d0
	bne	z_exit
	bra	z_top

| ---------------------------------------------------------------- C glue

| zx81_sync() in asm, the same steps: a1 = the hsync counter before the
| op, d1 = its tstates. Out: a1 = the counter after, d1 = tstates with any
| NMI wait (also in z_lastts); z_tbase and z_rxbase follow. C only for
| the TV's sync checks when they fire.
z_sync_asm:
#ifdef Z80ASM_STATS
	move.l	_VSYNC_state,%d0
	lsl.l	#1,%d0
	or.l	_HSYNC_state,%d0
	lsl.l	#2,%d0
	or.l	_hsync_pending,%d0
	lsl.l	#1,%d0
	or.l	_NMI_generator,%d0
	lsl.l	#2,%d0
	lea	_z_stats,%a2
	addq.l	#1,(%a2,%d0.l)
	move.w	#0x8000,%a2
#endif
	movem.l	%d3-%d5,-(%sp)
	move.l	%d1,%d3			| states_remaining
	move.l	%d1,%d5			| ts at the start
	moveq	#0,%d4			| since_hstart
z_sy_loop:
#ifdef Z80ASM_STATS
	addq.l	#1,_z_stats+128
#endif
	moveq	#MAX_JMP,%d0
	cmp.l	%d0,%d3
	bge.s	1f
	move.l	%d3,%d0
1:	sub.l	%d0,%d3
	adda.w	%d0,%a1
	cmpa.w	#HLEN,%a1
	blt.s	2f
	suba.w	#HLEN,%a1
	add.l	#HLEN,z_tbase
	sub.l	#HLEN,z_tleft
	add.l	#2*HLEN,z_rxbase
	moveq	#1,%d0
	move.l	%d0,_hsync_pending
2:	| start of HSYNC, and NMI if enabled
	moveq	#1,%d0
	cmp.l	_hsync_pending,%d0
	bne.s	5f
	cmpa.w	#HSYNC_START,%a1
	blt.s	5f
	tst.l	_NMI_generator
	beq.s	4f
	move.l	%d0,_nmi_pending
	moveq	#14,%d0
	cmp.w	#4,%d5
	bne.s	3f
	| 14 + (3 - states_remaining - (hsync_counter - HSYNC_START))
	moveq	#14+3+HSYNC_START,%d0
	sub.l	%d3,%d0
	move.l	%a1,%d2
	sub.l	%d2,%d0
3:	add.l	%d0,%d3
	add.l	%d0,%d1
4:	moveq	#1,%d0
	move.l	%d0,_HSYNC_state
	move.l	%a1,%d4
	sub.l	#HSYNC_START-1,%d4	| since_hstart
	tst.l	_VSYNC_state
	bne.s	6f
	tst.b	_rowcounter_hold
	bne.s	6f
	move.l	_rowcounter,%d0
	addq.l	#1,%d0
	and.l	#7,%d0
	move.l	%d0,_rowcounter
	bra.s	7f
6:	clr.l	_rowcounter
	clr.b	_rowcounter_hold
7:	moveq	#2,%d0
	move.l	%d0,_hsync_pending
5:	| end of HSYNC
	moveq	#2,%d0
	cmp.l	_hsync_pending,%d0
	bne.s	8f
	cmpa.w	#HSYNC_END,%a1
	blt.s	8f
	clr.l	_HSYNC_state
	clr.l	_hsync_pending
8:	| SYNC = NOR of VSYNC and HSYNC; checksync()
	tst.l	%d4
	bne.s	1f
	moveq	#MAX_JMP,%d4
1:	tst.l	_VSYNC_state
	bne	z_sy_low
	tst.l	_HSYNC_state
	bne	z_sy_low
	moveq	#1,%d0
	move.l	%d0,_SYNC_signal
	tst.l	_psync
	bne	z_sy_next
	| rising edge: checkhsync(0), checkvsync(0)
	move.l	_sync_len,%d0
	moveq	#HSMIN,%d2
	cmp.l	%d2,%d0
	blt.s	2f
	moveq	#HSMAX+MAX_JMP,%d2
	cmp.l	%d2,%d0
	bgt.s	2f
	move.l	%a1,%d0
	add.l	%d0,%d0
	add.l	z_rxbase,%d0
	cmp.l	#HTOLMIN,%d0
	blt.s	2f
	moveq	#0,%d0
	bsr	z_c_hsync
2:	cmp.l	#VSMIN,_sync_len
	blt	z_sy_next
	move.l	_RasterY,%d0
	cmp.l	_VSYNC_TOLERANCEMIN,%d0
	blt	z_sy_next
	moveq	#0,%d0
	bsr	z_c_vsync
	bra	z_sy_next
z_sy_low:
	clr.l	_SYNC_signal
	tst.l	_psync
	beq.s	1f
	clr.l	_sync_len
1:	add.l	%d4,_sync_len
	| checkhsync(1), checkvsync(1)
	move.l	%a1,%d0
	add.l	%d0,%d0
	add.l	z_rxbase,%d0
	cmp.l	#HTOLMAX,%d0
	blt.s	2f
	moveq	#1,%d0
	bsr	z_c_hsync
2:	move.l	_RasterY,%d0
	cmp.l	_VSYNC_TOLERANCEMAX,%d0
	blt	z_sy_next
	moveq	#1,%d0
	bsr	z_c_vsync
z_sy_next:
	move.l	_SYNC_signal,_psync
	moveq	#0,%d4
	tst.l	%d3
	bne	z_sy_loop
	move.l	%d1,_z_lastts
	movem.l	(%sp)+,%d3-%d5
	rts

| checkhsync(d0) / checkvsync(d0) in C, with the time up to date
z_c_hsync:
	movem.l	%d1/%a0-%a1,-(%sp)
	lea	_asm_checkhsync,%a0
	bra.s	1f
z_c_vsync:
	movem.l	%d1/%a0-%a1,-(%sp)
	lea	_asm_checkvsync,%a0
1:	move.l	%a1,_hsync_counter
	move.l	%a1,%d2
	add.l	%d2,%d2
	add.l	z_rxbase,%d2
	move.l	%d2,_RasterX
	move.l	%a1,%d2
	add.l	z_tbase,%d2
	add.l	%d3,%d2
	move.l	%d2,_tstates
	move.l	%d1,-(%sp)
	move.l	%d0,-(%sp)
	jsr	(%a0)
	addq.l	#8,%sp
	movem.l	(%sp)+,%d1/%a0-%a1
	move.l	_RasterX,%d0
	sub.l	%a1,%d0
	sub.l	%a1,%d0
	move.l	%d0,z_rxbase
	rts

z_call_sync:
	move.l	%a1,_hsync_counter
	move.l	%a1,%d0
	add.l	%d0,%d0
	add.l	z_rxbase,%d0
	move.l	%d0,_RasterX
	move.l	%a1,%d0
	add.l	z_tbase,%d0
	add.l	%d1,%d0
	move.l	%d0,_tstates
	move.l	%a0,-(%sp)
	move.l	%d1,-(%sp)
	jsr	_asm_sync
	addq.l	#4,%sp
	move.l	(%sp)+,%a0
z_reload_time:
	move.l	_hsync_counter,%a1
	move.l	_tstates,%d0
	sub.l	%a1,%d0
	move.l	%d0,z_tbase
	neg.l	%d0
	add.l	#TSMAX,%d0
	move.l	%d0,z_tleft
	move.l	_RasterX,%d0
	sub.l	%a1,%d0
	sub.l	%a1,%d0
	move.l	%d0,z_rxbase
	rts

| tstates (with d1 tstates of the current op), hsync_counter, RasterX
| to the C variables; keeps all registers
z_flushtime:
	move.l	%d0,-(%sp)
	move.l	%a1,_hsync_counter
	move.l	%a1,%d0
	add.l	%d0,%d0
	add.l	z_rxbase,%d0
	move.l	%d0,_RasterX
	move.l	%a1,%d0
	add.l	z_tbase,%d0
	add.l	%d1,%d0
	move.l	%d0,_tstates
	move.l	(%sp)+,%d0
	rts

| IN: d0 = port (word), d1 = tstates of the op so far; d0 = in()
z_in:
	movem.l	%d1/%a0-%a1,-(%sp)
	bsr	z_flushtime
	move.l	%d0,-(%sp)
	jsr	_asm_in
	addq.l	#4,%sp
	and.l	#0xffff,%d0
	movem.l	(%sp)+,%d1/%a0-%a1
	rts

| OUT: d0 = port, d2 = value, d1 = tstates so far; d0 = extra tstates
z_out:
	movem.l	%d1/%a0-%a1,-(%sp)
	bsr	z_flushtime
	move.l	%d2,-(%sp)
	move.l	%d0,-(%sp)
	jsr	_asm_out
	addq.l	#8,%sp
	movem.l	(%sp)+,%d1/%a0-%a1
	rts

| after an op with IN/OUT that set LastInstruction: d1 = its tstates
z_after_io:
	movem.l	%d1/%a0-%a1,-(%sp)
	bsr	z_flushtime
	move.l	%d1,-(%sp)
	jsr	_asm_after_io
	addq.l	#4,%sp
	movem.l	(%sp)+,%d1/%a0-%a1
	rts

| ROM load/save trap: d1 = tstates so far
z_trap:
	move.l	%d1,-(%sp)
	bsr	z_flush
	jsr	_asm_trap
	move.l	(%sp),%d1
	bsr	z_reload
	move.l	(%sp)+,%d1
	rts

| store with side effects: 4(sp) = tstates so far, 8(sp) addr, 12(sp) val
z_store_slow:
	movem.l	%d0-%d1/%a0-%a1,-(%sp)
	move.l	16+4(%sp),%d1
	bsr	z_flushtime
	move.l	16+12(%sp),-(%sp)
	move.l	16+12(%sp),-(%sp)
	jsr	_mem_store_slow
	addq.l	#8,%sp
	movem.l	(%sp)+,%d0-%d1/%a0-%a1
	rts

| two-byte store: 4(sp) = addr, 8(sp) = value
z_store2_slow:
	movem.l	%d0-%d1/%a0-%a1,-(%sp)
	moveq	#0,%d0
	move.b	16+8+3(%sp),%d0		| lo
	move.l	%d0,-(%sp)
	move.b	16+8+2+4(%sp),%d0	| hi
	move.l	%d0,-(%sp)
	move.l	16+4+8(%sp),-(%sp)	| addr
	jsr	_mem_store2_slow
	lea	12(%sp),%sp
	movem.l	(%sp)+,%d0-%d1/%a0-%a1
	rts

| all Z80 state to the C variables; d1 = tstates of the op so far
z_flush:
	move.b	%d7,_a
	move.b	%d6,_f
	move.w	%d6,-(%sp)
	move.b	(%sp)+,_radjust
	move.b	%d5,_c
	move.w	%d5,-(%sp)
	move.b	(%sp)+,_b
	move.b	%d4,_e
	move.w	%d4,-(%sp)
	move.b	(%sp)+,_d
	move.b	%d3,_l
	move.w	%d3,-(%sp)
	move.b	(%sp)+,_h
	move.w	%a0,_pc
	move.w	%a3,_sp
	move.b	z_a2,_a1
	move.b	z_f2,_f1
	move.b	z_bc2,_b1
	move.b	z_bc2+1,_c1
	move.b	z_de2,_d1
	move.b	z_de2+1,_e1
	move.b	z_hl2,_h1
	move.b	z_hl2+1,_l1
	bra	z_flushtime

| all Z80 state from the C variables; d1 = tstates of the op so far
z_reload:
	moveq	#0,%d7
	move.b	_a,%d7
	moveq	#0,%d6
	move.b	_radjust,-(%sp)
	move.w	(%sp)+,%d6
	move.b	_f,%d6
	moveq	#0,%d5
	move.b	_b,-(%sp)
	move.w	(%sp)+,%d5
	move.b	_c,%d5
	moveq	#0,%d4
	move.b	_d,-(%sp)
	move.w	(%sp)+,%d4
	move.b	_e,%d4
	moveq	#0,%d3
	move.b	_h,-(%sp)
	move.w	(%sp)+,%d3
	move.b	_l,%d3
	moveq	#0,%d0
	move.w	_pc,%d0
	lea	(%a5,%d0.l),%a0
	move.w	_sp,%a3
	move.b	_a1,z_a2
	move.b	_f1,z_f2
	move.b	_b1,z_bc2
	move.b	_c1,z_bc2+1
	move.b	_d1,z_de2
	move.b	_e1,z_de2+1
	move.b	_h1,z_hl2
	move.b	_l1,z_hl2+1
	move.w	#0x8000,%a2
	move.l	_hsync_counter,%a1
	move.l	_tstates,%d0
	sub.l	%d1,%d0
	sub.l	%a1,%d0
	move.l	%d0,z_tbase
	neg.l	%d0
	add.l	#TSMAX,%d0
	move.l	%d0,z_tleft
	move.l	_RasterX,%d0
	sub.l	%a1,%d0
	sub.l	%a1,%d0
	move.l	%d0,z_rxbase
	rts

	.bss
	.even
z_tbase:	.ds.l	1
z_tleft:	.ds.l	1		| TSMAX - z_tbase
z_bbase:	.ds.l	1		| display burst: the table
z_rtkey:	.ds.l	8		| the row tables' keys (0: none)
z_rtab:		.ds.b	2048		| the row tables
z_tabok:	.ds.b	1		| the burst may use a row table
	.even
z_binv:		.ds.w	1		| its offset for inverse, -1: WRX
z_rxbase:	.ds.l	1
z_bc2:		.ds.w	1
z_de2:		.ds.w	1
z_hl2:		.ds.w	1
z_a2:		.ds.b	1
z_f2:		.ds.b	1
z_step:		.ds.b	1
	.even
#ifdef Z80ASM_STATS
	.globl	_z_stats
_z_stats:	.ds.l	33
#endif
	.globl	_z_lastts
_z_lastts:	.ds.l	1	| tstates of the op before (C's ts, for IN/OUT)
	.even
	.text
	.even
