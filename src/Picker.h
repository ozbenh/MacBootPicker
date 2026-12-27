/* -*- tab-width: 4; c-basic-offset: 4 -*- vim: set ts=4 sw=4: */
/* SPDX-License-Identifier: GPL-2.0-or-later */

/*******************************************************************************
*
*	A SCSI "driver" that doesn't install any drive. The ROM loads it from the
*	picker disk at boot. It shows a menu of the bootable volumes and steers
*	the ROM to the one that the user picks.
*
*******************************************************************************/

#ifndef __PICKER__
#define __PICKER__

#define kStackMargin		(32 * 1024)	/* Stack to leave free when we grow the system heap */

/*
 * The three operating modes of the picker:
 *
 *	ReadHookMode	A patch on _Read shows the menu when the ROM starts to boot,
 *					after it has loaded all drivers (ReadHook.c)
 *	FakeDriveMode	Similar, but the driver of a fake drive shows it (FakeDrive.c)
 *	ImmediateMode	Our driver shows the menu as soon as the ROM loads it, with
 *					only the SCSI disks (Immediate.c)
 *
 * The build includes the modes whose kBuild... constant is 1 (see Makefile),
 * and mkpicker.py picks one of these for each disk.
 */
#define kReadHookMode		1
#define kFakeDriveMode		2
#define kImmediateMode		4

#define kBuildModes			(kBuildReadHookMode * kReadHookMode + kBuildFakeDriveMode * kFakeDriveMode \
								+ kBuildImmediateMode * kImmediateMode)

/* Indicates that the menu is displayed "later" rather than when Stage 2 is loaded */
#define kHasDeferredMenu	(kBuildReadHookMode || kBuildFakeDriveMode)

/*
 * Check our mode. With a single mode in the build, the compiler knows the
 * answer and drops the code for the others.
 */
#define InMode(m)			((kBuildModes & (m)) && (kBuildModes == (m) || gConfig.mode == (m)))

/*
 * Set the version with make VERSION_MAJOR=, VERSION_MINOR=
 */
#ifndef kVersionMajor
#define kVersionMajor		1
#endif
#ifndef kVersionMinor
#define kVersionMinor		0
#endif
#define Stringify(x)		#x
#define StringifyValue(x)	Stringify(x)
#define kVersionString		StringifyValue(kVersionMajor) "." StringifyValue(kVersionMinor)

#ifdef __ASSEMBLER__

/* Generated from Offsets.c */
#include "offsets.h"

/* Traps. The Retro68 headers only have them for C */
	.macro	_DisposePtr
	.short	0xA01F
	.endm
	.macro	_SetPtrSize
	.short	0xA020
	.endm

#else

#include <Types.h>
#include <Memory.h>
#include <Quickdraw.h>
#include <Events.h>
#include <OSUtils.h>
#include <Devices.h>

/* Pascal string: name of an HFS volume */
typedef unsigned char	Str27[28];

typedef DrvQEl			*DrvQElPtr;

/*
 * Static configuration. Sits at a fixed offset in Header1.S and is populated
 * by tools/mkpicker.py.
 */
typedef struct PickerConfig
{
	OSType		magic;			/* 'BPCF', for mkpicker.py to check */
	char		flags;			/* Options, see kCfg... below */
	char		autoID;			/* SCSI ID to choose from (kCfgAutoChoose) */
	short		autoIndex;		/* HFS partition to choose on that disk (from 0),
								 * or drive number if autoID is kAutoDrive */
	unsigned long	logBlock;	/* Where to write the log on our own disk (0 for no log) */
	unsigned long	stage2Start;	/* First block of stage 2 on our own disk */
	short		stage2Blocks;	/* Size of stage 2 in blocks */
	char		builtModes;		/* Modes in this build (kBuildModes), for mkpicker.py */
	char		mode;			/* Mode to use (kReadHookMode...) */
	unsigned long	stage2Size;	/* Size of stage 2 in memory, with its zeroed globals */

} PickerConfig;

_Static_assert(__builtin_offsetof(PickerConfig, builtModes) == 18, "BUILT_MODES in mkpicker.py");
_Static_assert(__builtin_offsetof(PickerConfig, stage2Size) == 20, "STAGE2_SIZE in mkpicker.py");

enum
{
	kCfgAlwaysShow	= 0x01,		/* Show the menu without a key */
	kCfgAutoChoose	= 0x02,		/* Tests: choose autoID/autoIndex */
	kCfgSetPRAM		= 0x04,		/* Tests: also set the PRAM default */
	kCfgNoDriveQ	= 0x08,		/* Tests, ImmediateMode only: don't change the drive queue */
	kCfgNoBootMask	= 0x10		/* Tests: don't change BootMask */
};

