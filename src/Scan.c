/* -*- tab-width: 4; c-basic-offset: 4 -*- vim: set ts=4 sw=4: */
/* SPDX-License-Identifier: GPL-2.0-or-later */

/*******************************************************************************
*
*	Find the volumes that the ROM can boot.
*
*	In ReadHookMode and FakeDriveMode, ScanDrives lists the drives in the
*	drive queue, and reads them via their drivers. In ImmediateMode, ScanBus
*	(Immediate.c) reads the SCSI disks instead.
*
*******************************************************************************/

#include "Picker.h"
#include "SCSI.h"
#include "artwork.h"

#define kMFSSig				0xD2D7		/* MFS, for 400K floppies */

/*
 * Check whether this is a Power Mac. All their ROMs have _Gestalt. SCSI
 * Manager 4.3 in ROM doesn't tell, as the Quadra AVs have it too.
 */
static Boolean HasPowerPC(void)
{
	return GetOSTrapAddress(_Gestalt) != GetToolTrapAddress(_UnimplementedTrap)
			&& GestaltTrap(gestaltSysArchitecture) == gestaltPowerPC;
}

/*
 * Check whether the ROM can boot a volume. Only Power Macs can boot HFS+, from
 * its HFS wrapper.
 */
Boolean CanBootVolume(BootVolume *v)
{
	return v->hasBootBlocks && (v->kind == kVolHFS || (v->kind == kVolHFSPlus && HasPowerPC()));
}

void LogVolume(BootVolume *v)
{
	LogStr("  part ");
	LogDec(v->partIndex);
	LogStr(" size ");
	LogHex(v->partSize, 8);
	LogStr(v->kind == kVolHFS ? " HFS " : v->kind == kVolHFSPlus ? " HFS+ " : " ? ");
	LogPStr(v->name);
	LogStr(v->hasBootBlocks ? " boot" : " noboot");
	LogStr(v->enabled ? "\r" : " (disabled)\r");
}

#if kHasDeferredMenu

/*
 * The 4 flag bytes before a drive queue element (IM II-215). .Sony maintains
 * them, and most other drivers do too.
 */
#define DriveFlags(drive)		((signed char *)(drive) - 4)
#define kFlagInPlace		1	/* 0: no disk, 1 or 2: has a disk, -4 to -1: just ejected it */
#define kFlagInstalled		2	/* 1: connected, 0: unknown, -1: not connected */

#define kSCSICDROM			5		/* Device type that INQUIRY returns */
#define kDrvrName			18		/* Offset of the name in a driver (IM II-187) */

/*
 * A drive is slow when a read takes this long to fail. Only Rescan reads it
 * again. For example, an HD20 that isn't ready takes about 19 seconds.
 */
#define kSlowTicks			20

/*
 * Ignore our fake drive, and the floppy drives that aren't connected.
 */
static Boolean ShouldWatchDrive(DrvQElPtr drive)
{
#if kBuildFakeDriveMode
	if (gShared->fake != NULL && drive == &gShared->fake->el)
		return false;
#endif
	if (drive->dQRefNum == kSonyRefNum && DriveFlags(drive)[kFlagInstalled] <= 0)
		return false;
	return true;
}

/*
 * Read a 512-byte block via the drive's driver. A 1024-byte read would look
 * like the ROM's boot read to a _Read hook.
 */
static OSErr ReadDrive(DrvQElPtr drive, unsigned long block, Ptr buffer)
{
	IOParam		pb;

	ClearBytes(&pb, sizeof(pb));
	pb.ioRefNum = drive->dQRefNum;
	pb.ioVRefNum = drive->dQDrive;
	pb.ioBuffer = buffer;
	pb.ioReqCount = 512;
	pb.ioPosMode = fsFromStart;
	pb.ioPosOffset = block << 9;
	return PBReadSync((ParmBlkPtr)&pb);
}

/*
 * Restore the disk in place flag after a read. We only touch .Sony's drives,
 * as other drivers can use this byte for something else.
 */
static void RestoreDiskInPlace(DrvQElPtr drive, signed char inPlace)
{
	if (drive->dQRefNum == kSonyRefNum || drive->dQRefNum == kHD20RefNum)
		DriveFlags(drive)[kFlagInPlace] = inPlace;
}

