| ZBoot: Zephyr boot loader for the compact Macintosh (SE / SE FDHD / Classic)
|
| SPDX-License-Identifier: Apache-2.0
|
| This is the "driver" of a dedicated SCSI boot disk. During startup the ROM
| probes SCSI IDs 7 -> 0, reads each disk's Driver Descriptor Map, loads the
| type-1 driver into the system heap and calls its first byte with D5 = SCSI
| ID (mac_rom se/os/scsi_boot.s:24-47, 70-126; called from LOADDRIVERS in
| se/boot/boot_search.s before any disk is chosen for booting). Because IDs
| are probed from 7 down, a ZBoot disk on ID 1..6 runs before the Mac OS
| disk on ID 0 gets its driver.
|
| What ZBoot does:
|  1. Show a banner and poll the ROM's KeyMap for h_delay ticks (default
|     2 s). If any key except Caps Lock is down (held since power-on or
|     pressed at the prompt), return to the ROM: no driver is installed for
|     this ID and the ROM boots Mac OS from the next disk as usual. (With
|     flag bit 0 set the logic is inverted and silent: Mac OS boots unless a
|     key is pressed.)
|  2. Read the boot control block (block 127, include/mac/zboot_ota.h): if
|     valid, its primary entry replaces h_img_block/len/sum. Trial boots:
|     TRIAL -> set TRIED and boot the primary; TRIAL+TRIED (not confirmed
|     since) -> swap primary/fallback, set REVERTED, boot the old image.
|     Show a banner on the screen; check MemTop == 4 MB; read the Zephyr image
|     with the ROM SCSI Manager (_SCSIDispatch, polled) into a staging area
|     (default 0x100000); verify a 32-bit word sum.
|  3. Take over: IPL 7, VIA/SCC/5380 quiet, fill the boot-info block at
|     0x3F0000, copy a small trampoline to 0x3F1000 and run it from there.
|     The trampoline copies the image down to address 0 (over the ROM's
|     low-memory globals and over ZBoot itself), then loads SSP/PC from
|     vectors 0/1, like a 68000 reset.
|  Errors before step 3 are shown on screen; after ~15 s ZBoot returns to
|  the ROM so that Mac OS can still boot.
|
| The code is position independent (it runs wherever the ROM put it). It is
| assembled with --register-prefix-optional. '|' starts a comment.

	.equ	MemTop,      0x0108
	.equ	Ticks,       0x016A
	.equ	KeyMap,      0x0174
	.equ	MacosFlag,   0x003F0FF0       | one-shot 'MACO' from Zephyr's `macos` (bootinfo.h)
	.equ	Time,        0x020C
	.equ	SysZone,     0x02A6
	.equ	ROMBase,     0x02AE
	.equ	ScrnBase,    0x0824
	.equ	HWCfgFlags,  0x0B22
	.equ	SCSIDrvrs,   0x0B2E
	.equ	SCSIBase,    0x0C00
	.equ	TimeDBRA,    0x0D00
	.equ	TimeSCCDB,   0x0D02

	.equ	VIA,         0xEFE1FE
	.equ	vBufB,       0x0000
	.equ	vACR,        0x1600
	.equ	vIFR,        0x1A00
	.equ	vIER,        0x1C00
	.equ	SCC_ACTL_RD, 0x9FFFFA
	.equ	SCC_ACTL_WR, 0xBFFFFB
	.equ	IWM_MTROFF,  0xDFF1FF

	.equ	LOADER_VERSION, 2
	.equ	BCB_LBA,        127       | boot control block (zboot_ota.h)
	.equ	BCB_MAGIC,      0x5A424331 | 'ZBC1'
	.equ	CHUNK_BLOCKS,   64        | 32 KB per READ(6)
	.equ	SCREEN_BYTES,   21888     | 512 x 342 / 8
	.equ	ROWBYTES,       64

	.macro	_SCSIDispatch
	.short	0xA815
	.endm

	.text
	.globl	_start
_start:
| ---------------------------------------------------------------- header
| Fixed offsets, patched by loader/mkdisk.py. Keep in sync with it.
	bra.w	entry                       | +0x00
	.ascii	"ZBOOT1\0\0"                | +0x04 magic