#define kAutoDrive		0xFE	/* autoID: autoIndex is a drive number, for any driver */

/*
 * Disk scan results
 */
enum
{
	kVolHFS = 0,				/* HFS or MFS, all Macs can boot it */
	kVolHFSPlus,				/* HFS+ in an HFS wrapper, only Power Macs can boot it */
	kVolOther					/* Anything else, we can't boot it */
};

/*
 * Our main structure for tracking a bootable volume. We currently store
 * an array of kMaxVolumes of these in our globals, nothing is dynamically
 * allocated (which is something we could/should probably fix).
 */
typedef struct BootVolume
{
	DrvQElPtr	drive;			/* Track the drive queue element (or NULL if it doesn't exist yet) */
	short		scsiID;			/* SCSI ID that matches the driver's refNum, or -1 */
	short		partIndex;		/* Index among the HFS partitions of the disk (from 0) */
	signed char	labelID;		/* Real SCSI ID to show in the menu, or -1 if we don't know it */
	unsigned char	labelBus;	/* Its bus, to show if the Mac has several */
	unsigned long	partSize;	/* Size in blocks */
	char		kind;			/* Type of volume (kVol...) */
	Boolean		hasBootBlocks;	/* Block 0 starts with the boot block signature */
	Boolean		enabled;		/* Seems potentially bootable (has bootblocks, is HFS, etc...) */
	unsigned char	icon;		/* Icon to use (kIcon... see artwork.h) */
	Str27		name;			/* Volume name */
	char		product[16];	/* Product name that the disk reports (INQUIRY) */

#if kBuildImmediateMode
	/* Used by ImmediateMode */
	Boolean		isStartup;		/* Copy of the partition map kPartitionIsStartup flag */
#else
	char		pad[2];			/* Keep the size at 64 */
#endif

} BootVolume;

/* A power of 2 makes the index into gPicker.volumes cheaper */
_Static_assert(sizeof(BootVolume) == 64, "BootVolume size");

/*
 * The default startup device in the PRAM. Apple's DefStartRec only names the
 * refNum, but some ROMs also use the word before it as a drive number.
 */
typedef union StartupRec
{
	DefStartRec	rec;			/* For GetDefaultStartup and SetDefaultStartup */
	struct
	{
		short	driveNum;		/* Drive number, or -1 to only use the refNum */
		short	refNum;
	} drive;
	long		value;			/* The whole record, to compare and log it */

} StartupRec;

_Static_assert(sizeof(StartupRec) == 4, "StartupRec layout");

/*
 * The drive that we add to the queue with the fake drive hook (Hook.c). The
 * system expects 4 flag bytes before each drive queue element.
 */
typedef struct FakeDrive
{
	unsigned char	writeProt;
	unsigned char	diskInPlace;
	unsigned char	installed;
	unsigned char	sides;
	DrvQEl			el;

} FakeDrive;

/*
 * Progress of the boot-time hook (PickerShared.hookState)
 */
enum
{
	kHookOff = 0,
	kHookArmed,					/* Waits for the ROM's first boot read */
	kHookBusy,					/* Runs the menu */
	kHookWaiting,				/* Waits for the ROM to read the target (_Read hook only) */
	kHookDone
};

#define kMaxVolumes		24
#define kMaxDrives		32

/*
 * We maintain an array of drives that we "watch" (CheckDrivesChanged),
 * this is typically to handle removable drives & floppies.
 */
typedef struct WatchedDrive
{
	DrvQElPtr	drive;
	signed char	inPlace;		/* Its disk in place flag at the last scan */
	Boolean		hasDisk;		/* It had a disk that we could read */
	Boolean		slow;			/* It was slow to fail: don't read it again */

} WatchedDrive;

/*
 * What both stages share. Stage 1 allocates this block in the system heap. It
 * stays as long as SteerTo or a hook needs it.
 *
 * With a hook, .Picker's dCtlStorage points to it. A newer copy of the picker
 * can then put its own hooks in it. Keep the signature, version and layout
 * first. Change kSharedLayout if you change anything else here or in
 * Stage1Header, to prevent that between incompatible versions. It also differs
 * between builds with different modes.
 */
#define kLogBlocks		4
#define kLogSize		(kLogBlocks * 512)
#define kSharedSig		'BPkr'
#define kSharedLayout	(0x80 | (kBuildModes & ~kImmediateMode))	/* Layout of PickerShared, see above */
#define kPickerVersion	((kVersionMajor << 8) | kVersionMinor)	/* Newer versions take over the hooks */