/*
 * Check the name of the driver that uses refNum. The HD20's refNum leads to
 * .Sony on the Mac Plus, SE and Classic, but any other driver could use it.
 */
static Boolean IsDriverNamed(short refNum, ConstStr255Param name)
{
	DCtlHandle	dce;
	Ptr			driver;

	if (-refNum - 1 >= LMWord(kLMUnitNtryCnt))
		return false;
	dce = ((DCtlHandle *)LMLong(kLMUTableBase))[-refNum - 1];
	if (dce == NULL || *dce == NULL)
		return false;
	driver = (Ptr)(*dce)->dCtlDriver;
	if ((*dce)->dCtlFlags & dRAMBased)
		driver = driver != NULL ? *(Handle)driver : NULL;
	if (driver == NULL)
		return false;
	return EqualBytes(driver + kDrvrName, name, name[0] + 1);
}

/*
 * Read the volume header (HFS or MFS) and the boot blocks of a drive, and add
 * it to the list. Return false if we can't read it, usually because it's
 * empty.
 *
 * We must preserve the disk in place flag. .Sony sets it when it reads a new
 * disk and then stops posting the disk-inserted event, so the Finder would
 * never mount that disk.
 */
static Boolean AddDriveVolume(DrvQElPtr drive)
{
	unsigned char	*b;
	BootVolume		*v;
	unsigned short	i, sig;
	signed char		inPlace;
	DeviceIdent		device;
	OSErr			err;

	if (gPicker.volumeCount >= kMaxVolumes)
		return true;
	v = &gPicker.volumes[gPicker.volumeCount];
	ClearBytes(v, sizeof(BootVolume));
	v->drive = drive;
	v->scsiID = -1;
	v->labelID = -1;
	if (drive->dQRefNum <= -33 && drive->dQRefNum >= -40)
		v->scsiID = -33 - drive->dQRefNum;
	v->partSize = drive->dQDrvSz;
	if (drive->qType == 1)
		v->partSize |= (unsigned long)drive->dQDrvSz2 << 16;
	v->kind = kVolOther;
	v->icon = kIconDisk;

	LogStr("Drive ");
	LogDec(drive->dQDrive);
	LogStr(" refNum ");
	LogHex(drive->dQRefNum, 4);
	LogStr(" flags ");
	LogHex(*(long *)DriveFlags(drive), 8);

	b = (unsigned char *)gPicker.blockBuf;
	inPlace = DriveFlags(drive)[kFlagInPlace];
	err = ReadDrive(drive, 2, (Ptr)b);
	if (err != noErr)
	{
		RestoreDiskInPlace(drive, inPlace);
		LogStr(": error ");
		LogHex(err, 4);
		LogStr("\r");
		return false;
	}
	sig = Get16(b);
	if (sig == kHFSSig || sig == kMFSSig)
	{
		v->kind = (sig == kHFSSig && Get16(b + 124) == kHFSPlusSig) ? kVolHFSPlus : kVolHFS;
		BlockMove(b + 36, v->name, b[36] < 27 ? b[36] + 1 : 28);
		if (v->name[0] > 27)
			v->name[0] = 27;
	}
	if (ReadDrive(drive, 0, (Ptr)b) == noErr)
		v->hasBootBlocks = Get16(b) == kBootBlocksSig;
	RestoreDiskInPlace(drive, inPlace);
	v->enabled = CanBootVolume(v);

	/* Count the drives of the same driver, and copy what we know of the disk */
	for (i = 0; i < gPicker.volumeCount; i++)
		if (gPicker.volumes[i].drive->dQRefNum == drive->dQRefNum)
		{
			v->partIndex++;
			BlockMove(gPicker.volumes[i].product, v->product, 16);
			v->icon = gPicker.volumes[i].icon;
			v->labelID = gPicker.volumes[i].labelID;
			v->labelBus = gPicker.volumes[i].labelBus;
		}
	if (v->partIndex == 0)
		BlockMove("                ", v->product, 16);
	ClearBytes(&device, sizeof(device));
	device.bus = gOwnDisk.bus;
	device.targetID = v->scsiID;
	if (v->partIndex == 0 && (SCSIFindDevice(drive->dQRefNum, &device) || v->scsiID >= 0))
	{
		/* Ignore errors, as in ScanDisk: old disks can send a short answer */
		ClearBytes(b, 36);
		LogStr(" bus ");
		LogDec(device.bus);
		LogStr(" ID ");
		LogDec(device.targetID);
		v->labelID = device.targetID;
		v->labelBus = device.bus;
		SCSIInquiry(device.bus, device.targetID, (Ptr)b, 36);
		BlockMove(b + 16, v->product, 16);
		if ((b[0] & 0x1F) == kSCSICDROM)
			v->icon = kIconCDROM;
	}
	else if (drive->dQRefNum == kSonyRefNum)
		v->icon = kIconFloppy;
	else if (drive->dQRefNum == kHD20RefNum && IsDriverNamed(kHD20RefNum, "\p.Sony"))
		v->icon = kIconHD20;

	gPicker.volumeCount++;
	LogStr(":");
	LogVolume(v);
	return true;
}

