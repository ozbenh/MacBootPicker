/* -*- tab-width: 4; c-basic-offset: 4 -*- vim: set ts=4 sw=4: */
/* SPDX-License-Identifier: GPL-2.0-or-later */

/*******************************************************************************
*
*	Small helpers, as we don't link the C library. ClearBytes is in Common.c
*	because stage 1 needs it too.
*
*******************************************************************************/

#include "Picker.h"

Boolean EqualBytes(const void *a, const void *b, unsigned long count)
{
	const char	*ca, *cb;

	ca = (const char *)a;
	cb = (const char *)b;
	while (count-- > 0)
		if (*ca++ != *cb++)
			return false;
	return true;
}

unsigned short Get16(const unsigned char *p)
{
	return (p[0] << 8) | p[1];
}

#if kBuildImmediateMode

unsigned long Get32(const unsigned char *p)
{
	return ((unsigned long)Get16(p) << 16) | Get16(p + 2);
}

#endif

static void Unlink(DrvQElPtr drive)
{
	QHdrPtr		queue;
	DrvQElPtr	prev;

	queue = (QHdrPtr)kLMDrvQHdr;
	if (queue->qHead == (QElemPtr)drive)
	{
		queue->qHead = drive->qLink;
		if (queue->qTail == (QElemPtr)drive)
			queue->qTail = NULL;
		return;
	}
	for (prev = (DrvQElPtr)queue->qHead; prev != NULL; prev = (DrvQElPtr)prev->qLink)
		if (prev->qLink == (QElemPtr)drive)
		{
			prev->qLink = drive->qLink;
			if (queue->qTail == (QElemPtr)drive)
				queue->qTail = (QElemPtr)prev;
			return;
		}
}

/*
 * Insert a drive after prev, or at the head of the queue if prev is NULL.
 */
static void Insert(DrvQElPtr prev, DrvQElPtr drive)
{
	QHdrPtr		queue;

	queue = (QHdrPtr)kLMDrvQHdr;
	if (prev == NULL)
	{
		drive->qLink = queue->qHead;
		queue->qHead = (QElemPtr)drive;
	}
	else
	{
		drive->qLink = prev->qLink;
		prev->qLink = (QElemPtr)drive;
	}
	if (drive->qLink == NULL)
		queue->qTail = (QElemPtr)drive;
}

#if kBuildFakeDriveMode

/*
 * Remove a drive from the queue. Disable interrupts, as _AddDrive does:
 * interrupt code can walk the queue.
 */
void RemoveDrive(DrvQElPtr drive)
{
	unsigned short	saveSR;

	saveSR = GetSR();
	SetSR(saveSR | kIntMask);
	Unlink(drive);
	SetSR(saveSR);
}

#endif

/*
 * Move a drive after prev, or to the head of the queue if prev is NULL.
 * Disable interrupts so that interrupt code never finds the drive missing.
 */
void MoveDrive(DrvQElPtr drive, DrvQElPtr prev)
{
	unsigned short	saveSR;

	saveSR = GetSR();
	SetSR(saveSR | kIntMask);
	Unlink(drive);
	Insert(prev, drive);
	SetSR(saveSR);
}

/* gcc can generate calls to this to copy structures */
void *memcpy(void *dst, const void *src, unsigned long count)
{
	BlockMove(src, dst, count);
	return dst;
}