typedef struct PickerShared PickerShared;
typedef long (*HookProc)(IOParam *pb, PickerShared *shared);

struct PickerShared
{
#if kHasDeferredMenu
	/* Used by ReadHookMode and FakeDriveMode */
	OSType		signature;			/* kSharedSig, to recognize the block */
	short		version;			/* Version of the hooks (kPickerVersion) */
	short		layout;				/* Layout of the block (kSharedLayout) */
	Ptr			stage2;				/* Stage 2, which contains the menu */
	DCtlHandle	dce;				/* Device control entry of .Picker, in unit 39 */
	short		mode;				/* Mode that armed the hook (kReadHookMode or kFakeDriveMode) */
	short		hookState;			/* Progress of the hook (kHook...) */
	unsigned short	maskCleared;	/* BootMask bits to restore */
#endif
#if kBuildReadHookMode
	/* Used by ReadHookMode */
	HookProc	readHook;			/* ReadPatch calls this for each _Read */
	struct Stage1Header	*patchStage1;	/* The stage 1 that contains our _Read patch, or NULL */
	short		bootDrive;			/* Number of the drive that the ROM reads */
	short		targetDrive;		/* Number of the drive that ReadHook lets the ROM read */
#endif
#if kBuildFakeDriveMode
	/* Used by FakeDriveMode */
	HookProc	primeHook;			/* The .Picker driver calls this to handle Prime */
	FakeDrive	*fake;				/* The fake drive. It lives in stage 1, as the ROM uses its link after we finish */
#endif
	/* Used by all modes */
	short		logLength;			/* Bytes used in log */
	char		log[kLogSize];

};

extern PickerShared		*gShared;

/*
 * Start of stage 1 (Header1.S). Stage 2 only knows stage 1 through this. The
 * offsets are from the start of stage 1.
 */
typedef struct Stage1Header
{
	short		primaryEntry[2];	/* Branch, for ROMs with the original SCSI Manager */
	OSType		signature;			/* 'BPKR' */
	short		secondaryEntry[2];	/* Branch, for ROMs with SCSI Manager 4.3 */
	short		version;			/* Version of this header */
	long		size;				/* Size of stage 1, for mkpicker.py */
	short		config;				/* Offset of gConfig, for mkpicker.py and stage 2 */
	short		residentSize;		/* Size of the part that stays in memory */
#if kHasDeferredMenu
	/* Used by ReadHookMode and FakeDriveMode */
	short		stubDriver;			/* Offset of the .Picker driver */
#endif
#if kBuildReadHookMode
	/* Used by ReadHookMode */
	short		readPatch;			/* Offset of the _Read patch */
	short		readHook;			/* Offset of ReadHook */
	short		patchShared;		/* Offset of gPatchShared (StubGlue.S) */
	short		oldRead;			/* Offset of gOldRead (StubGlue.S) */
#endif
#if kBuildFakeDriveMode
	/* Used by FakeDriveMode */
	short		primeHook;			/* Offset of PrimeHook */
	short		fakeDrive;			/* Offset of the fake drive */
#endif

} Stage1Header;

_Static_assert(__builtin_offsetof(Stage1Header, config) == 18, "CONFIG_FIELD in mkpicker.py");

/*
 * Get the address of something in a stage 1 from its offset in the header.
 */
#define Stage1Address(stage1, field)	((Ptr)(stage1) + (stage1)->field)

/*
 * Start of stage 2 (Header2.S). Stage 1 only knows stage 2 through this. The
 * offsets are from the start of stage 2.
 */
#define kStage2Sig		'BPK2'

typedef struct Stage2Header
{
	OSType		signature;			/* kStage2Sig, to check what we load */
	long		size;				/* Size of stage 2 in memory, for mkpicker.py */
	long		startPicker;		/* Offset of StartPicker */
	long		startDeferredMenu;		/* Offset of StartDeferredMenu, or 0 with only ImmediateMode */

} Stage2Header;

_Static_assert(sizeof(Stage2Header) == 16, "Stage2Header layout");

extern Stage1Header		*gStage1;		/* The resident stage 1, for stage 2 */

#define InStage1(field)		Stage1Address(gStage1, field)

/*
 * Where our own disk is, and how to access it
 */
typedef struct OwnDisk
{
	unsigned char	id;				/* SCSI ID of the disk that contains the picker */
	unsigned char	bus;			/* Its bus, for SCSI Manager 4.3 */
	Boolean			use43;			/* The ROM has SCSI Manager 4.3 (it called our secondary entry) */

} OwnDisk;

