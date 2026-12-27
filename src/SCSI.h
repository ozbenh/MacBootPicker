/* -*- tab-width: 4; c-basic-offset: 4 -*- vim: set ts=4 sw=4: */
/* SPDX-License-Identifier: GPL-2.0-or-later */

/*******************************************************************************
*
*	Both SCSI Managers, and our routines that use them (SCSI.c).
*
*	Stage 1 has its own block reads and writes (Loader.c).
*
*******************************************************************************/

#ifndef __PICKER_SCSI__
#define __PICKER_SCSI__

#include <Types.h>

/* *** Block 0 and partition map of a disk (Inside Macintosh: Devices) */

/* A driver in block 0 */
typedef struct DDMap
{
	long			ddBlock;		/* First block of the driver */
	unsigned short	ddSize;			/* Its size in blocks */
	short			ddType;			/* System type (kDriverType...) */

} DDMap;

typedef struct Block0
{
	short			sbSig;			/* kDDMSig */
	short			sbBlkSize;		/* Block size of the disk */
	long			sbBlkCount;		/* Number of blocks on the disk */
	short			sbDevType;
	short			sbDevId;
	long			sbData;
	short			sbDrvrCount;	/* Number of entries in ddMap */
	DDMap			ddMap[61];
	short			ddPad[3];

} Block0;

_Static_assert(sizeof(Block0) == 512, "Block0 layout");

/* An entry of the partition map */
typedef struct Partition
{
	short			pmSig;			/* kPMSig */
	short			pmSigPad;
	long			pmMapBlkCnt;	/* Number of entries in the map */
	long			pmPyPartStart;	/* First block of the partition */
	long			pmPartBlkCnt;	/* Its size in blocks */
	char			pmPartName[32];
	char			pmParType[32];
	long			pmLgDataStart;
	long			pmDataCnt;
	long			pmPartStatus;
	long			pmLgBootStart;
	long			pmBootSize;		/* Size of the driver in bytes */
	long			pmBootAddr;
	long			pmBootAddr2;
	long			pmBootEntry;
	long			pmBootEntry2;
	long			pmBootCksum;	/* Checksum of the driver */
	char			pmProcessor[16];
	short			pmPad[188];

} Partition;

_Static_assert(sizeof(Partition) == 512, "Partition layout");

#define kDDMSig					0x4552		/* 'ER' */
#define kPMSig					0x504D		/* 'PM' */
#define kDriverTypeMacSCSI		1			/* The ROM loads the first driver of this type */
#define kDriverTypeMacSCSIChained	(-1)	/* The driver before it loads this one (Technote 1189) */

/* *** Original SCSI Manager */

typedef struct SCSIInstr
{
	short		scOpcode;
	long		scParam1;
	long		scParam2;

} SCSIInstr;

enum
{
	scInc = 1,
	scNoInc,
	scAdd,
	scMove,
	scLoop,
	scNop,
	scStop,
	scComp
};

#define kCompleteWait			300			/* How long SCSIComplete can wait, in ticks */

/* _SCSIDispatch with a selector */
pascal OSErr	SCSIGet(void) = { 0x3F3C, 0x0001, 0xA815 };
pascal OSErr	SCSISelect(short targetID) = { 0x3F3C, 0x0002, 0xA815 };
pascal OSErr	SCSICmd(Ptr buffer, short count) = { 0x3F3C, 0x0003, 0xA815 };
pascal OSErr	SCSIComplete(short *stat, short *message, unsigned long wait) = { 0x3F3C, 0x0004, 0xA815 };
pascal OSErr	SCSIRead(Ptr tibPtr) = { 0x3F3C, 0x0005, 0xA815 };
pascal OSErr	SCSIWrite(Ptr tibPtr) = { 0x3F3C, 0x0006, 0xA815 };

/* *** SCSI Manager 4.3 */

/* A device */
typedef struct DeviceIdent
{
	unsigned char	diReserved;
	unsigned char	bus;
	unsigned char	targetID;
	unsigned char	LUN;

} DeviceIdent;

