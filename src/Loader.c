/* -*- tab-width: 4; c-basic-offset: 4 -*- vim: set ts=4 sw=4: */
/* SPDX-License-Identifier: GPL-2.0-or-later */

/*******************************************************************************
*
*	Stage 1.
*
*	The ROM loads this and calls it via Header1.S. The "hook" stubs (patches)
*	are here as we may not be able to remove them completely if something else
*	patches over us. Header1.S frees everything else once the hooks are gone,
*	or right away if we don't arm any.
*
*	The loader returns at once unless the user holds Option or B, or a test
*	flag is set. Otherwise it grows the system heap, allocates the state block
*	(PickerShared), reads stage 2 into the heap and calls StartPicker
*	(Picker.c). Both stay when the picker arms a hook, until the ROM boots, or
*	steers the ROM.
*
*	Stage 2 is a separate binary. Each stage starts with a header that tells
*	the other one where to find what it needs (Stage1Header and Stage2Header).
*
*	Stage 1 has its own SCSI block reads and writes, to load stage 2. They use
*	SCSI Manager 4.3 when the ROM calls the secondary entry, the original SCSI
*	Manager otherwise.
*
*	The system heap depends on the machine when the ROM loads drivers:
*	*	On the Mac Plus, SE and Classic it doesn't grow by itself. We call
*		SetApplBase, as Apple's HD SC drivers do. It never shrinks the
*		heap, so drivers that load after us can call it too.
*	*	The Mac II and later have a single zone that grows by itself, but only
*		until a driver calls SetApplBase. We grow it before that happens.
*
*******************************************************************************/

#include "Picker.h"
#include "SCSI.h"

#define kOptionKey		0x3A		/* Key codes */
#define kBKey			0x0B
#define kKeyboardTicks	30			/* How long to wait for the keyboard to report */
#define kWaitSpinLimit	4000000L	/* Give up after a few seconds on any CPU */
#define kSysHeapFree	(32 * 1024L)	/* System heap to leave free for the boot */
#define kZoneTrailer	12			/* Size of the block that ends a 24-bit zone */
#define kReadTries		3
#define kSCSIIOpbSizeOffset	44		/* Offset of scsiIOpbSize in a bus inquiry */

typedef long (*StartProc)(long entry, long regD5, OwnDisk *disk, Stage1Header *stage1, PickerShared *shared);

typedef union PBBuffer
{
	SCSIExecIOPB	pb;
	char			bytes[512];		/* Some SIMs need more than 176 */

} PBBuffer;

OwnDisk			gOwnDisk;

/* mkpicker.py finds this through the header and sets the rest */
PickerConfig	gConfig = { .magic = 'BPCF', .builtModes = kBuildModes };

/*
 * Check a key in the KeyMap low memory global.
 */
#define IsKeyDown(key)	((LMByte(kLMKeyMap + ((key) >> 3)) & (1 << ((key) & 7))) != 0)

/*
 * Check for Option, or B because some alternative ROMs already use Option.
 */
static Boolean IsMenuKeyDown(void)
{
	return IsKeyDown(kOptionKey) || IsKeyDown(kBKey);
}

/*
 * Check whether the user wants the menu. We don't use the mouse button because
 * the ROM ejects floppies when it's down at startup.
 */
static Boolean WantMenu(Boolean waitKeyboard)
{
	long	start, spin;

	if (gConfig.flags & (kCfgAlwaysShow | kCfgAutoChoose))
		return true;
	if (waitKeyboard)
	{
		/* We were run with interrupts off (MacPlus), wait a bit after enabling
		 * them for the keyboard to get a chance to tell us about the keys
		 */
		start = LMLong(kLMTicks);
		for (spin = 0; spin < kWaitSpinLimit; spin++)
			if (LMLong(kLMTicks) - start >= kKeyboardTicks || IsMenuKeyDown())
				break;
	}
	return IsMenuKeyDown();
}

/*
 * Make room for "wanted" bytes in the system heap, if the stack leaves enough
 * space.
 */