extern OwnDisk			gOwnDisk;		/* Each stage has its own */
extern PickerConfig		gConfig;		/* Each stage has its own: stage 2 copies it */

/*
 * Globals of stage 2. We clear them before each menu. What a hook must keep
 * after the menu goes into PickerShared instead.
 */
typedef struct PickerGlobals
{
	short		volumeCount;		/* Number of entries in volumes */
	BootVolume	volumes[kMaxVolumes];
	short		defaultIndex;		/* Volume that the PRAM default boots, or -1 */
	DrvQElPtr	startupDrive;		/* Last drive that MakeDefault made its driver's startup partition */
	Boolean		canSetDefault;		/* The ROM has a Start Manager (not the Mac Plus) */
	Ptr			blockBuf;			/* Buffer for one block */
#if kHasDeferredMenu
	/* Used by ReadHookMode and FakeDriveMode */
	short		watchCount;			/* Number of entries in watch */
	WatchedDrive	watch[kMaxDrives];	/* Drives to watch for changes */
#endif

} PickerGlobals;

extern PickerGlobals	gPicker;

/*
 * *** Entry points: Header1.S calls RunStageOne (Loader.c), which loads
 * stage 2 and calls StartPicker, then loads the disk's own driver. A hook
 * (Stub.c) calls StartDeferredMenu.
 */

/*
 * What StartPicker asks stage 1 to keep in memory
 */
enum
{
	kKeepShared	= 1,			/* Keep the state block */
	kKeepStage2	= 2,			/* Keep stage 2 */
	kKeepStage1	= 4				/* Keep all of stage 1, for the hooks */
};

void			Start(void);
Ptr				RunStageOne(long entry, long regD5);
long			StartPicker(long entry, long regD5, OwnDisk *disk, Stage1Header *stage1, PickerShared *shared);
void			StartDeferredMenu(PickerShared *shared);

/* *** Common.c, in both stages */

void			ClearBytes(void *p, unsigned short count);
void			MakeCDB(char *cdb, unsigned long block, Boolean write);

/* *** Stage 1: Loader.c. Stage 2 can't use these */

OSErr			DiskTransfer(unsigned long block, short count, Ptr buffer, Boolean write);

/* *** Stage 1: Stub.c, StubGlue.S. Used by ReadHookMode and FakeDriveMode */

void			StubDriver(void);

/* Used by ReadHookMode */
long			ReadHook(IOParam *pb, PickerShared *shared);
void			ReadPatch(void);

/* Used by FakeDriveMode */
extern FakeDrive		gStubFake;

long			PrimeHook(IOParam *pb, PickerShared *shared);

/* *** Picker.c */

void			InitPicker(void);
short			ChooseVolume(void);
short			FindAutoChoice(void);

/* *** Hook.c, used by ReadHookMode and FakeDriveMode */

long			ArmHook(void);
DrvQElPtr		FindDrive(short driveNum);
void			MaskOtherDrives(DrvQElPtr keep);
void			LogDrive(const char *what, DrvQElPtr drive);

/* *** ReadHook.c, used by ReadHookMode */

Boolean			ArmReadHook(void);
void			SteerPastRead(DrvQElPtr target);

/* *** FakeDrive.c, used by FakeDriveMode */

Boolean			ArmFakeDrive(void);
void			SteerPastFake(DrvQElPtr target);

/* *** Immediate.c, used by ImmediateMode */

long			RunImmediateMenu(void);
void			AddDriveHook(DrvQElPtr drive);

/* *** Scan.c */

/* Signatures of a volume header and of boot blocks */
#define kHFSSig				0x4244		/* 'BD' */
#define kHFSPlusSig			0x482B		/* 'H+' */
#define kBootBlocksSig		0x4C4B		/* 'LK' */

Boolean			CanBootVolume(BootVolume *v);
void			LogVolume(BootVolume *v);

/* Used by ReadHookMode and FakeDriveMode */
void			ScanDrives(Boolean readSlowDrives);
Boolean			CheckDrivesChanged(void);

/* *** Default.c */

void			FindDefault(void);
void			MakeDefault(short i);
Boolean			CanBeDefault(short i);
Boolean			GetDriverBootRecord(DrvQElPtr drive, StartupRec *rec);
void			LogDefault(const char *action, StartupRec *rec);

/* *** Menu.c */

short			RunMenu(short autoChoice);

/* Used by ReadHookMode and FakeDriveMode */
void			ShowWatchCursor(void);

