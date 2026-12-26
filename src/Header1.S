/* -*- tab-width: 4 -*- vim: set ts=4 sw=4: */
/* SPDX-License-Identifier: GPL-2.0-or-later */

/*******************************************************************************
*
*	Header of stage 1. The ROM loads the driver partition into the system heap
*	and calls it at offset 0 (the primary entry), with the SCSI ID in d5 for
*	ROMs with the original SCSI manager. For ROMs with SCSI Manager 4.3 (assuming
*	the partition is "Apple_Driver43"), it enters at offset 8 instead (the
*	secondary entry), with a DeviceIdent in d5. a0 points to the partition map
*	entry of the first Apple_HFS partition (block 1 on the Mac Plus).
*	d7 contains sbData from block 0. See Technote 1189, "How the ROM Loads SCSI
*	and ATA Drivers".
*
*	The ROM only loads stage 1: this file, Loader.c and the hooks' stubs.
*	Loader.c reads stage 2 when the user wants the menu.
*
*	The ROM never frees the block that contains stage 1. We shrink it once the
*	hooks are gone, or at once if we don't arm any. Only this file and the
*	.text.resident section, which come first (Picker.ld), stay in memory. In
*	ImmediateMode, stage 2 stays too (Immediate.c).
*
*	Stage 2 finds the hooks' stubs through this header. Keep it in sync with
*	Stage1Header in Picker.h.
*
*	We install no driver and return 0 in d0.
*
*******************************************************************************/

#include "Picker.h"

	.section .header,"ax"

	.globl	Start
Start:
	/* The layout here must match "struct Stage1Header" in Picker.h */
	bra.w	PrimaryEntry			/* +0 */
	.ascii	"BPKR"					/* +4 */
	bra.w	SecondaryEntry			/* +8 */
	.short	4						/* +12: header version */
	.long	End - Start				/* +14: what the ROM must load */

/* +18: Offsets, for mkpicker.py, ShrinkStage1 and stage 2 */

	.short	gConfig - Start
	.short	ResidentEnd - Start

#if kHasDeferredMenu
/* Used by ReadHookMode and FakeDriveMode */

	.short	StubDriver - Start
#endif

#if kBuildReadHookMode
/* Used by ReadHookMode */

	.short	ReadPatch - Start
	.short	ReadHook - Start
	.short	gPatchShared - Start
	.short	gOldRead - Start
#endif

#if kBuildFakeDriveMode
/* Used by FakeDriveMode */

	.short	PrimeHook - Start
	.short	gStubFake - Start
#endif

/* Check the size. The assembler can't do that if there's a label after Start */

	.if		. - Start - kStage1HeaderSize
	.error	"Header1.S doesn't match Stage1Header in Picker.h"
	.endif

PrimaryEntry:
	moveq	#0, %d0
	bra.s	CommonEntry
SecondaryEntry:
	moveq	#1, %d0
CommonEntry:
	movem.l	%d1-%d7/%a0-%a6, -(%sp)
	move.l	%d7, -(%sp)				/* sbData */
	move.l	%a0, -(%sp)				/* partition map entry */
	move.l	%d5, -(%sp)				/* SCSI ID or DeviceIdent */
	move.l	%d0, -(%sp)				/* entry: 0 primary, 1 secondary */
	bsr.w	RunStageOne
	lea		16(%sp), %sp
	tst.l	%d0						/* Does a hook need all of stage 1? */
	bne.s	1f
	lea		Start(%pc), %a0
	bsr.s	ShrinkStage1
1:	movem.l	(%sp)+, %d1-%d7/%a0-%a6
	moveq	#0, %d0
	rts

/* Free all of a stage 1, except its resident part. a0 points to its start. Only
 * call this from the resident part.
 */

	.globl	ShrinkStage1
ShrinkStage1:
	moveq	#0, %d0
	move.w	kResidentSizeOffset(%a0), %d0
	.short	0xA020					/* _SetPtrSize */
	rts
