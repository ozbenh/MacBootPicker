/* -*- tab-width: 4; c-basic-offset: 4 -*- vim: set ts=4 sw=4: */
/* SPDX-License-Identifier: GPL-2.0-or-later */

/*******************************************************************************
*
*	ImmediateMode: show the menu as soon as the ROM loads our driver.
*
*	The disks have no drives yet, so ScanBus reads the SCSI disks
*	directly. It looks for disks with a Mac SCSI driver in their driver
*	descriptor map, and for the Apple_HFS partitions in their partition map
*	(Inside Macintosh: Devices, "The Structure of Block Devices"; Technote
*	1189).
*
*	We then patch _AddDrive (Glue.S) and wait for the target's driver to add
*	its drive:
*
*	*	We move the target to the head of the drive queue. The Mac Plus
*		has no default and boots the first drive it can.
*	*	We clear the BootMask bits of the other hard disks, as the SE and
*		later try the PRAM default first. We only do this once the target
*		shows up. If it never does, the ROM can still boot another disk.
*
*	Changing the PRAM default instead doesn't work, because the ROM reads it
*	before it loads the drivers. For tests, kCfgSetPRAM also changes it for
*	the next boots. With SCSI Manager 4.3 in ROM that must wait for the
*	target's driver, which provides the value (Technote 1189, "Startup Disk").
*
*******************************************************************************/

#include "Picker.h"
#include "SCSI.h"
#include "artwork.h"

#define kPartitionIsStartup	0x80000000	/* Bit in pmPartStatus (Technote 1189) */

/* Stage 2 stays in memory after SteerTo, so these can live here */
ProcPtr			gOldAddDrive;		/* Original _AddDrive, for Glue.S */
static short	gTargetRefNum;		/* refNum of the driver that adds the target */
static short	gTargetIndex;		/* Number of drives its driver adds before the target */
static short	gTargetSkip;		/* How many of these have the same size */
static unsigned long	gTargetSize;	/* The target's size in blocks */
static short	gDrivesSeen;		/* Number of drives its driver added so far */
static Boolean	gSteered;			/* The target showed up in the queue */
static unsigned short	gMaskLater;	/* BootMask bits to clear once the target shows up */

/*
 * Check whether a disk has a Mac SCSI driver, other than ours.
 */
static Boolean HasMacDriver(short id, unsigned char *ddm)
{
	short	count, i;

	if (id == gOwnDisk.id)
		return FindNextDriver((Block0 *)ddm) != NULL;

	count = Get16(ddm + 16);
	for (i = 0; i < count && i < 61; i++)
		if (Get16(ddm + 18 + i * 8 + 6) == kDriverTypeMacSCSI)
			return true;
	return false;
}

/*
 * Read the volume header and the boot blocks of a partition, and add it to
 * the list.
 */
static void AddVolume(short id, short partIndex, unsigned long start, unsigned long size,
		Boolean isStartup, char *product)
{
	unsigned char	*b;
	BootVolume		*v;

	if (gPicker.volumeCount >= kMaxVolumes)
		return;
	v = &gPicker.volumes[gPicker.volumeCount];
	ClearBytes(v, sizeof(BootVolume));
	v->scsiID = id;
	v->labelID = id;
	v->labelBus = gOwnDisk.bus;
	v->partIndex = partIndex;
	v->isStartup = isStartup;
	v->partSize = size;
	v->kind = kVolOther;
	v->icon = kIconDisk;
	BlockMove(product, v->product, 16);

	b = (unsigned char *)gPicker.blockBuf;

	/* Read the HFS master directory block, or the HFS+ volume header */
	if (SCSIReadBlock(id, start + 2, (Ptr)b) != noErr)
		return;
	if (Get16(b) == kHFSSig)
	{
		v->kind = Get16(b + 124) == kHFSPlusSig ? kVolHFSPlus : kVolHFS;
		BlockMove(b + 36, v->name, b[36] < 27 ? b[36] + 1 : 28);
		if (v->name[0] > 27)
			v->name[0] = 27;
	}

	if (SCSIReadBlock(id, start, (Ptr)b) == noErr)
		v->hasBootBlocks = Get16(b) == kBootBlocksSig;

	v->enabled = CanBootVolume(v);

	gPicker.volumeCount++;
	LogVolume(v);
}