typedef struct SCSIExecIOPB
{
	Ptr				qLink;
	short			scsiReserved1;
	unsigned short	scsiPBLength;
	unsigned char	scsiFunctionCode;
	unsigned char	scsiReserved2;
	volatile OSErr	scsiResult;
	DeviceIdent		scsiDevice;
	ProcPtr			scsiCompletion;
	unsigned long	scsiFlags;
	Ptr				scsiDriverStorage;
	Ptr				scsiXPTprivate;
	long			scsiReserved3;
	unsigned short	scsiResultFlags;
	unsigned short	scsiReserved3pt5;
	Ptr				scsiDataPtr;
	unsigned long	scsiDataLength;
	Ptr				scsiSensePtr;
	unsigned char	scsiSenseLength;
	unsigned char	scsiCDBLength;
	unsigned short	scsiSGListCount;
	unsigned long	scsiReserved4;
	unsigned char	scsiSCSIstatus;
	char			scsiSenseResidual;
	unsigned short	scsiReserved5;
	long			scsiDataResidual;
	unsigned char	scsiCDB[16];
	long			scsiTimeout;
	Ptr				scsiReserved5pt5;
	unsigned short	scsiReserved5pt6;
	unsigned short	scsiIOFlags;
	unsigned char	scsiTagAction;
	unsigned char	scsiReserved6;
	unsigned short	scsiReserved7;
	unsigned short	scsiSelectTimeout;
	unsigned char	scsiDataType;
	unsigned char	scsiTransferType;
	unsigned long	scsiReserved8;
	unsigned long	scsiReserved9;
	unsigned short	scsiHandshake[8];
	unsigned long	scsiReserved10;
	unsigned long	scsiReserved11;
	Ptr				scsiCommandLink;
	unsigned char	scsiSIMpublics[8];
	unsigned char	scsiAppleReserved6[8];
	unsigned short	scsiCurrentPhase;
	short			scsiSelector;
	OSErr			scsiOldCallResult;
	unsigned char	scsiSCSImessage;
	unsigned char	XPTprivateFlags;
	unsigned char	XPTextras[12];

} SCSIExecIOPB;

_Static_assert(sizeof(SCSIExecIOPB) == 176, "SCSIExecIOPB layout");

/* Parameter block of SCSILookupRefNumXref. It starts like SCSIExecIOPB. */
typedef struct SCSIDriverPB
{
	Ptr				qLink;
	short			scsiReserved1;
	unsigned short	scsiPBLength;
	unsigned char	scsiFunctionCode;
	unsigned char	scsiReserved2;
	volatile OSErr	scsiResult;
	DeviceIdent		scsiDevice;
	ProcPtr			scsiCompletion;
	unsigned long	scsiFlags;
	Ptr				scsiDriverStorage;
	Ptr				scsiXPTprivate;
	long			scsiReserved3;
	short			scsiDriver;
	unsigned short	scsiDriverFlags;
	DeviceIdent		scsiNextDevice;

} SCSIDriverPB;

_Static_assert(sizeof(SCSIDriverPB) == 44, "SCSIDriverPB layout");

#define kSCSIExecIO				0x01
#define kSCSIBusInquiry			0x03
#define kSCSILookupRefNumXref	0x86
#define kSCSIRequestInProgress	1
#define kSCSIDirectionIn		0x40000000
#define kSCSIDirectionOut		0x80000000
#define kSCSIDirectionNone		0xC0000000
#define kSCSISIMQNoFreeze		0x00040000
#define kSCSITransferPolled		1
#define kSCSICommErr			2			/* SCSISelect found no device */
#define kSCSISelectTimeout		(-7926)		/* SCSI Manager 4.3 found no device */
#define kSCSINonZeroStatus		(-7932)		/* The command failed, SCSI Manager 4.3 did the autosense */
#define kBusInquiryPBSize		172

#define _SCSIAtomic				0xA089

/* _SCSIAtomic, selector 1 = SCSIAction */
#pragma parameter __D0 SCSIAction(__A0)
pascal OSErr	SCSIAction(void *parameterBlock) = { 0x7001, 0xA089 };

/* *** Common.c, in both stages */

DDMap			*FindNextDriver(Block0 *block);

/* *** SCSI.c */

void			InitSCSI(short bus);
Boolean			SCSIUses43(void);
Boolean			SCSIHasManyBuses(void);
OSErr			SCSIInquiry(short bus, short id, Ptr buffer, short count);
OSErr			SCSIWriteBlock(short id, unsigned long block, Ptr buffer);

/* Used by ReadHookMode and FakeDriveMode */
Boolean			SCSIFindDevice(short refNum, DeviceIdent *device);

/* Used by ImmediateMode */
OSErr			SCSIReadBlock(short id, unsigned long block, Ptr buffer);

#endif