h_version:	.short	LOADER_VERSION      | +0x0C
h_flags:	.short	0                   | +0x0E bit0: 1 = key held boots Zephyr
h_img_block:	.long	0                   | +0x10 first block of the image
h_img_len:	.long	0                   | +0x14 image length in bytes
h_img_sum:	.long	0                   | +0x18 sum of big-endian 32-bit words
h_load:		.long	0x00100000          | +0x1C staging address
h_tramp:	.long	0x003F1000          | +0x20 trampoline address
h_bootinfo:	.long	0x003F0000          | +0x24 boot-info block address
h_delay:	.short	120                 | +0x28 key poll window in 60 Hz ticks
h_reserved:	.short	0                   | +0x2A
		.long	0                   | +0x2C

| ---------------------------------------------------------------- variables
| Offsets from a5 (a5 = vars while ZBoot runs; restored before returning).
	.equ	V_ROMSP,  0
	.equ	V_ID,     4
	.equ	V_ROW,    6
	.equ	V_COL,    8
	.equ	V_STAT,   10
	.equ	V_MSG,    12
	.equ	V_SCRN,   14
	.equ	V_CDB,    18
	.equ	V_TIB,    24       | 2 TIB entries = 20 bytes
	.equ	V_SCSI,   44
	.equ	V_OP,     48       | SCSI opcode for scsi_io
	.equ	V_SIZE,   50
	.even
vars:	.space	V_SIZE

| ---------------------------------------------------------------- entry
entry:
	movem.l	d0-d7/a0-a6,-(sp)
	lea	vars(pc),a5
	move.l	sp,V_ROMSP(a5)
	move.w	d5,V_ID(a5)

	| Frame buffer: ScrnBase, or MemTop - 0x5900 if not set yet.
	move.l	ScrnBase.w,d0
	bne.s	1f
	move.l	MemTop.w,d0
	sub.l	#0x5900,d0
1:	move.l	d0,V_SCRN(a5)

	| SCSI base for quiescing later (SE ROM: 0x5FF000; nugget/Classic: 0x580000).
	move.l	SCSIBase.w,d0
	cmp.l	#0x00580000,d0
	blo.s	2f
	cmp.l	#0x005FF000,d0
	bls.s	3f
2:	move.l	#0x00580000,d0
3:	move.l	d0,V_SCSI(a5)

	| ---- one-shot "boot Mac OS" request left by Zephyr (shell command macos)
	cmp.l	#0x4D41434F,MacosFlag
	bne.s	4f
	clr.l	MacosFlag
	bra	ret_rom
4:
	| ---- escape check: is (or becomes) a key held within h_delay ticks?
	move.w	h_flags(pc),d1
	btst	#0,d1
	bne.s	inverted
	| Default: Zephyr boots unless a key is pressed.
	bsr	cls
	lea	s_banner(pc),a0
	bsr	puts
	bsr	show_info
	lea	s_prompt(pc),a0
	bsr	puts
	move.w	h_delay(pc),d0
	bsr	poll_key
	tst.w	d0
	beq.s	boot_zephyr
	lea	s_skip(pc),a0
	bsr	puts
	move.w	#60,d0                     | ~1 s so it can be read
	bsr	wait_ticks
	bra	ret_rom
inverted:
	| Inverted: Mac OS boots unless a key is pressed; stay silent.
	move.w	h_delay(pc),d0
	bsr	poll_key
	tst.w	d0
	beq	ret_rom
	bsr	cls
	lea	s_banner(pc),a0
	bsr	puts
	bsr	show_info

boot_zephyr:

	| ---- boot control block: which image, trial / revert
	lea	bcbuf(pc),a0
	move.l	#BCB_LBA,d0
	moveq	#1,d1
	bsr	scsi_read
	bne	bcb_done                    | unreadable: use the header
	lea	bcbuf(pc),a0
	cmp.l	#BCB_MAGIC,(a0)
	bne	bcb_done
	cmp.w	#1,4(a0)
	bne	bcb_done
	bsr	bcb_sum
	cmp.l	0x1FC(a0),d0
	bne	bcb_done
	move.w	6(a0),d2                    | flags
	btst	#0,d2                       | TRIAL?
	beq.s	bcb_use
	btst	#1,d2                       | TRIED?
	bne.s	1f
	bset	#1,d2                       | first boot of the trial image
	lea	s_trial(pc),a1
	bra.s	3f
