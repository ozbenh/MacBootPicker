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
*	We install no driver ourselves. If the disk has another driver after ours,
*	Loader.c loads it, we call it as the ROM would and return its d0. The ROMs
*	of the SE and later, until SCSI Manager 4.3, free a driver that returns 4
*	bytes further than its normal return address. We handle that ourselves, as
*	the ROM would free us instead.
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
	move.l	%d5, -(%sp)				/* SCSI ID or DeviceIdent */
	move.l	%d0, -(%sp)				/* entry: 0 primary, 1 secondary */
	bsr.w	RunStageOne
	addq.l	#8, %sp
	moveq.l	#0, %d3					/* Result code for the ROM */
	/* Do we have a chained driver ? */
	tst.l	%d0
	beq.s	2f

	/* Call the disk's own driver with the registers that the ROM gave us. If it
	 * doesn't want to stay in memory, it adds 4 to its return address: it then
	 * skips the two instructions there, and we free it.
	 * We first push the address we want the chained driver to return to and the
	 * driver entry point on the stack so an rts will enter the driver and it will
	 * return where we told it to (or 4 bytes further).
	 * Then we restore the bulk of the registers without popping them off the stack
	 * before rts'ing into the chained driver
	 */
	pea		_ChainDrvRetNormal(%pc)
	move.l	%d0, -(%sp)
	movem.l	8(%sp), %d1-%d7/%a0-%a6
	rts
_ChainDrvRetNormal:
	move.l	%d0, %d3				/* these two instructions */
	bra.s	2f						/* must be 4 bytes */
_ChainDrvRetFail:
	/* Chained driver failed, retrieve the Ptr's real address and free it */
	move.l	%d0, %d3				/* d3 has the result code we will return */
	move.l	gNextDriver(%pc), %a0
	_DisposePtr

	.if		_ChainDrvRetFail - _ChainDrvRetNormal - 4
	.error	"_ChainDrvRetFail must be 4 bytes after _ChainDrvRetNormal"
	.endif

	/* Check if we need to keep all of stage 1 */
2:	move.b	gKeepStage1(%pc), %d0
	bne.s	3f
	/* Nope, shrink it to the minimum that must stay resident */
	lea		Start(%pc), %a0
	bsr.s	ShrinkStage1
3:	move.l	%d3, %d0
	movem.l	(%sp)+, %d1-%d7/%a0-%a6
	rts

/* Free all of a stage 1, except its resident part. a0 points to its start. Only
 * call this from the resident part.
 */

	.globl	ShrinkStage1
ShrinkStage1:
	moveq	#0, %d0
	move.w	kResidentSizeOffset(%a0), %d0
	_SetPtrSize
	rts
