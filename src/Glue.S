/* -*- tab-width: 4 -*- vim: set ts=4 sw=4: */
/* SPDX-License-Identifier: GPL-2.0-or-later */

/*******************************************************************************
*
*	Assembly helpers: QuickDraw globals, _AddDrive patch and key translation.
*
*******************************************************************************/

#include "Picker.h"

	.text

/* void RunWithQD(void (*proc)(long), long param)
 *
 * Call proc(param) with new QuickDraw globals on the stack, as SCSIFakePatch's
 * BootCodeAsm does. InitGraf stores the address of thePort at 0(a5). thePort
 * is the last field of the globals, at -4(a5).
 */

	.globl	RunWithQD
RunWithQD:
	link	%a6, #0
	movem.l	%d2-%d7/%a2-%a5, -(%sp)
	subq.l	#4, %sp					/* 0(a5): pointer to thePort */
	move.l	%sp, %a5
	lea		-kQDGlobalsSize(%sp), %sp
	pea		-4(%a5)
	.short	0xA86E					/* _InitGraf */
	move.l	12(%a6), -(%sp)
	move.l	8(%a6), %a0
	jsr		(%a0)
	addq.l	#4, %sp
	lea		kQDGlobalsSize+4(%sp), %sp
	movem.l	(%sp)+, %d2-%d7/%a2-%a5
	unlk	%a6
	rts

#if kBuildImmediateMode

/* Patch for _AddDrive: call the original, then AddDriveHook, which can move
 * the drive in the queue. a0 points to the drive queue element. d0 contains
 * the drive number (high word) and the refNum (low word).
 */

	.globl	AddDrivePatch
AddDrivePatch:
	move.l	%a0, -(%sp)
	move.l	gOldAddDrive(%pc), %a1
	jsr		(%a1)
	move.l	(%sp)+, %a0
	movem.l	%d0-%d2/%a0-%a1, -(%sp)
	move.l	%a0, -(%sp)
	bsr.w	AddDriveHook
	addq.l	#4, %sp
	movem.l	(%sp)+, %d0-%d2/%a0-%a1
	rts

#endif

/* Replace the System's key translation routines (Key1Trans and Key2Trans).
 * They get a key code in d2 and return a character in d0. The menu uses the
 * key code, so any character will do except 0: the Mac Plus ROM only posts
 * that one once.
 */

	.globl	KeyTransStub
KeyTransStub:
	moveq	#0, %d0
	move.b	%d2, %d0
	bset	#7, %d0
	rts