1:	tst.l	0x18(a0)                    | not confirmed: revert if possible
	beq.s	2f
	movem.l	8(a0),d0/d1/d3              | swap primary and fallback
	move.l	0x14(a0),8(a0)
	move.l	0x18(a0),0x0C(a0)
	move.l	0x1C(a0),0x10(a0)
	movem.l	d0/d1/d3,0x14(a0)
2:	moveq	#4,d2                       | flags = REVERTED
	lea	s_revert(pc),a1
3:	move.w	d2,6(a0)
	addq.l	#1,0x20(a0)                 | seq
	bsr	bcb_sum
	move.l	d0,0x1FC(a0)
	move.l	#BCB_LBA,d0
	moveq	#1,d1
	bsr	scsi_write
	beq.s	4f
	lea	e_write(pc),a0
	bra	fail
4:	move.l	a1,a0
	bsr	puts
	lea	bcbuf(pc),a0
bcb_use:
	lea	h_img_block(pc),a1
	move.l	8(a0),(a1)+                 | h_img_block
	move.l	0x0C(a0),(a1)+              | h_img_len
	move.l	0x10(a0),(a1)               | h_img_sum
	lea	s_bcb(pc),a0
	bsr	puts
	bsr	show_img
bcb_done:

	| ---- sanity checks
	cmp.l	#0x00400000,MemTop.w
	beq.s	1f
	lea	e_ram(pc),a0
	move.l	MemTop.w,d0
	bra	fail
1:	move.l	h_img_len(pc),d0
	beq.s	2f
	move.l	h_load(pc),d1
	add.l	d0,d1                       | d1 = end of staging
	cmp.l	h_bootinfo(pc),d1
	bhi.s	2f
	move.l	sp,d2
	sub.l	#0x2000,d2                  | keep 8 KB below the ROM stack
	cmp.l	d2,d1
	bhi.s	4f
	move.l	SysZone.w,a0
	move.l	(a0),d2                     | bkLim = end of the system heap
	cmp.l	h_load(pc),d2
	bhi.s	4f
	bra.s	3f
2:	lea	e_len(pc),a0
	bra	fail
4:	lea	e_stage(pc),a0
	move.l	h_load(pc),d0
	bra	fail

	| ---- read the image
3:	lea	s_load(pc),a0
	bsr	puts
	move.l	h_img_len(pc),d6
	add.l	#511,d6
	moveq	#9,d0
	lsr.l	d0,d6                       | d6 = blocks to read
	move.l	h_img_block(pc),d7          | d7 = LBA
	move.l	h_load(pc),a4               | a4 = destination
rd_loop:
	move.l	d6,d1
	cmp.l	#CHUNK_BLOCKS,d1
	bls.s	1f
	moveq	#CHUNK_BLOCKS,d1
1:	move.l	d7,d0
	move.l	a4,a0
	bsr	scsi_read
	beq.s	2f
	move.l	d7,d0                       | retry once
	move.l	a4,a0
	bsr	scsi_read
	beq.s	2f
	lea	e_read(pc),a0
	bra	fail                        | d0 = error/status
2:	add.l	d1,d7
	move.l	d1,d0
	moveq	#9,d2
	lsl.l	d2,d0
	add.l	d0,a4
	moveq	#'.',d0
	bsr	putc
	sub.l	d1,d6
	bne.s	rd_loop

	| ---- verify
	move.l	h_load(pc),a0
	move.l	h_img_len(pc),d1
	addq.l	#3,d1
	lsr.l	#2,d1
	moveq	#0,d0
1:	add.l	(a0)+,d0
	subq.l	#1,d1
	bne.s	1b
	cmp.l	h_img_sum(pc),d0
	beq.s	2f
	lea	e_sum(pc),a0
	bra	fail
2:	move.l	h_load(pc),a0
	move.l	4(a0),d0                    | initial PC must be inside the image
	cmp.l	h_img_len(pc),d0
	bhs.s	3f
	move.l	(a0),d0                     | initial SSP in RAM below 0x3F0000
	beq.s	3f
	cmp.l	h_bootinfo(pc),d0
	bls.s	takeover
