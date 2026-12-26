/* -*- tab-width: 4; c-basic-offset: 4 -*- vim: set ts=4 sw=4: */
/* SPDX-License-Identifier: GPL-2.0-or-later */

/*******************************************************************************
*
*	Part of the boot-time hooks that lives in stage 1, in the block where the
*	ROM loads our driver.
*
*	The stubs (StubGlue.S) call PrimeHook or ReadHook through the state block.
*	When the ROM reads boot blocks, the hook runs the menu from stage 2. The
*	hooks and stage 2 go away once the ROM has its drive. ReadPatch then frees
*	stage 1 too, except its resident part (Header1.S).
*
*	A newer copy of the picker on another disk can take over. It finds .Picker
*	in unit 39 and puts its own hooks and stage 2 in the state block (Hook.c).
*
*******************************************************************************/

#include "Picker.h"

#define kBootReadSize	1024

#if kBuildFakeDriveMode
FakeDrive		gStubFake;			/* The fake drive */
#endif

typedef void (*BootProc)(PickerShared *shared);

/*
 * Check whether the ROM is reading boot blocks: 1024 bytes at offset 0 of the
 * drive in BootDrive. ArmRead (Hook.c) clears BootDrive, so this ignores the
 * reads of other drivers until the ROM starts to boot.
 */
static Boolean IsBootRead(IOParam *pb)
{
	return LMWord(kLMBootDrive) != 0 && pb->ioVRefNum == LMWord(kLMBootDrive)
			&& (pb->ioPosMode & 3) == fsFromStart && pb->ioPosOffset == 0
			&& pb->ioReqCount == kBootReadSize;
}

/*
 * Add a line to the log. Stage 1 can't use Log.c.
 */
static void AppendLog(PickerShared *s, const char *str)
{
	while (*str && s->logLength < kLogSize - 1)
		s->log[s->logLength++] = *str++;
}

static void WriteLog(PickerShared *s)
{
	short	i;

	if (gConfig.logBlock == 0)
		return;
	for (i = s->logLength; i < kLogSize; i++)
		s->log[i] = 0;
	DiskTransfer(gConfig.logBlock, kLogBlocks, s->log, true);
}

/*
 * Run the menu of stage 2, which stage 1 left in the system heap.
 */
static void CallDeferredMenu(PickerShared *s)
{
	BootProc	boot;

	boot = (BootProc)(s->stage2 + ((Stage2Header *)s->stage2)->startDeferredMenu);
	boot(s);
}

/*
 * Remove the hooks once the ROM has its drive: restore BootMask and _Read,
 * free unit 39, stage 2 and the state block.
 *
 * If someone patched _Read after us, our patch must stay. It then lets all
 * reads through. When Prime calls this (inPrime), the DCE must stay because
 * IODone still uses it.
 */
static void RemoveHooks(PickerShared *s, Boolean inPrime)
{
	DCtlHandle		*table;
#if kBuildReadHookMode
	Stage1Header	*stage1;
#endif

	LMWord(kLMBootMask) |= s->maskCleared;
	s->maskCleared = 0;
#if kBuildReadHookMode
	stage1 = s->patchStage1;
	if (stage1 != NULL)
	{
		if ((Ptr)GetOSTrapAddress(_Read) == Stage1Address(stage1, readPatch))
		{
			SetOSTrapAddress(*(UniversalProcPtr *)Stage1Address(stage1, oldRead), _Read);
			AppendLog(s, "_Read restored\r");
		}
		else
			AppendLog(s, "_Read patched over, ours stays\r");
		*(PickerShared **)Stage1Address(stage1, patchShared) = NULL;
	}
#endif
	table = (DCtlHandle *)LMLong(kLMUTableBase);
	if (s->dce != NULL && table[kFakeUnit] == s->dce)
	{
		table[kFakeUnit] = NULL;
		(*s->dce)->dCtlStorage = NULL;
		if (!inPrime)
			DisposeHandle((Handle)s->dce);
		AppendLog(s, "Unit 39 freed\r");
	}
	s->dce = NULL;
	WriteLog(s);
	DisposePtr(s->stage2);
	DisposePtr((Ptr)s);
}

#if kBuildFakeDriveMode

/*
 * Handle the reads of our fake drive. The ROM's boot read runs the menu, and
 * SteerPastFake (Hook.c) links our drive to the target. We fail every read
 * with offLinErr, so the ROM moves on to the target.
 */
long PrimeHook(IOParam *pb, PickerShared *s)
{
	if (s->hookState != kHookArmed || !IsBootRead(pb))
		return offLinErr;
	s->hookState = kHookBusy;
	CallDeferredMenu(s);
	RemoveHooks(s, true);
	return offLinErr;
}

#endif

#if kBuildReadHookMode

/*
 * Handle _Read until the ROM boots a drive. Return noErr to let a read
 * through, or an error to fail it. Once we have removed the hooks, return the
 * address of our stage 1, so that ReadPatch shrinks it.
 *
 * The first boot read runs the menu. If the user picks another drive, we fail
 * the boot reads until the ROM reaches that one. SteerBootLoop (Hook.c) makes
 * it the next one in the queue.
 */
long ReadHook(IOParam *pb, PickerShared *s)
{
	if (!IsBootRead(pb))
		return noErr;
	if (s->hookState == kHookArmed)
	{
		s->hookState = kHookBusy;
		s->bootDrive = pb->ioVRefNum;
		CallDeferredMenu(s);
		if (s->hookState == kHookWaiting)
			return offLinErr;
		RemoveHooks(s, false);					/* Boot this drive */
		return (long)Start;
	}
	if (s->hookState == kHookWaiting)
	{
		if (pb->ioVRefNum != s->targetDrive)
			return offLinErr;
		AppendLog(s, "Target read\r");
		RemoveHooks(s, false);
		return (long)Start;
	}
	return noErr;
}

#endif
