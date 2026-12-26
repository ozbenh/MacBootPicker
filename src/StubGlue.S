/* -*- tab-width: 4 -*- vim: set ts=4 sw=4: */
/* SPDX-License-Identifier: GPL-2.0-or-later */

/*******************************************************************************
*
*	Resident stubs of the boot-time hooks, in stage 1: the .Picker driver and
*	the _Read patch.
*
*	Both get the address of their hook from the state block (PickerShared), so
*	a newer copy of the picker can replace the hook without touching the stub.
*	Other patches can chain to the stubs, so they must stay where they are.
*
*******************************************************************************/

#include "Picker.h"

	.text

/* The .Picker driver (Hook.c). dCtlStorage points to the state block, which
 * contains the address of the Prime hook. Without a block or this hook, all
 * reads fail with offLinErr.
 *
 * Prime, Control and Status finish by jumping to IODone via the JIODone vector
 * (Inside Macintosh: Devices, 1-29). a1 points to the DCE and d0 contains the
 * result.
 */

	.globl	StubDriver
	.even
StubDriver:
	.short	0x4D00					/* dNeedLock, dStatEnable, dCtlEnable, dReadEnable */
	.short	0, 0, 0					/* delay, event mask, menu */
	.short	StubOpen - StubDriver
	.short	StubPrime - StubDriver
	.short	StubControl - StubDriver
	.short	StubStatus - StubDriver
	.short	StubClose - StubDriver
	.byte	7
	.ascii	".Picker"
	.even

StubOpen:
StubClose:
	moveq	#0, %d0
	rts

StubPrime:
	movem.l	%d1-%d2/%a0-%a2, -(%sp)
	moveq	#-65, %d0				/* offLinErr */
#if kBuildFakeDriveMode
	move.l	kDCtlStorage(%a1), %d1
	beq.s	1f
	move.l	%d1, %a2
	move.l	kPrimeHookOffset(%a2), %d1
	beq.s	1f
	move.l	%a2, -(%sp)				/* shared */
	move.l	%a0, -(%sp)				/* pb */
	move.l	%d1, %a1
	jsr		(%a1)
	addq.l	#8, %sp
1:
#endif
	movem.l	(%sp)+, %d1-%d2/%a0-%a2
	clr.l	40(%a0)					/* ioActCount */
	bra.s	StubDone

StubControl:
	moveq	#-17, %d0				/* controlErr */
	cmp.w	#7, 26(%a0)				/* csCode 7: eject */
	bne.s	StubDone
	moveq	#0, %d0
	bra.s	StubDone

StubStatus:
	moveq	#-18, %d0				/* statusErr */
StubDone:
	move.l	0x8FC, -(%sp)			/* JIODone */
	rts

#if kBuildReadHookMode

/* Patch for _Read, and its variables, which ArmReadHook (ReadHook.c) sets.
 *
 * a0 points to the parameter block, d1 contains the trap word. The hook returns
 * an error to fail the read, or 0 to let it through.
 *
 * Once it has removed the hooks, it returns the address of its stage 1. It can
 * be another one than ours, if a newer copy of the picker took over. We shrink
 * both, then let the read through.
 *
 * RemoveHooks (Stub.c) removes this patch. If it can't, because someone patched
 * _Read after us, it clears gPatchShared, and we let all
 * reads through.
 */

	.section .text.resident,"ax"

	.globl	gPatchShared
	.globl	gOldRead
gPatchShared:
	.long	0						/* State block, or NULL to let all reads through */
gOldRead:
	.long	0						/* _Read before our patch */

	.globl	ReadPatch
ReadPatch:
	movem.l	%d1-%d2/%a0-%a2, -(%sp)
	move.l	gPatchShared(%pc), %d0
	beq.s	1f
	move.l	%d0, %a2
	move.l	%a2, -(%sp)				/* shared */
	move.l	%a0, -(%sp)				/* pb */
	move.l	kReadHookOffset(%a2), %a1
	jsr		(%a1)
	addq.l	#8, %sp
	tst.l	%d0
	bmi.s	2f
	beq.s	1f
	move.l	%d0, %a0
	bsr.w	ShrinkStage1
	lea		Start(%pc), %a0
	bsr.w	ShrinkStage1
1:	movem.l	(%sp)+, %d1-%d2/%a0-%a2
	move.l	gOldRead(%pc), -(%sp)
	rts
2:	movem.l	(%sp)+, %d1-%d2/%a0-%a2
	move.w	%d0, 16(%a0)			/* ioResult */
	clr.l	40(%a0)					/* ioActCount */
	rts

#endif