/*
 * Add the HFS partitions of a SCSI disk to the list.
 */
static void ScanDisk(unsigned short id)
{
	unsigned char	*b;
	char			product[16];
	unsigned long	mapBlocks, block, start, size;
	short			partIndex;
	OSErr			err;

	b = (unsigned char *)gPicker.blockBuf;

	/* Some old disks send less than 36 bytes, which can cause an error. Use
	 * what we get, unless there's no disk.
	 */
	ClearBytes(b, 36);
	err = SCSIInquiry(gOwnDisk.bus, id, (Ptr)b, 36);
	if (err == kSCSICommErr || err == kSCSISelectTimeout)
		return;
	LogStr("ID ");
	LogDec(id);
	LogStr(": type ");
	LogHex(b[0], 2);
	LogStr(" ");
	BlockMove(b + 16, product, 16);
	LogStr("\"");
	LogText(product, 16);
	LogStr("\"");
	if ((b[0] & 0x1F) != 0 && (b[0] & 0x1F) != 7)
	{
		LogStr(", not a disk\r");
		return;
	}

	err = SCSIReadBlock(id, 0, (Ptr)b);
	if (err != noErr || Get16(b) != kDDMSig || Get16(b + 2) != 512)
	{
		LogStr(", no driver map\r");
		return;
	}
	if (!HasMacDriver(id, b))
	{
		LogStr(", no Mac SCSI driver\r");
		return;
	}
	LogStr("\r");

	err = SCSIReadBlock(id, 1, (Ptr)b);
	if (err != noErr || Get16(b) != kPMSig)
		return;
	mapBlocks = Get32(b + 4);

	partIndex = 0;
	for (block = 1; block <= mapBlocks; block++)
	{
		if (block > 1)
		{
			err = SCSIReadBlock(id, block, (Ptr)b);
			if (err != noErr || Get16(b) != kPMSig)
				return;
		}
		if (EqualBytes(b + 48, "Apple_HFS", 10))
		{
			/* The volume starts pmLgDataStart blocks into the partition
			 * (Technote 1189). Apple's tools set this to 0, others don't.
			 */
			start = Get32(b + 8) + Get32(b + 80);
			size = Get32(b + 84);
			if (size == 0)
				size = Get32(b + 12) - Get32(b + 80);
			AddVolume(id, partIndex++, start, size, (Get32(b + 88) & kPartitionIsStartup) != 0, product);
		}
	}
}

/*
 * List the volumes of all SCSI disks. Ours only has some if it contains
 * another driver.
 */
static void ScanBus(void)
{
	unsigned short	id;

	gPicker.volumeCount = 0;
	for (id = 0; id < 7; id++)
		ScanDisk(id);
}

/*
 * Check whether a disk's driver adds volume v before the target. Drivers add
 * the startup partition first, then the others in the order of the partition
 * map (Technote 1189).
 */
static Boolean IsAddedBefore(BootVolume *v, BootVolume *target)
{
	if (v == target || v->scsiID != target->scsiID || target->isStartup)
		return false;
	return v->isStartup || v->partIndex < target->partIndex;
}

/*
 * Check whether a drive is the chosen partition. We compare the sizes, and
 * use the order to tell partitions of the same size apart. If the size
 * matches no partition, the driver doesn't report it and we only have the
 * order.
 */
static Boolean IsTargetDrive(DrvQElPtr drive)
{
	unsigned long	size;
	short			i;
	
	if (gSteered || drive->dQRefNum != gTargetRefNum)
		return false;
	size = drive->dQDrvSz;
	if (drive->qType == 1)
		size |= (unsigned long)drive->dQDrvSz2 << 16;
	if (size == gTargetSize)
		return gTargetSkip-- == 0;
	for (i = 0; i < gPicker.volumeCount; i++)
		if (-(33 + gPicker.volumes[i].scsiID) == gTargetRefNum
				&& gPicker.volumes[i].partSize == size)
			return false;
	return gDrivesSeen == gTargetIndex;
}

/*
 * Ask the driver for the PRAM record of a drive and make it the default.
 */
static void SetDefaultFromDriver(DrvQElPtr drive)
{
	StartupRec	rec;

	if (!GetDriverBootRecord(drive, &rec))
		return;
	SetDefaultStartup(&rec.rec);
	LogDefault("SetDefaultFromDriver", &rec);
}

