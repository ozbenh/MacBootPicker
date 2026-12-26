/* -*- tab-width: 4; c-basic-offset: 4 -*- vim: set ts=4 sw=4: */
/* SPDX-License-Identifier: GPL-2.0-or-later */

/*******************************************************************************
*
*	Entry points of stage 2.
*
*	When the user wants the menu, stage 1 (Loader.c) loads stage 2 into the
*	system heap and calls StartPicker. If that arms a hook, stage 2 stays
*	there and the hook (Stub.c) calls StartDeferredMenu at boot time.
*
*******************************************************************************/

#include "Picker.h"
#include "SCSI.h"

PickerShared		*gShared;
PickerGlobals		gPicker;
Stage1Header		*gStage1;
OwnDisk				gOwnDisk;
PickerConfig		gConfig;
static char			gBlock[512] __attribute__((aligned(2)));	/* The 68000 can't read words at odd addresses */

/*
 * Find the volume that --auto names, or return -1.
 */
short FindAutoChoice(void)
{
	short	i;

	for (i = 0; i < gPicker.volumeCount; i++)
	{
		if ((unsigned char)gConfig.autoID == kAutoDrive)
		{
			if (!InMode(kImmediateMode)
					&& gPicker.volumes[i].drive->dQDrive == gConfig.autoIndex)
				return i;
		}
		else if (gPicker.volumes[i].scsiID == gConfig.autoID
				&& gPicker.volumes[i].partIndex == gConfig.autoIndex)
			return i;
	}
	return -1;
}

/*
 * Run the menu and return the choice, or -1. For tests, --auto chooses a
 * volume without the menu. With --always-show, it operates the menu.
 */
short ChooseVolume(void)
{
	short	choice;
	
	FindDefault();
	if ((gConfig.flags & kCfgAutoChoose) && !(gConfig.flags & kCfgAlwaysShow))
	{
		choice = FindAutoChoice();
		if (choice >= 0 && (gConfig.flags & kCfgSetPRAM) && gPicker.canSetDefault)
			MakeDefault(choice);
	}
	else if (gConfig.flags & kCfgAutoChoose)
		choice = RunMenu(FindAutoChoice());		/* Tests: operate the menu */
	else
		choice = RunMenu(-1);
	LogStr("Choice ");
	LogDec(choice + 1);
	LogStr("\r");
	return choice;
}

/*
 * Reset the globals of stage 2 before a menu.
 */
void InitPicker(void)
{
	ClearBytes(&gPicker, sizeof(gPicker));
	gPicker.blockBuf = gBlock;
	InitSCSI(gOwnDisk.bus);
}

static void LogStart(long entry, long regD5)
{
	LogStr("MacBootPicker " kVersionString "\r");
	LogStr("Entry ");
	LogDec(entry);
	LogStr(" d5 ");
	LogHex(regD5, 8);
	LogStr(" ROM ");
	LogHex(*(unsigned short *)(LMLong(kLMROMBase) + 8), 4);
	LogStr(" CPU ");
	LogDec(LMByte(kLMCPUFlag));
	LogStr(" KeyMap ");
	LogHex(LMLong(kLMKeyMap), 8);
	LogHex(LMLong(kLMKeyMap + 4), 8);
	LogStr(" Button ");
	LogDec(Button());
	LogStr("\r");
	
	LogStr("sysa ");
	LogHex(GetOSTrapAddress(_Gestalt) != GetToolTrapAddress(_UnimplementedTrap)
				? GestaltTrap(gestaltSysArchitecture) : 0, 2);
	LogStr("\r");
	LogStr(SCSIUses43() ? "SCSI Manager 4.3\r" : "Original SCSI Manager\r");
}

/*
 * Arm the hook that shows the menu later, or show it now, depending on the
 * mode. Stage 1 passes the values it got from the ROM, our disk, its own
 * address and the state block. Return what must stay in memory (kKeep...).
 */
long StartPicker(long entry, long regD5, OwnDisk *disk, Stage1Header *stage1, PickerShared *shared)
{
	long	keep;

	gShared = shared;
	gStage1 = stage1;
	gOwnDisk = *disk;
	/* In ImmediateMode, stage 2 stays longer than stage 1's copy */
	gConfig = *(PickerConfig *)InStage1(config);
	InitPicker();
	LogStart(entry, regD5);
	keep = 0;
#if kHasDeferredMenu
	if (InMode(kReadHookMode) || InMode(kFakeDriveMode))
		keep = ArmHook();
#endif
#if kBuildImmediateMode
	if (InMode(kImmediateMode))
		keep = RunImmediateMenu();
#endif
	LogFlush();
	return keep;
}
