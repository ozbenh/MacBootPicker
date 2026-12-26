/* -*- tab-width: 4; c-basic-offset: 4 -*- vim: set ts=4 sw=4: */
/* SPDX-License-Identifier: GPL-2.0-or-later */

/*******************************************************************************
*
*	ReadHookMode: show the menu from a patch on _Read. This is the default.
*
*	The first boot read runs the menu. Unless the user picks that very drive,
*	we fail the read, move the target right after it in the queue and mask all
*	other hard disks. The patch goes away when the ROM reads the target.
*
*	ReadHook (Stub.c) handles the reads.
*
*******************************************************************************/

#include "Picker.h"

/*
 * Patch _Read. ReadPatch needs the state block and the original _Read, so set
 * these first.
 */
Boolean ArmReadHook(void)
{
	gShared->readHook = (HookProc)InStage1(readHook);
	gShared->patchStage1 = gStage1;
	*(PickerShared **)InStage1(patchShared) = gShared;
	*(ProcPtr *)InStage1(oldRead) = (ProcPtr)GetOSTrapAddress(_Read);
	/* The ROM sets BootDrive before each boot read. Clear it so that IsBootRead
	 * ignores the reads of drivers that load after us.
	 */
	LMWord(kLMBootDrive) = 0;
	SetOSTrapAddress((UniversalProcPtr)InStage1(readPatch), _Read);
	LogStr("_Read patched\r");
	return true;
}

/*
 * Arrange the drive queue so that the ROM boots target, or its own choice if
 * that's NULL.
 */
void SteerPastRead(DrvQElPtr target)
{
	DrvQElPtr	current;

	current = FindDrive(gShared->bootDrive);
	LogDrive("Boot read", current);
	if (target == NULL)
		target = current;					/* Let the ROM boot this one */
	LogDrive("Target", target);
	if (target == current || current == NULL)
	{
		gShared->hookState = kHookDone;
		return;
	}
	/* Make the target the next drive, and the only hard disk to try */
	MoveDrive(target, current);
	MaskOtherDrives(target);
	gShared->targetDrive = target->dQDrive;
	gShared->hookState = kHookWaiting;
}