3:	lea	e_vec(pc),a0
	bra	fail

| ---------------------------------------------------------------- takeover
takeover:
	lea	s_go(pc),a0
	bsr	puts

	move.w	#0x2700,sr
	| VIA: all interrupts off, flags cleared, timers/shift register idle,
	| sound off and 5380 IRQ masked (PB7, PB6).
	lea	VIA,a0
	move.b	#0x7F,vIER(a0)
	move.b	#0x7F,vIFR(a0)
	move.b	#0x00,vACR(a0)
	or.b	#0xC0,vBufB(a0)
	| SCC: hardware reset of both channels (WR9 = 0xC0) stops AppleTalk etc.
	lea	SCC_ACTL_RD,a0
	lea	SCC_ACTL_WR,a1
	tst.b	(a0)                        | resync register pointer
	bsr	scc_delay
	move.b	#9,(a1)
	bsr	scc_delay
	move.b	#0xC0,(a1)
	bsr	scc_delay
	| 5380: ICR = MR = TCR = SER = 0 (like INITSCSI, boot_install.s:517-523);
	| no bus reset, the BlueSCSI keeps its state.
	move.l	V_SCSI(a5),a0
	clr.b	0x11(a0)
	clr.b	0x21(a0)
	clr.b	0x31(a0)
	clr.b	0x41(a0)
	| Floppy motor off.
	tst.b	IWM_MTROFF

	| New stack just below the trampoline page end.
	move.l	h_tramp(pc),a0
	lea	0x1000(a0),sp

	| ---- boot-info block (struct zboot_info, include/mac/bootinfo.h)
	move.l	h_bootinfo(pc),a1
	move.l	#0x5A424931,(a1)            | 'ZBI1'
	move.w	#1,4(a1)
	move.w	#0x4C,6(a1)
	move.l	MemTop.w,8(a1)
	move.l	ScrnBase.w,0x0C(a1)
	move.l	ROMBase.w,a0
	move.l	a0,0x10(a1)
	move.w	8(a0),0x14(a1)
	move.w	V_ID(a5),0x16(a1)
	move.l	Time.w,0x18(a1)
	move.l	h_img_len(pc),0x1C(a1)
	move.l	h_img_sum(pc),0x20(a1)
	move.l	V_ROMSP(a5),0x24(a1)
	move.l	SysZone.w,0x28(a1)
	move.w	HWCfgFlags.w,0x2C(a1)
	move.b	SCSIDrvrs.w,0x2E(a1)
	move.b	#LOADER_VERSION,0x2F(a1)
	move.w	TimeDBRA.w,0x30(a1)
	move.w	TimeSCCDB.w,0x32(a1)
	lea	KeyMap.w,a0
	lea	0x34(a1),a2
	moveq	#3,d1
1:	move.l	(a0)+,(a2)+
	dbra	d1,1b
	move.l	h_load(pc),0x44(a1)
	move.l	a1,a0
	moveq	#0,d0
	moveq	#(0x48/4)-1,d1
2:	add.l	(a0)+,d0
	dbra	d1,2b
	move.l	d0,0x48(a1)

	| ---- copy the trampoline and run it
	lea	tramp_start(pc),a0
	move.l	h_tramp(pc),a1
	move.w	#(tramp_end-tramp_start)/2-1,d1
3:	move.w	(a0)+,(a1)+
	dbra	d1,3b
	move.l	h_load(pc),a0
	move.l	h_img_len(pc),d0
	move.l	h_tramp(pc),a1
	jmp	(a1)

| Trampoline: runs from high RAM. a0 = staged image, d0 = length.
| Forward copy to 0 is safe: the destination is always below the source.
tramp_start:
	suba.l	a1,a1
	addq.l	#3,d0
	lsr.l	#2,d0
1:	move.l	(a0)+,(a1)+
	subq.l	#1,d0
	bne.s	1b
	movea.l	0.w,sp                      | vector 0: initial SSP
	movea.l	4.w,a0                      | vector 1: initial PC (__start)
	jmp	(a0)
	.even
tramp_end:

| ---------------------------------------------------------------- errors
| a0 = message, d0 = value. Shows both, waits ~15 s, returns to the ROM
| (Mac OS boots from the next disk). Nothing has been destroyed yet.
fail:
	move.l	d0,-(sp)
	move.l	a0,-(sp)
	lea	s_err(pc),a0
	bsr	puts
	move.l	(sp)+,a0
	bsr	puts
	move.l	(sp)+,d0
	bsr	puthex
	lea	s_fallback(pc),a0
	bsr	puts
	move.w	#900,d0
	bsr	wait_ticks
ret_rom:
	movem.l	(sp)+,d0-d7/a0-a6
	rts

| ---------------------------------------------------------------- helpers

| d0.w = number of 60 Hz ticks to wait. Uses the ROM's Ticks counter, with
| a loop limit in case interrupts are off.
wait_ticks:
	movem.l	d1-d2,-(sp)
	move.l	Ticks.w,d1
	and.l	#0xFFFF,d0
	add.l	d0,d1
	move.l	d0,d2
	lsl.l	#8,d2                       | loop limit ~ ticks * 4096 iterations
	lsl.l	#4,d2
1:	move.l	Ticks.w,d0
	cmp.l	d1,d0
	bpl.s	2f
	subq.l	#1,d2
	bne.s	1b
2:	movem.l	(sp)+,d1-d2
	rts

| Poll KeyMap for up to d0.w ticks. Returns d0 = 1 as soon as a key is
| down, 0 if none was seen. Loop limit in case Ticks does not advance.
poll_key:
	movem.l	d1-d3,-(sp)
	move.l	Ticks.w,d1
	and.l	#0xFFFF,d0
	add.l	d0,d1                       | d1 = deadline
	move.l	d0,d3
	lsl.l	#8,d3
	lsl.l	#4,d3                       | d3 = loop limit
1:	bsr.s	key_held
	tst.w	d0
	bne.s	2f
	move.l	Ticks.w,d2
	cmp.l	d1,d2
	bpl.s	2f
	subq.l	#1,d3
	bne.s	1b
	moveq	#0,d0
2:	movem.l	(sp)+,d1-d3
	rts

| d0 = 1 if any key other than Caps Lock is down in KeyMap, else 0.
| KeyMap: bit (code & 7) of byte (code >> 3); Caps Lock = 0x39 -> byte 7 bit 1.
key_held:
	movem.l	d1/a0,-(sp)
	lea	KeyMap.w,a0
	moveq	#0,d0
	or.l	(a0),d0
	or.l	8(a0),d0
	or.l	12(a0),d0
	move.l	4(a0),d1
	and.l	#0xFFFFFFFD,d1               | drop Caps Lock
	or.l	d1,d0
	sne	d0
	and.l	#1,d0
	movem.l	(sp)+,d1/a0
	rts

scc_delay:
	move.l	(sp),(sp)
	move.l	(sp),(sp)
	rts

| a0 = 512-byte block: d0 = sum of its first 127 longwords.
bcb_sum:
	movem.l	d1/a0,-(sp)
	moveq	#0,d0
	moveq	#127-1,d1
1:	add.l	(a0)+,d0
	dbra	d1,1b
	movem.l	(sp)+,d1/a0
	rts

| Read (scsi_read) / write (scsi_write) d1 blocks starting at LBA d0 at a0
| through the ROM SCSI Manager.
| Returns d0 = 0 (Z set) on success, else d0 = error (hi word) | status.
| Preserves d1-d7/a0-a6.
scsi_read:
	move.b	#0x08,V_OP(a5)              | READ(6)
	bra.s	scsi_io
scsi_write:
	move.b	#0x0A,V_OP(a5)              | WRITE(6)