/*
 * List the volumes of the drives in the queue, in the order the ROM tries
 * them. We leave empty drives out of the list, but CheckDrivesChanged watches
 * them.
 *
 * We don't read a drive that was slow to fail last time, unless
 * readSlowDrives is set or its driver reports a change.
 */
void ScanDrives(Boolean readSlowDrives)
{
	DrvQElPtr		drive;
	WatchedDrive	*w, last[kMaxDrives];
	unsigned long	start;
	short			i, lastCount;

	lastCount = readSlowDrives ? 0 : gPicker.watchCount;
	for (i = 0; i < lastCount; i++)
		last[i] = gPicker.watch[i];

	gPicker.volumeCount = 0;
	gPicker.watchCount = 0;
	for (drive = (DrvQElPtr)((QHdrPtr)kLMDrvQHdr)->qHead; drive != NULL; drive = (DrvQElPtr)drive->qLink)
	{
		if (!ShouldWatchDrive(drive) || gPicker.watchCount >= kMaxDrives)
			continue;
		w = &gPicker.watch[gPicker.watchCount++];
		for (i = 0; i < lastCount; i++)
			if (last[i].drive == drive && last[i].slow
					&& last[i].inPlace == DriveFlags(drive)[kFlagInPlace])
				break;
		if (i < lastCount)
		{
			*w = last[i];
			continue;
		}
		w->drive = drive;
		start = TickCount();
		w->hasDisk = AddDriveVolume(drive);
		w->slow = !w->hasDisk && TickCount() - start >= kSlowTicks;
		w->inPlace = DriveFlags(drive)[kFlagInPlace];
	}
}

/*
 * Check whether a disk or a drive came or went since the last scan. The menu
 * calls this about every half second.
 *
 * .Sony only reports a new floppy once PostEvent accepts its event, and
 * RunMenu refuses these events to keep them for the System. So we try to read
 * the empty drives instead. Most fail at once. We stop trying those that are
 * slow to fail (kSlowTicks).
 */
Boolean CheckDrivesChanged(void)
{
	DrvQElPtr		drive;
	WatchedDrive	*w;
	unsigned short	n;
	signed char		inPlace;
	unsigned long	start;
	OSErr			err;

	n = 0;
	for (drive = (DrvQElPtr)((QHdrPtr)kLMDrvQHdr)->qHead; drive != NULL && n < kMaxDrives;
			drive = (DrvQElPtr)drive->qLink)
		if (ShouldWatchDrive(drive))
		{
			if (n >= gPicker.watchCount || gPicker.watch[n].drive != drive)
				return true;
			n++;
		}
	if (n != gPicker.watchCount)
		return true;

	for (n = 0; n < gPicker.watchCount; n++)
	{
		w = &gPicker.watch[n];
		if (DriveFlags(w->drive)[kFlagInPlace] != w->inPlace)
			return true;
		if (!w->hasDisk && !w->slow)
		{
			inPlace = DriveFlags(w->drive)[kFlagInPlace];
			start = TickCount();
			err = ReadDrive(w->drive, 0, gPicker.blockBuf);
			/* Do this even if the read fails: the Finder can then offer to
			 * initialize the disk
			 */
			RestoreDiskInPlace(w->drive, inPlace);
			if (err == noErr)
				return true;
			w->slow = TickCount() - start >= kSlowTicks;
		}
	}
	return false;
}

#endif
