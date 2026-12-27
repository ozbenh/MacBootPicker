/* -*- tab-width: 4; c-basic-offset: 4 -*- vim: set ts=4 sw=4: */
/* SPDX-License-Identifier: GPL-2.0-or-later */

/*******************************************************************************
*
*	Write a text log to our own disk, at logBlock (PickerConfig). This shows
*	what happened at boot without a debugger.
*
*	The buffer is in gShared, so the hooks can add to it at boot time.
*
*******************************************************************************/

#include "Picker.h"
#include "SCSI.h"

static void LogChar(char c)
{
	if (gShared->logLength < kLogSize - 1)
		gShared->log[gShared->logLength++] = c;
}

void LogStr(const char *s)
{
	while (*s)
		LogChar(*s++);
}

#if kBuildImmediateMode

void LogText(const char *p, unsigned short length)
{
	while (length-- > 0)
		LogChar(*p++);
}

#endif

void LogPStr(ConstStr255Param s)
{
	unsigned short	i;

	for (i = 1; i <= s[0]; i++)
		LogChar(s[i]);
}

void LogHex(unsigned long value, short digits)
{
	short	shift;

	for (shift = (digits - 1) * 4; shift >= 0; shift -= 4)
		LogChar("0123456789ABCDEF"[(value >> shift) & 0xF]);
}

void LogDec(unsigned short value)
{
	char	digits[5];
	short	n;

	n = 0;
	do
	{
		digits[n++] = '0' + value % 10;
		value /= 10;
	} while (value != 0);
	while (n > 0)
		LogChar(digits[--n]);
}

void LogFlush(void)
{
	short	i;
	
	if (gConfig.logBlock == 0)
		return;
	ClearBytes(gShared->log + gShared->logLength, kLogSize - gShared->logLength);
	for (i = 0; i < kLogBlocks; i++)
		SCSIWriteBlock(gOwnDisk.id, gConfig.logBlock + i, gShared->log + i * 512);
}