scsi_io:
	movem.l	d1-d7/a0-a4,-(sp)
	move.l	a0,a4
	lea	V_CDB(a5),a2
	move.b	V_OP(a5),(a2)
	move.l	d0,d2
	swap	d2
	and.b	#0x1F,d2
	move.b	d2,1(a2)
	move.w	d0,d2
	lsr.w	#8,d2
	move.b	d2,2(a2)
	move.b	d0,3(a2)
	move.b	d1,4(a2)
	clr.b	5(a2)
	lea	V_TIB(a5),a3
	move.w	#1,(a3)                     | scInc buf, count
	move.l	a4,2(a3)
	move.l	d1,d2
	moveq	#9,d3
	lsl.l	d3,d2
	move.l	d2,6(a3)
	move.w	#7,10(a3)                   | scStop
	clr.l	12(a3)
	clr.l	16(a3)
	clr.w	V_STAT(a5)
	clr.w	V_MSG(a5)

	clr.w	-(sp)                       | SCSIGet
	move.w	#1,-(sp)
	_SCSIDispatch
	move.w	(sp)+,d3
	bne.s	9f
	clr.w	-(sp)                       | SCSISelect(id)
	move.w	V_ID(a5),-(sp)
	move.w	#2,-(sp)
	_SCSIDispatch
	move.w	(sp)+,d3
	bne.s	9f
	clr.w	-(sp)                       | SCSICmd(cdb, 6)
	pea	(a2)
	move.w	#6,-(sp)
	move.w	#3,-(sp)
	_SCSIDispatch
	move.w	(sp)+,d3
	bne.s	5f
	clr.w	-(sp)                       | SCSIRead(tib) / SCSIWrite(tib)
	pea	(a3)
	moveq	#5,d4
	cmp.b	#0x0A,V_OP(a5)
	bne.s	6f
	moveq	#6,d4
6:	move.w	d4,-(sp)
	_SCSIDispatch
	move.w	(sp)+,d3
5:	clr.w	-(sp)                       | SCSIComplete(&stat, &msg, 300)
	pea	V_STAT(a5)
	pea	V_MSG(a5)
	move.l	#300,-(sp)
	move.w	#4,-(sp)
	_SCSIDispatch
	move.w	(sp)+,d4
	tst.w	d3
	bne.s	9f
	move.w	d4,d3
	bne.s	9f
	move.w	V_STAT(a5),d0
	and.w	#0x1E,d0                    | check condition / busy ...
	bne.s	8f
	moveq	#0,d0
	bra.s	10f
8:	moveq	#0,d3
9:	moveq	#0,d0
	move.w	d3,d0
	swap	d0
	move.w	V_STAT(a5),d0
	tst.l	d0
	bne.s	10f
	moveq	#-1,d0
10:	movem.l	(sp)+,d1-d7/a0-a4
	tst.l	d0
	rts

| ---- screen output: 8-pixel cells, 10 lines, 64 x 34 characters.

cls:
	movem.l	d0/a0,-(sp)
	move.l	V_SCRN(a5),a0
	move.w	#SCREEN_BYTES/4-1,d0
1:	clr.l	(a0)+
	dbra	d0,1b
	clr.w	V_ROW(a5)
	clr.w	V_COL(a5)
	movem.l	(sp)+,d0/a0
	rts

| a0 = NUL-terminated string ('\n' = new line)
puts:
	move.l	d0,-(sp)
1:	moveq	#0,d0
	move.b	(a0)+,d0
	beq.s	2f
	bsr.s	putc
	bra.s	1b
2:	move.l	(sp)+,d0
	rts

| d0.b = character
putc:
	movem.l	d0-d2/a0-a1,-(sp)
	cmp.b	#10,d0
	bne.s	1f
	clr.w	V_COL(a5)
	addq.w	#1,V_ROW(a5)
	bra.s	9f
1:	cmp.w	#64,V_COL(a5)
	blo.s	2f
	clr.w	V_COL(a5)
	addq.w	#1,V_ROW(a5)
2:	cmp.w	#34,V_ROW(a5)
	blo.s	3f
	bsr	cls
3:	and.w	#0xFF,d0
	cmp.w	#0x20,d0
	blo.s	4f
	cmp.w	#0x7E,d0
	bls.s	5f
4:	moveq	#'?',d0
5:	sub.w	#0x20,d0
	mulu	#10,d0
	lea	font(pc),a1
	add.w	d0,a1
	move.w	V_ROW(a5),d1
	mulu	#10*ROWBYTES,d1
	add.l	#2*ROWBYTES,d1              | 2-line top margin
	move.w	V_COL(a5),d2
	ext.l	d2
	add.l	d2,d1
	move.l	V_SCRN(a5),a0
	add.l	d1,a0
	moveq	#9,d2
