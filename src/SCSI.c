/* -*- tab-width: 4; c-basic-offset: 4 -*- vim: set ts=4 sw=4: */
/* SPDX-License-Identifier: GPL-2.0-or-later */

/*******************************************************************************
*
*	Read and write SCSI disk blocks.
*
*	We use SCSI Manager 4.3 when it's in ROM (Quadra 660AV and 840AV, Power
*	Macs) and the original SCSI Manager otherwise. The Macs up to the Quadra
*	800 can load 4.3 from the System file, but that happens too late for us.
*
*	See Inside Macintosh IV, "The SCSI Manager", and Inside Macintosh:
*	Devices, "SCSI Manager 4.3".
*
*******************************************************************************/

#include "Picker.h"
#include "SCSI.h"

#define kMaxDevices				64		/* More than a Mac can have, so that we always stop */
#define kSCSIHiBusIDOffset		68		/* Offset of scsiHiBusID in a bus inquiry */
#define kInquiryHeaderSize		5		/* INQUIRY data up to (and including) the count field */

static union
{
	SCSIExecIOPB	pb;
	char			bytes[512];

} gPB;

static unsigned short	gPBSize;
static char				gSense[32];
static Boolean			gUse43;			/* Use SCSI Manager 4.3 */
static unsigned char	gBus;			/* Bus of our disk, for SCSI Manager 4.3 */
static unsigned char	gLastBus;		/* Highest bus number */

/*
 * Use SCSI Manager 4.3 if _SCSIAtomic exists and knows our bus.
 */
void InitSCSI(short bus)
{
	SCSIExecIOPB	*pb;
	OSErr			err;

	gUse43 = false;
	gBus = bus;
	gLastBus = 0;
	if (GetOSTrapAddress(_SCSIAtomic) == GetToolTrapAddress(_UnimplementedTrap))
		return;

	pb = &gPB.pb;
	ClearBytes(pb, sizeof(gPB));
	pb->scsiPBLength = kBusInquiryPBSize;
	pb->scsiFunctionCode = kSCSIBusInquiry;
	pb->scsiResult = kSCSIRequestInProgress;
	pb->scsiDevice.bus = gBus;
	err = SCSIAction(pb);
	if (err == noErr)
		err = pb->scsiResult;
	if (err != noErr)
		return;

	/* Get scsiIOpbSize, the size of this SIM's SCSIExecIO parameter blocks */
	gPBSize = Get16((unsigned char *)pb + 44);
	if (gPBSize < sizeof(SCSIExecIOPB) || gPBSize > sizeof(gPB))
		return;
	gLastBus = gPB.bytes[kSCSIHiBusIDOffset];
	gUse43 = true;
}

Boolean SCSIUses43(void)
{
	return gUse43;
}

Boolean SCSIHasManyBuses(void)
{
	return gLastBus != 0;
}

static OSErr SendCommand43(short bus, short id, Ptr cdb, short cdbLength, Ptr data, unsigned long length, Boolean write)
{
	SCSIExecIOPB	*pb;
	OSErr			err;

	pb = &gPB.pb;
	ClearBytes(pb, gPBSize);
	pb->scsiPBLength = gPBSize;
	pb->scsiFunctionCode = kSCSIExecIO;
	pb->scsiResult = kSCSIRequestInProgress;
	pb->scsiDevice.bus = bus;
	pb->scsiDevice.targetID = id;
	if (length == 0)
		pb->scsiFlags = kSCSIDirectionNone;
	else if (write)
		pb->scsiFlags = kSCSIDirectionOut;
	else
		pb->scsiFlags = kSCSIDirectionIn;
	pb->scsiFlags |= kSCSISIMQNoFreeze;
	pb->scsiDataPtr = data;
	pb->scsiDataLength = length;
	pb->scsiSensePtr = gSense;
	pb->scsiSenseLength = sizeof(gSense);
	pb->scsiCDBLength = cdbLength;
	BlockMove(cdb, pb->scsiCDB, cdbLength);
	pb->scsiTimeout = 5000;				/* ms */
	pb->scsiTransferType = kSCSITransferPolled;

	err = SCSIAction(pb);
	if (err == noErr)
		err = pb->scsiResult;
	return err;
}

