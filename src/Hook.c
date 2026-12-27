/* -*- tab-width: 4; c-basic-offset: 4 -*- vim: set ts=4 sw=4: */
/* SPDX-License-Identifier: GPL-2.0-or-later */

/*******************************************************************************
*
*	What ReadHookMode and FakeDriveMode have in common.
*
*	Both delay the menu until all drivers have added their drives. StartPicker
*	only arms a hook, then the ROM loads the other drivers. When the ROM reads
*	the first boot blocks, the hook shows the menu.
*
*	To boot, the ROM walks the drive queue and reads the boot blocks of each
*	drive with _Read. It skips the drives whose BootMask bit is clear. When a
*	read fails with offLinErr, it moves on to the next drive. The Mac SE and
*	later try the PRAM default first, and ignore BootMask for drives numbered
*	above 15.
*
*	ReadHook.c and FakeDrive.c arm the hook of each mode and steer the ROM to
*	the drive that the user picks. Stub.c and StubGlue.S contain the part in
*	stage 1, which handles the reads.
*
*	Both use a driver, .Picker (StubGlue.S), in unit 39: refNum -40, or SCSI
*	ID 7, which is the Mac itself. Its dCtlStorage points to the state block,
*	so another copy of the picker can find it.
*
*******************************************************************************/

#include "Picker.h"

#define dOpened			0x0020		/* dCtlFlags */

/*
 * Find the state block of another copy of the picker, or NULL.
 */
static PickerShared *FindPicker(void)
{
	DCtlHandle		*table;
	DCtlPtr			dce;
	unsigned char	*name;
	PickerShared	*s;
	unsigned short	i;

	table = (DCtlHandle *)LMLong(kLMUTableBase);
	for (i = 0; i < LMWord(kLMUnitNtryCnt); i++)
	{
		if (table[i] == NULL || *table[i] == NULL)
			continue;
		dce = *table[i];
		if ((dce->dCtlFlags & dRAMBased) || dce->dCtlDriver == NULL)
			continue;
		name = (unsigned char *)dce->dCtlDriver + 18;
		if (!EqualBytes(name, "\p.Picker", 8))
			continue;
		s = (PickerShared *)dce->dCtlStorage;
		if (s != NULL && s->signature == kSharedSig)
			return s;
	}
	return NULL;
}

/*
 * Install stage 1's .Picker driver in unit 39.
 */
static Boolean InstallStub(void)
{
	DCtlHandle	dce;
	Ptr			driver;

	if (LMWord(kLMUnitNtryCnt) <= kFakeUnit || ((DCtlHandle *)LMLong(kLMUTableBase))[kFakeUnit] != NULL)
		return false;
	driver = InStage1(stubDriver);
	if (DrvrInstallTrap(driver, kFakeRefNum) != noErr)
		return false;
	dce = ((DCtlHandle *)LMLong(kLMUTableBase))[kFakeUnit];
	if (dce == NULL)
		return false;
	/* dCtlDriver is a pointer, not a handle, and the driver is already open */
	(*dce)->dCtlDriver = (void *)driver;
	(*dce)->dCtlFlags = (*(short *)driver | dOpened) & ~dRAMBased;
	(*dce)->dCtlRefNum = kFakeRefNum;
	(*dce)->dCtlStorage = (Handle)gShared;
	HLock((Handle)dce);					/* The Device Manager keeps pointers to it */
	gShared->dce = dce;
	return true;
}

static void RemoveStub(void)
{
	if (gShared->dce == NULL)
		return;
	((DCtlHandle *)LMLong(kLMUTableBase))[kFakeUnit] = NULL;
	DisposeHandle((Handle)gShared->dce);
	gShared->dce = NULL;
}

/*
 * Find a drive by its number.
 */
DrvQElPtr FindDrive(short driveNum)
{
	DrvQElPtr	drive;

	for (drive = (DrvQElPtr)((QHdrPtr)kLMDrvQHdr)->qHead; drive != NULL; drive = (DrvQElPtr)drive->qLink)
		if (drive->dQDrive == driveNum)
			return drive;
	return NULL;
}

/*
 * Prevent the ROM from booting any hard disk except "keep". This also covers
 * drives that drivers add later. Floppies stay bootable.
 */
