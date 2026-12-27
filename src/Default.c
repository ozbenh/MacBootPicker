/* -*- tab-width: 4; c-basic-offset: 4 -*- vim: set ts=4 sw=4: */
/* SPDX-License-Identifier: GPL-2.0-or-later */

/*******************************************************************************
*
*	Routines to manage the default startup device.
*
*	Depending on the ROM version this is handled via a number of different
*	mechanisms.
*
*	The PRAM on the Mac SE and later (Inside Macintosh V, "The Start
*	Manager") stores a driver refNum and a word that *some* ROMs use
*	as a drive number (unless it's -1). So far the ROMs I've identified
*	that support the drive number are the SE, Classic, Portable and
*	PowerBook 100. The refnum basically gives the SCSI ID (or floppy
*	drive, HD20 slot, ATA primary/secondary). The drive may give the
*	partition.
*
*	Otherwise, the choice of partition is driven by the driver itself,
*	usually via a flag in the partition map. The driver then makes that
*	drive appear first in the drive queue (Technote 1189, "A Partition of
*	Your Imagination"). In that case, the driver *may* support the
*	kStartupPartition control to set it.
*
*	With SCSI Manager 4.3 in ROM (secondary entry) the driver indicates
*	its default via Driver Gestalt 'boot' (Technote 1189, "Startup
*	Disk").
*
*******************************************************************************/

#include "Picker.h"

#define kDriverGestaltCode	43
#define kdgBoot				'boot'
#define kStartupPartition	44			/* Control sets it, Status checks it */

void LogDefault(const char *action, StartupRec *rec)
{
	LogStr(action);
	LogStr(": ");
	LogHex(rec->value, 8);
	LogStr("\r");
}

/*
 * Ask the driver for the PRAM record of a drive (Driver Gestalt 'boot'). It
 * returns the record in csParam[2-3].
 */
Boolean GetDriverBootRecord(DrvQElPtr drive, StartupRec *rec)
{
	CntrlParam	pb;
	OSErr		err;

	ClearBytes(&pb, sizeof(pb));
	pb.ioCRefNum = drive->dQRefNum;
	pb.ioVRefNum = drive->dQDrive;
	pb.csCode = kDriverGestaltCode;
	*(OSType *)&pb.csParam[0] = kdgBoot;
	err = PBStatusSync((ParmBlkPtr)&pb);
	if (err != noErr)
		return false;
	rec->value = *(long *)&pb.csParam[2];
	return true;
}

/*
 * Get the refNum of a volume's driver. In ImmediateMode there is no drive yet,
 * so derive it from the SCSI ID.
 */
static short GetVolumeRefNum(BootVolume *v)
{
	if (InMode(kImmediateMode))
		return -(33 + v->scsiID);
	return v->drive->dQRefNum;
}

/*
 * Build the PRAM record that makes a volume the default. Return false if
 * there is none.
 */
static Boolean GetVolumeRecord(BootVolume *v, StartupRec *rec)
{
	if (gOwnDisk.use43 && !InMode(kImmediateMode) && GetDriverBootRecord(v->drive, rec))
		return true;
	if (v->scsiID < 0)
		return false;					/* We only support SCSI refNums */
	rec->drive.driveNum = InMode(kImmediateMode) ? -1 : v->drive->dQDrive;
	rec->drive.refNum = GetVolumeRefNum(v);
	return true;
}

/*
 * Ask the driver whether a drive is its startup partition. Return an error if
 * the driver doesn't support the call.
 */
static OSErr GetStartupStatus(DrvQElPtr drive, Boolean *isStartup)
{
	CntrlParam	pb;
	OSErr		err;

	ClearBytes(&pb, sizeof(pb));
	pb.ioCRefNum = drive->dQRefNum;
	pb.ioVRefNum = drive->dQDrive;
	pb.csCode = kStartupPartition;
	err = PBStatusSync((ParmBlkPtr)&pb);
	*isStartup = pb.csParam[0] == 1;
	return err;
}

/*
 * Locate the default device if possible. This sets gPicker.defaultIndex.
 */