/* Used by ImmediateMode */
void			PaintDesktop(void);

/* *** Log.c */

void			LogStr(const char *s);
void			LogPStr(ConstStr255Param s);
void			LogHex(unsigned long value, short digits);
void			LogDec(unsigned short value);
void			LogFlush(void);

/* Used by ImmediateMode */
void			LogText(const char *p, unsigned short length);

/* *** Util.c */

void			MoveDrive(DrvQElPtr drive, DrvQElPtr prev);
Boolean			EqualBytes(const void *a, const void *b, unsigned long count);
unsigned short	Get16(const unsigned char *p);

/* Used by FakeDriveMode */
void			RemoveDrive(DrvQElPtr drive);

/* Used by ImmediateMode */
unsigned long	Get32(const unsigned char *p);

/* *** Glue.S */

void			RunWithQD(void (*proc)(long), long param);
void			KeyTransStub(void);

/* Used by ImmediateMode */
void			AddDrivePatch(void);

/* *** Traps that the Retro68 headers lack (Inside Macintosh IV and V, and Devices) */

#pragma parameter GetDefaultStartup(__A0)
pascal void		GetDefaultStartup(DefStartPtr paramBlock) = { 0xA07D };
#pragma parameter SetDefaultStartup(__A0)
pascal void		SetDefaultStartup(DefStartPtr paramBlock) = { 0xA07E };
#pragma parameter __D0 DrvrInstallTrap(__A0, __D0)
pascal OSErr	DrvrInstallTrap(Ptr driver, short refNum) = { 0xA03D };
#pragma parameter __D0 AddDriveTrap(__A0, __D0)
pascal OSErr	AddDriveTrap(DrvQElPtr drive, long numAndRefNum) = { 0xA04E };

/* _Gestalt: return the response, or 0 if the selector doesn't exist */
#pragma parameter __A0 GestaltTrap(__D0)
pascal long		GestaltTrap(OSType selector) = { 0xA1AD, 0x4A40, 0x6702, 0x91C8 };

#define _Gestalt			0xA1AD
#define _GetDefaultStartup	0xA07D
#define _AddDrive			0xA04E
#define _Read				0xA002
#define _UnimplementedTrap	0xA89F

/* *** Status register, to enable and disable interrupts */

#define kIntMask			0x0700

static inline unsigned short GetSR(void)
{
	unsigned short	sr;

	__asm__ volatile ("move.w %%sr,%0" : "=d" (sr));
	return sr;
}

static inline void SetSR(unsigned short sr)
{
	__asm__ volatile ("move.w %0,%%sr" : : "d" (sr) : "memory");
}

#define dRAMBased			0x0040		/* In dCtlFlags: dCtlDriver is a handle (IM II-190) */

/* .Picker's unit (Hook.c). It matches SCSI ID 7, the Mac itself. */
#define kFakeUnit			39
#define kFakeRefNum			(~kFakeUnit)

/* *** Low memory: kLM and Apple's name for the global */

#define LMByte(a)		(*(volatile unsigned char *)(a))
#define LMWord(a)		(*(volatile short *)(a))
#define LMLong(a)		(*(volatile long *)(a))

#define kLMHeapEnd		0x114		/* End of the application heap */
#define kLMTheZone		0x118
#define kLMUTableBase	0x11C
#define kLMCPUFlag		0x12F
#define kLMSysEvtMask	0x144
#define kLMEventQueue	0x14A		/* Flags of the event queue, negative until InitEvents */
#define kLMTicks		0x16A
#define kLMKeyMap		0x174
#define kLMUnitNtryCnt	0x1D2
#define kLMBootDrive	0x210
#define kLMKey1Trans	0x29E
#define kLMKey2Trans	0x2A2
#define kLMSysZone		0x2A6
#define kLMApplZone		0x2AA
#define kLMROMBase		0x2AE
#define kLMDoubleTime	0x2F0
#define kLMDrvQHdr		0x308
#define kLMJIODone		0x8FC
#define kLMCurApName	0x910		/* Name of the application, starts with $FF until the Mac has booted */
#define kLMBootMask		0xB0E
#define kLMHiHeapMark	0xBAE		/* StackSpace counts from here */

#define kMacPlusROM		0x0075	/* ROM version, at ROMBase + 8 */
#define kSonyRefNum		(-5)	/* .Sony: floppies */
#define kHD20RefNum		(-2)	/* .Sony's HD20s, drives 3 and up (IM IV-223) */

#endif	/* __ASSEMBLER__ */

#endif