6:	move.b	(a1)+,(a0)
	lea	ROWBYTES(a0),a0
	dbra	d2,6b
	addq.w	#1,V_COL(a5)
9:	movem.l	(sp)+,d0-d2/a0-a1
	rts

| d0.l as 8 hex digits
puthex:
	movem.l	d0-d2,-(sp)
	move.l	d0,d1
	moveq	#7,d2
1:	rol.l	#4,d1
	move.b	d1,d0
	and.w	#0xF,d0
	add.b	#'0',d0
	cmp.b	#'9',d0
	bls.s	2f
	addq.b	#7,d0
2:	bsr	putc
	dbra	d2,1b
	movem.l	(sp)+,d0-d2
	rts

| d0.w as 4 hex digits
puthex4:
	movem.l	d0-d2,-(sp)
	move.w	d0,d1
	swap	d1                          | value in the high word
	moveq	#3,d2
1:	rol.l	#4,d1
	move.b	d1,d0
	and.w	#0xF,d0
	add.b	#'0',d0
	cmp.b	#'9',d0
	bls.s	2f
	addq.b	#7,d0
2:	bsr	putc
	dbra	d2,1b
	movem.l	(sp)+,d0-d2
	rts

show_info:
	lea	s_rom(pc),a0
	bsr	puts
	move.l	ROMBase.w,a0
	move.w	8(a0),d0
	bsr	puthex4
	lea	s_id(pc),a0
	bsr	puts
	moveq	#'0',d0
	add.w	V_ID(a5),d0
	bsr	putc
	lea	s_memtop(pc),a0
	bsr	puts
	move.l	MemTop.w,d0
	bsr	puthex
	lea	s_sp(pc),a0
	bsr	puts
	move.l	V_ROMSP(a5),d0
	bsr	puthex
	lea	s_sys(pc),a0
	bsr	puts
	move.l	SysZone.w,a0
	move.l	(a0),d0
	bsr	puthex
	moveq	#10,d0
	bsr	putc
show_img:
	lea	s_img(pc),a0
	bsr	puts
	move.l	h_img_len(pc),d0
	bsr	puthex
	lea	s_at(pc),a0
	bsr	puts
	move.l	h_img_block(pc),d0
	bsr	puthex
	moveq	#10,d0
	bsr	putc
	rts

| ---------------------------------------------------------------- strings
s_banner:	.asciz	"ZBoot 2 - Zephyr loader for the compact Macintosh\n"
s_prompt:	.asciz	"Press any key now to start Mac OS instead.\n"
s_skip:		.asciz	"Key pressed: skipping Zephyr, starting Mac OS...\n"
s_rom:		.asciz	"ROM "
s_id:		.asciz	"  ID "
s_memtop:	.asciz	"  MemTop "
s_sp:		.asciz	"  SP "
s_sys:		.asciz	"  Heap "
s_img:		.asciz	"Image bytes "
s_at:		.asciz	" at block "
s_load:		.asciz	"Loading "
s_go:		.asciz	" OK\nStarting Zephyr...\n"
s_err:		.asciz	"\n\nZBOOT ERROR: "
e_ram:		.asciz	"need 4 MB RAM, MemTop = "
e_len:		.asciz	"bad image length "
e_stage:	.asciz	"staging area overlaps heap/stack: "
e_read:		.asciz	"SCSI read failed, err/status = "
e_sum:		.asciz	"image checksum mismatch, got "
e_vec:		.asciz	"bad reset vectors, PC = "
e_write:	.asciz	"SCSI write failed (boot control block), err/status = "
s_bcb:		.asciz	"Boot control block: "
s_trial:	.asciz	"Test boot of a new image (reverts unless confirmed)\n"
s_revert:	.asciz	"New image was not confirmed: reverting to the previous one\n"
s_fallback:	.asciz	"\n\nStarting Mac OS from the next disk in 15 s.\nPress any key at the ZBoot prompt to skip Zephyr.\n"
	.even
bcbuf:	.space	512                         | boot control block buffer
	.even
font:
#include "font6x10.inc"
	.even
_end_of_loader:
