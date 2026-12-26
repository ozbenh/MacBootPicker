/* -*- tab-width: 4; c-basic-offset: 4 -*- vim: set ts=4 sw=4: */
/* SPDX-License-Identifier: GPL-2.0-or-later */

/*******************************************************************************
*
*	FakeDriveMode: show the menu from the driver of a fake drive.
*
*	We add a fake drive at the head of the queue and mask all hard disks. When
*	the ROM reads the fake drive, its driver runs the menu and fails the read.
*	The fake drive then leaves the queue, and its link leads the ROM to the
*	target.
*
*	This patches no trap, but the SE and later boot a PRAM default numbered
*	above 15 before our drive, so it can fail with many volumes.
*
*	PrimeHook (Stub.c) handles the reads.
*
*******************************************************************************/

#include "Picker.h"

/*
 * Find the highest free drive number, as drivers use the lowest ones.
 */
static short FindFreeDriveNumber(void)
{
	short	n;

	for (n = 15; n >= 4; n--)
		if (FindDrive(n) == NULL)
			return n;
	return -1;
}

/*
 * Add the fake drive at the head of the queue and mask the others. Return
 * false if .Picker isn't there to handle it or if all drive numbers are taken.
 */
Boolean ArmFakeDrive(void)
{
	short	driveNum;

	if (gShared->dce == NULL)
		return false;
	driveNum = FindFreeDriveNumber();
	if (driveNum < 0)
	{
		LogStr("No drive number, ");
		return false;
	}
	gShared->primeHook = (HookProc)InStage1(primeHook);
	gShared->fake = (FakeDrive *)InStage1(fakeDrive);
	ClearBytes(gShared->fake, sizeof(FakeDrive));
	gShared->fake->installed = 1;
	gShared->fake->diskInPlace = 8;			/* Not ejectable */
	AddDriveTrap(&gShared->fake->el, ((long)driveNum << 16) | (unsigned short)kFakeRefNum);
	MoveDrive(&gShared->fake->el, NULL);
	MaskOtherDrives(&gShared->fake->el);
	LogDrive("Fake drive", &gShared->fake->el);
	return true;
}

/*
 * Find a drive to boot when the user has no volume to pick: the first drive
 * of the PRAM default, else the first hard disk.
 */
static DrvQElPtr FindDefaultDrive(void)
{
	DefStartRec	rec;
	DrvQElPtr	drive, first;
	short		refNum;

	refNum = 0;
	if (GetOSTrapAddress(_GetDefaultStartup) != GetToolTrapAddress(_UnimplementedTrap))
	{
		GetDefaultStartup(&rec);
		refNum = rec.scsiDev.sdRefNum;
	}
	first = NULL;
	for (drive = (DrvQElPtr)((QHdrPtr)kLMDrvQHdr)->qHead; drive != NULL; drive = (DrvQElPtr)drive->qLink)
	{
		if (drive->dQRefNum == kFakeRefNum || drive->dQRefNum == kSonyRefNum)
			continue;
		if (refNum != 0 && drive->dQRefNum == refNum)
			return drive;
		if (first == NULL)
			first = drive;
	}
	return first;
}

/*
 * Restore BootMask, so that the ROM can try the other drives if the target
 * fails.
 */
static void RestoreBootMask(DrvQElPtr target)
{
	LMWord(kLMBootMask) |= gShared->maskCleared;
	gShared->maskCleared = 0;
	if (target != NULL && target->dQDrive < 16)
		LMWord(kLMBootMask) |= 1 << target->dQDrive;
	LogStr("BootMask back to ");
	LogHex(LMWord(kLMBootMask), 4);
	LogStr("\r");
}

/*
 * Remove the fake drive from the queue. The ROM still follows its link, so
 * point it at the target.
 */
void SteerPastFake(DrvQElPtr target)
{
	DrvQElPtr	fake;

	if (target == NULL)
		target = FindDefaultDrive();
	LogDrive("Target", target);
	RestoreBootMask(target);
	fake = &gShared->fake->el;
	RemoveDrive(fake);
	if (target != NULL)
	{
		MoveDrive(target, NULL);
		fake->qLink = (QElemPtr)target;
	}
	else
		fake->qLink = ((QHdrPtr)kLMDrvQHdr)->qHead;
	gShared->hookState = kHookDone;
}