void FindDefault(void)
{
	StartupRec		current, rec;
	unsigned short	i;
	Boolean			isStartup;
	BootVolume		*v;

	gPicker.defaultIndex = -1;
	gPicker.canSetDefault = GetOSTrapAddress(_GetDefaultStartup)
								!= GetToolTrapAddress(_UnimplementedTrap);
	/* Probably a MacPlus */
	if (!gPicker.canSetDefault)
		return;
	GetDefaultStartup(&current.rec);
	LogDefault("GetDefault", &current);
	if (gOwnDisk.use43 || (!InMode(kImmediateMode) && LMByte(kLMCPUFlag) == 0 && current.drive.driveNum != -1))
	{
		/* Find the volume with this record */
		for (i = 0; i < gPicker.volumeCount; i++)
		{
			v = &gPicker.volumes[i];
			if (v->enabled && GetVolumeRecord(v, &rec) && rec.value == current.value)
			{
				gPicker.defaultIndex = i;
				return;
			}
		}
		/* ROMs with SCSI Manager 4.3 only use the refNum if the driver doesn't
		 * support Driver Gestalt. The Quadra AVs always do that.
		 */
		if (!gOwnDisk.use43)
			return;
	}
	/* Find the disk's startup partition, or else its first volume. Some drivers
	 * can set it but not report it, so also accept the one that MakeDefault set.
	 */
	for (i = 0; i < gPicker.volumeCount; i++)
	{
		v = &gPicker.volumes[i];
		if (!v->enabled || GetVolumeRefNum(v) != current.drive.refNum)
			continue;
		if (gPicker.defaultIndex < 0)
			gPicker.defaultIndex = i;
		if (!InMode(kImmediateMode) && (v->drive == gPicker.startupDrive
				|| (GetStartupStatus(v->drive, &isStartup) == noErr && isStartup)))
		{
			gPicker.defaultIndex = i;
			return;
		}
	}
}

/*
 * Check whether volume i can become the default.
 */
Boolean CanBeDefault(short i)
{
	StartupRec	rec;

	return gPicker.canSetDefault && i >= 0 && GetVolumeRecord(&gPicker.volumes[i], &rec);
}

/*
 * Ask the driver to make a drive its startup partition. The driver stores
 * this in the partition map. Return true if it worked.
 *
 * A driver can support this without the Status call (FormatterFive does), so
 * we only use Status as an extra check.
 */
static Boolean SetStartupPartition(DrvQElPtr drive)
{
	CntrlParam	pb;
	OSErr		err;
	Boolean		isStartup;

	if (GetStartupStatus(drive, &isStartup) == noErr && isStartup)
		return true;
	ClearBytes(&pb, sizeof(pb));
	pb.ioCRefNum = drive->dQRefNum;
	pb.ioVRefNum = drive->dQDrive;
	pb.csCode = kStartupPartition;
	err = PBControlSync((ParmBlkPtr)&pb);
	LogStr("Startup partition: ");
	LogHex(err, 4);
	LogStr("\r");
	if (err != noErr)
		return false;
	return GetStartupStatus(drive, &isStartup) != noErr || isStartup;
}

/*
 * Make volume i the default for the next boots.
 *
 * If the driver doesn't let us choose the partition and the ROM only looks at
 * the refNum, the disk's first volume boots instead. FindDefault then puts
 * the dot on that one.
 */
void MakeDefault(short i)
{
	StartupRec	rec;
	Boolean		isStartup;
	BootVolume	*v;

	v = &gPicker.volumes[i];
	if (!CanBeDefault(i) || !GetVolumeRecord(v, &rec))
	{
		LogStr("Can't be the default\r");
		return;
	}
	isStartup = !InMode(kImmediateMode) && SetStartupPartition(v->drive);
	if (isStartup && rec.drive.refNum == GetVolumeRefNum(v))
		rec.drive.driveNum = -1;			/* This record isn't from Driver Gestalt */
	SetDefaultStartup(&rec.rec);
	LogDefault("MakeDefault", &rec);
	if (isStartup)
		gPicker.startupDrive = v->drive;
	FindDefault();
}