static OSErr SendCommandOld(short id, Ptr cdb, short cdbLength, Ptr data, unsigned long length, Boolean write)
{
	SCSIInstr	tib[2];
	short		stat, message;
	OSErr		err, err2;

	err = SCSIGet();
	if (err != noErr)
		return err;
	err = SCSISelect(id);
	if (err != noErr)
		return err;						/* Nothing at that ID */

	err = SCSICmd(cdb, cdbLength);
	if (err == noErr && length != 0)
	{
		tib[0].scOpcode = scInc;
		tib[0].scParam1 = (long)data;
		tib[0].scParam2 = length;
		tib[1].scOpcode = scStop;
		tib[1].scParam1 = 0;
		tib[1].scParam2 = 0;
		if (write)
			err = SCSIWrite((Ptr)tib);
		else
			err = SCSIRead((Ptr)tib);
	}

	stat = message = 0;
	err2 = SCSIComplete(&stat, &message, kCompleteWait);
	if (err == noErr)
		err = err2;
	if (err == noErr && (stat & 0x1E) != 0)
		err = ioErr;					/* Check condition, busy... */
	return err;
}

static OSErr SendCommand(short bus, short id, Ptr cdb, short cdbLength, Ptr data, unsigned long length, Boolean write)
{
	if (gUse43)
		return SendCommand43(bus, id, cdb, cdbLength, data, length, write);
	else
		return SendCommandOld(id, cdb, cdbLength, data, length, write);
}

#if kHasDeferredMenu

/*
 * Ask SCSI Manager 4.3 which disk a driver controls. On a Mac with two buses,
 * the refNum doesn't tell the bus, and sometimes not even the ID. Return
 * false if the driver has no disk, or without SCSI Manager 4.3.
 */
Boolean SCSIFindDevice(short refNum, DeviceIdent *device)
{
	SCSIDriverPB	pb;
	short			i;

	if (!gUse43)
		return false;
	ClearBytes(&pb, sizeof(pb));
	pb.scsiNextDevice.bus = 0xFF;			/* Start with the first device */
	for (i = 0; i < kMaxDevices; i++)
	{
		pb.scsiPBLength = sizeof(pb);
		pb.scsiFunctionCode = kSCSILookupRefNumXref;
		pb.scsiDevice = pb.scsiNextDevice;
		if (SCSIAction(&pb) != noErr || pb.scsiResult != noErr)
			return false;
		if (pb.scsiDevice.bus != 0xFF && pb.scsiDriver == refNum)
		{
			*device = pb.scsiDevice;
			return true;
		}
		if (pb.scsiNextDevice.bus == 0xFF)
			return false;
	}
	return false;
}

#endif

/*
 * Send an INQUIRY command. The original SCSI Manager ignores the bus.
 *
 * Old disks can have less than "count" bytes to send, and the Mac Plus
 * SCSIRead waits forever for the missing ones. Read the first 5 bytes, which
 * all disks have, in order to know how many to ask for, then read the
 * whole thing.
 */
OSErr SCSIInquiry(short bus, short id, Ptr buffer, short count)
{
	char	cdb[6];
	short	length;
	OSErr	err;

	/* We don't support reading less than 5 bytes */
	if (count < kInquiryHeaderSize)
		return -1;
	ClearBytes(cdb, sizeof(cdb));
	cdb[0] = 0x12;
	cdb[4] = kInquiryHeaderSize;
	err = SendCommand(bus, id, cdb, 6, buffer, kInquiryHeaderSize, false);
	if (err != noErr || count == kInquiryHeaderSize)
		return err;

	/* Byte 4 is the number of bytes that follow it */
	length = kInquiryHeaderSize + (unsigned char)buffer[4];
	if (count > length)
		count = length;
	cdb[4] = count;
	return SendCommand(bus, id, cdb, 6, buffer, count, false);
}

static OSErr TransferBlock(short id, unsigned long block, Ptr buffer, Boolean write)
{
	char	cdb[10];
	OSErr	err;
	short	tries;

	MakeCDB(cdb, block, write);
	/* The first try fails if the disk reports a unit attention */
	for (tries = 0; tries < 3; tries++)
	{
		err = SendCommand(gBus, id, cdb, cdb[0] < 0x20 ? 6 : 10, buffer, 512, write);
		if (err != ioErr && err != kSCSINonZeroStatus)
			break;
	}
	return err;
}

#if kBuildImmediateMode

OSErr SCSIReadBlock(short id, unsigned long block, Ptr buffer)
{
	return TransferBlock(id, block, buffer, false);
}

#endif

OSErr SCSIWriteBlock(short id, unsigned long block, Ptr buffer)
{
	return TransferBlock(id, block, buffer, true);
}