static void GrowSysHeap(long wanted, long stack)
{
	THz		zone, saveZone;
	Ptr		newLim;
	long	grow;

	zone = (THz)LMLong(kLMSysZone);
	if (zone->zcbFree >= wanted)
		return;
	grow = (wanted - zone->zcbFree + 1023) & ~1023L;
	newLim = zone->bkLim + grow;
	if ((long)newLim + kZoneTrailer > stack - kStackMargin)
		return;

	/* If the application and system heap are different the application heap
	 * exists and we need to move it
	 */
	if (LMLong(kLMApplZone) != (long)zone)
	{
		/* SetApplBase switches to the new application zone: switch back */
		saveZone = (THz)LMLong(kLMTheZone);
		SetApplBase(newLim + kZoneTrailer);
		LMLong(kLMTheZone) = (long)saveZone;
	}
	else
	{
		/* The application heap doesn't exist, the system heap grows by
		 * itself. We force-grow it nonetheless because some old SCSI
		 * drivers call SetApplBase which prevents further grows, this
		 * has been observed to prevent subsequent loading of drivers
		 * from disks as the System heap gets full.
		 */
		ReserveMemSys(wanted);
	}
}

/*
 * Read or write a block with the original SCSI Manager.
 */
static OSErr TransferBlockOld(long block, Ptr buffer, Boolean write)
{
	SCSIInstr	tib[2];
	char		cdb[10];
	short		stat, message, tries;
	OSErr		err, err2;

	MakeCDB(cdb, block, write);
	tib[0].scOpcode = scInc;
	tib[0].scParam1 = (long)buffer;
	tib[0].scParam2 = 512;
	tib[1].scOpcode = scStop;
	tib[1].scParam1 = 0;
	tib[1].scParam2 = 0;

	/* The first try fails if the disk reports a unit attention */
	for (tries = 0; tries < kReadTries; tries++)
	{
		err = SCSIGet();
		if (err == noErr)
			err = SCSISelect(gOwnDisk.id);
		if (err != noErr)
			return err;
		err = SCSICmd(cdb, cdb[0] < 0x20 ? 6 : 10);
		if (err == noErr)
			err = write ? SCSIWrite((Ptr)tib) : SCSIRead((Ptr)tib);
		stat = message = 0;
		err2 = SCSIComplete(&stat, &message, kCompleteWait);
		if (err == noErr)
			err = err2;
		if (err == noErr && (stat & 0x1E) != 0)
			err = ioErr;					/* Check condition, busy... */
		if (err == noErr)
			break;
	}
	return err;
}

/*
 * Read or write a block with SCSI Manager 4.3.
 */
static OSErr TransferBlock43(PBBuffer *pb, short pbSize, long block, Ptr buffer, Boolean write)
{
	char	cdb[10];
	short	tries;
	OSErr	err;

	MakeCDB(cdb, block, write);
	err = noErr;
	for (tries = 0; tries < kReadTries; tries++)
	{
		ClearBytes(pb, pbSize);
		pb->pb.scsiPBLength = pbSize;
		pb->pb.scsiFunctionCode = kSCSIExecIO;
		pb->pb.scsiResult = kSCSIRequestInProgress;
		pb->pb.scsiDevice.bus = gOwnDisk.bus;
		pb->pb.scsiDevice.targetID = gOwnDisk.id;
		pb->pb.scsiFlags = (write ? kSCSIDirectionOut : kSCSIDirectionIn) | kSCSISIMQNoFreeze;
		pb->pb.scsiDataPtr = buffer;
		pb->pb.scsiDataLength = 512;
		pb->pb.scsiCDBLength = cdb[0] < 0x20 ? 6 : 10;
		BlockMove(cdb, pb->pb.scsiCDB, pb->pb.scsiCDBLength);
		pb->pb.scsiTimeout = 5000;			/* ms */
		pb->pb.scsiTransferType = kSCSITransferPolled;
		err = SCSIAction(&pb->pb);
		if (err == noErr)
			err = pb->pb.scsiResult;
		if (err == noErr)
			break;
	}
	return err;
}

/*
 * Read or write "count" blocks of our own disk.
 */
OSErr DiskTransfer(long block, short count, Ptr buffer, Boolean write)
{
	PBBuffer	pb;
	short		pbSize, i;
	OSErr		err;

	pbSize = 0;
	if (gOwnDisk.use43)
	{
		/* Ask for the size of this SIM's parameter blocks */
		ClearBytes(&pb, sizeof(pb));
		pb.pb.scsiPBLength = kBusInquiryPBSize;
		pb.pb.scsiFunctionCode = kSCSIBusInquiry;
		pb.pb.scsiResult = kSCSIRequestInProgress;
		pb.pb.scsiDevice.bus = gOwnDisk.bus;
		err = SCSIAction(&pb.pb);
		if (err == noErr)
			err = pb.pb.scsiResult;
		if (err != noErr)
			return err;
		pbSize = *(unsigned short *)(pb.bytes + kSCSIIOpbSizeOffset);
		if (pbSize < sizeof(SCSIExecIOPB) || pbSize > sizeof(pb))
			return paramErr;
	}

	for (i = 0; i < count; i++)
	{
		if (gOwnDisk.use43)
			err = TransferBlock43(&pb, pbSize, block + i, buffer + ((long)i << 9), write);
		else
			err = TransferBlockOld(block + i, buffer + ((long)i << 9), write);
		if (err != noErr)
			return err;
	}
	return noErr;
}