/*
 * Handle a new drive. The _AddDrive patch (Glue.S) calls this once the drive
 * is in the queue. SteerTo calls it for the drives already there.
 */
void AddDriveHook(DrvQElPtr drive)
{
	Boolean		target;
	
	if (drive->dQRefNum == kSonyRefNum)
		return;
	target = IsTargetDrive(drive);
	LogStr("Drive ");
	LogDec(drive->dQDrive);
	LogStr(" refNum ");
	LogHex(drive->dQRefNum, 4);
	LogStr(" size ");
	LogHex(drive->dQDrvSz, 4);
	LogStr(target ? ": target\r" : "\r");
	
	if (target)
	{
		gSteered = true;
		if (!(gConfig.flags & kCfgNoDriveQ))
			MoveDrive(drive, NULL);
		if ((gConfig.flags & kCfgSetPRAM) && gOwnDisk.use43)
			SetDefaultFromDriver(drive);
	}
	if (drive->dQRefNum == gTargetRefNum)
		gDrivesSeen++;
	
	if (!(gConfig.flags & kCfgNoBootMask) && drive->dQDrive < 16)
	{
		if (target)
		{
			LMWord(kLMBootMask) |= 1 << drive->dQDrive;
			LMWord(kLMBootMask) &= ~gMaskLater;
		}
		else if (gSteered)
			LMWord(kLMBootMask) &= ~(1 << drive->dQDrive);
		else
			gMaskLater |= 1 << drive->dQDrive;
		LogStr("BootMask ");
		LogHex(LMWord(kLMBootMask), 4);
		LogStr("\r");
	}
	LogFlush();
}

/*
 * Steer the ROM to volume i of the menu. The patch uses the volume list, so
 * stage 2 stays in the system heap.
 */
static void SteerTo(short i)
{
	QHdrPtr		queue;
	DrvQElPtr	drive, next;
	BootVolume	*target, *v;
	
	target = &gPicker.volumes[i];
	gTargetRefNum = -(33 + target->scsiID);
	gTargetSize = target->partSize;
	gTargetIndex = 0;
	gTargetSkip = 0;
	for (v = gPicker.volumes; v < &gPicker.volumes[gPicker.volumeCount]; v++)
		if (IsAddedBefore(v, target))
		{
			gTargetIndex++;
			if (v->partSize == target->partSize)
				gTargetSkip++;
		}
	gDrivesSeen = 0;
	gSteered = false;
	gMaskLater = 0;
	
	LogStr("Steer to ID ");
	LogDec(target->scsiID);
	LogStr(" part ");
	LogDec(target->partIndex);
	LogStr(" refNum ");
	LogHex(gTargetRefNum, 4);
	LogStr(" BootMask ");
	LogHex(LMWord(kLMBootMask), 4);
	LogStr("\r");
	
	/* Handle the drives of the drivers that the ROM loaded before us */
	queue = (QHdrPtr)kLMDrvQHdr;
	for (drive = (DrvQElPtr)queue->qHead; drive != NULL; drive = next)
	{
		next = (DrvQElPtr)drive->qLink;		/* AddDriveHook can move this drive */
		AddDriveHook(drive);
	}
	
	gOldAddDrive = (ProcPtr)GetOSTrapAddress(_AddDrive);
	SetOSTrapAddress((UniversalProcPtr)AddDrivePatch, _AddDrive);
	LogStr("_AddDrive patched\r");
}

/*
 * Scan the SCSI bus and let the user choose. RunWithQD calls this. param
 * points to the choice.
 */
static void ScanAndChoose(long param)
{
	ScanBus();
	*(short *)param = ChooseVolume();
}

/*
 * Show the menu and steer the ROM to the choice. Return what must stay in
 * memory (kKeep...).
 */
long RunImmediateMenu(void)
{
	short	choice;

	/* The Mac Plus ROM hasn't drawn the desktop yet */
	if (*(short *)(LMLong(kLMROMBase) + 8) == kMacPlusROM)
		PaintDesktop();
	RunWithQD(ScanAndChoose, (long)&choice);
	if (choice < 0)
		return 0;
	SteerTo(choice);
	return kKeepShared | kKeepStage2;
}