void MaskOtherDrives(DrvQElPtr keep)
{
	DrvQElPtr		drive;
	unsigned short	leave;

	if (gConfig.flags & kCfgNoBootMask)
		return;
	leave = 0;
	if (keep != NULL && keep->dQDrive < 16)
		leave |= 1 << keep->dQDrive;
	for (drive = (DrvQElPtr)((QHdrPtr)kLMDrvQHdr)->qHead; drive != NULL; drive = (DrvQElPtr)drive->qLink)
		if (drive->dQRefNum == kSonyRefNum && drive->dQDrive < 16)
			leave |= 1 << drive->dQDrive;
	gShared->maskCleared |= LMWord(kLMBootMask) & ~leave;
	LMWord(kLMBootMask) &= leave;
	if (keep != NULL && keep->dQDrive < 16)
		LMWord(kLMBootMask) |= 1 << keep->dQDrive;
	LogStr("BootMask ");
	LogHex(LMWord(kLMBootMask), 4);
	LogStr("\r");
}

void LogDrive(const char *what, DrvQElPtr drive)
{
	LogStr(what);
	if (drive == NULL)
	{
		LogStr(": none\r");
		return;
	}
	LogStr(": drive ");
	LogDec(drive->dQDrive);
	LogStr(" refNum ");
	LogHex(drive->dQRefNum, 4);
	LogStr("\r");
}

/*
 * Take over the hook of an older copy of the picker. It then runs the menu
 * from our stage 2 and logs to our disk. Return what must stay in memory.
 */
static long TakeOver(PickerShared *other)
{
	short	keep;

	keep = 0;
	LogStr("Hooks already armed, version ");
	LogDec(other->version);
	if (other->layout == kSharedLayout && other->version < kPickerVersion
			&& other->hookState == kHookArmed)
	{
#if kBuildReadHookMode
		other->readHook = (HookProc)InStage1(readHook);
#endif
#if kBuildFakeDriveMode
		other->primeHook = (HookProc)InStage1(primeHook);
#endif
		DisposePtr(other->stage2);
		other->stage2 = gShared->stage2;
		other->version = kPickerVersion;
		keep = kKeepStage2 | kKeepStage1;
		LogStr(", ours now");
	}
	LogStr("\r");
	return keep;
}

/*
 * Arm the hook of our mode, unless another copy of the picker already did.
 * Return what must stay in memory (kKeep...), or 0 if it fails.
 */
long ArmHook(void)
{
	PickerShared	*other;
	Boolean			armed;

	other = FindPicker();
	if (other != NULL)
		return TakeOver(other);

	if (!InstallStub())
		LogStr("Unit 39 taken, ");
	gShared->mode = gConfig.mode;
	armed = false;
#if kBuildReadHookMode
	if (InMode(kReadHookMode))
		armed = ArmReadHook();
#endif
#if kBuildFakeDriveMode
	if (InMode(kFakeDriveMode))
		armed = ArmFakeDrive();
#endif
	if (!armed)
	{
		RemoveStub();
		LogStr("No hook, no menu\r");
		return 0;
	}
	gShared->hookState = kHookArmed;
	return kKeepShared | kKeepStage2 | kKeepStage1;
}

/*
 * Scan the drive queue and let the user choose. RunWithQD calls this. param
 * points to the choice.
 */
static void ScanAndChooseAtBoot(long param)
{
	ShowWatchCursor();
	ScanDrives(true);
	InitCursor();
	*(short *)param = ChooseVolume();
}

/*
 * Show a menu of the drives in the queue, then steer the ROM to the choice.
 * The mode that armed the hook decides how, as we can take over another copy.
 */
static void RunDeferredMenu(void)
{
	short		choice;
	DrvQElPtr	target;

	InitPicker();
	LogStr("Boot menu, BootMask ");
	LogHex(LMWord(kLMBootMask), 4);
	LogStr("\r");
	RunWithQD(ScanAndChooseAtBoot, (long)&choice);
	target = choice >= 0 ? gPicker.volumes[choice].drive : NULL;
#if kBuildReadHookMode
	if (gShared->mode == kReadHookMode)
		SteerPastRead(target);
#endif
#if kBuildFakeDriveMode
	if (gShared->mode == kFakeDriveMode)
		SteerPastFake(target);
#endif
	LogFlush();
}

/*
 * Show the menu when a hook sees the ROM's boot read. Enable interrupts while
 * the menu runs.
 */
void StartDeferredMenu(PickerShared *shared)
{
	unsigned short	saveSR;

	gShared = shared;
	saveSR = GetSR();
	SetSR(saveSR & ~kIntMask);
	RunDeferredMenu();
	SetSR(saveSR);
}