/*
 * We want the menu, load Stage 2
 */
static long LoadStage2(long entry, long regD5, Ptr partEntry, long sbData)
{
	long			size, keep;
	Ptr				stage2;
	PickerShared	*shared;
	Stage2Header	*header;
	StartProc		start;

	/* Decode arguments based on how we got called */
	gOwnDisk.use43 = (entry == 1);
	if (gOwnDisk.use43)
	{
		gOwnDisk.bus = (regD5 >> 16) & 0xFF;		/* DeviceIdent */
		gOwnDisk.id = (regD5 >> 8) & 0xFF;
	}
	else
	{
		gOwnDisk.bus = 0;
		gOwnDisk.id = regD5 & 7;
	}

	/* If the system heap is too small, grow it before loading stage 2 */
	size = (long)gConfig.stage2Blocks << 9;
	GrowSysHeap(size + sizeof(PickerShared) + kSysHeapFree, (long)&size);

	/* Allocate the shared block and the space for stage 2 */
	shared = (PickerShared *)NewPtrSys(sizeof(PickerShared));
	stage2 = NewPtrSys(size);
	keep = 0;
	if (shared != NULL && stage2 != NULL)
	{
		ClearBytes(shared, sizeof(PickerShared));
#if kHasDeferredMenu
		shared->signature = kSharedSig;
		shared->version = kPickerVersion;
		shared->layout = kSharedLayout;
		shared->stage2 = stage2;
#endif

		/* Load stage 2 */
		header = (Stage2Header *)stage2;
		if (DiskTransfer(gConfig.stage2Start, gConfig.stage2Blocks, stage2, false) == noErr
				&& header->signature == kStage2Sig)
		{
			/* We just wrote code: flush the 68040's copyback cache and the
			 * Power Mac emulator's translations. 68000 Macs have no cache,
			 * and no _CacheFlush in ROM.
			 */
			if (LMByte(kLMCPUFlag) >= 2)
				FlushCodeCache();
			start = (StartProc)(stage2 + header->startPicker);
			keep = start(entry, regD5, &gOwnDisk, (Stage1Header *)Start, shared);
		}
	}
	if (stage2 != NULL && !(keep & kKeepStage2))
		DisposePtr(stage2);
	if (shared != NULL && !(keep & kKeepShared))
		DisposePtr((Ptr)shared);
	return keep & kKeepStage1;
}

 /*
 * Load and start the picker if the user wants the menu. Header1.S calls this
 * with the values that the ROM passes in registers. Return true if the hooks
 * need all of stage 1 kept in memory.
 */
long RunStageOne(long entry, long regD5, Ptr partEntry, long sbData)
{
	unsigned short saveSR = GetSR();
	long keep = 0;

	/*
	 * The MacPlus ROM calls us with interrupts disabled, we need to enable
	 * them to be able to use the keyboard. This appears safe as they would
	 * otherwise be enabled shortly after us, and all other ROMs have them
	 * enabled at this point.
	 */
	if (saveSR & kIntMask)
		SetSR(saveSR & ~kIntMask);

	/* Is the Option (or B) key pressed ? Yes => Load Stage 2 ... */
	if (WantMenu((saveSR & kIntMask) != 0))
		keep = LoadStage2(entry, regD5, partEntry, sbData);

	/* Restore interrupts */
	SetSR(saveSR);

	/*
	 * Workaround for MacPlus ROM bug: SCSIStat() doesn't return a value.
	 * Some versions of the Apple CD driver call TickCount() then SCSIStat()
	 * in a loop waiting for the bus to be free. The bug means that it
	 * interprets the value of Ticks as the result of SCSIStat() which happens
	 * to work when Ticks is 0 ... which it is if interrupts were never enabled.
	 * Since we did enable them, the ticks had a chance to run and we hit the
	 * bug and Apple driver hangs.
	 *
	 * So we reset Ticks back to 0 if interrupts were off.
	 */
	if (saveSR & kIntMask)
		LMLong(kLMTicks) = 0;

	return keep;
}
