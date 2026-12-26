/* -*- tab-width: 4; c-basic-offset: 4 -*- vim: set ts=4 sw=4: */
/* SPDX-License-Identifier: GPL-2.0-or-later */

/*******************************************************************************
*
*	Functions that both stages use. We link this file into each of them. Keep
*	it small, as stage 1 stays in memory.
*
*******************************************************************************/

#include "Picker.h"

void ClearBytes(void *p, long count)
{
	char	*c;

	c = p;
	while (count-- > 0)
		*c++ = 0;
}

/*
 * Build the command to read or write a block. Use the 6-byte form when the
 * block number fits, as disks from the Mac Plus days may not support the
 * 10-byte one.
 */
void MakeCDB(char *cdb, long block, Boolean write)
{
	ClearBytes(cdb, 10);
	if (block < 0x200000)
	{
		cdb[0] = write ? 0x0A : 0x08;
		cdb[1] = block >> 16;
		cdb[2] = block >> 8;
		cdb[3] = block;
		cdb[4] = 1;
	}
	else
	{
		cdb[0] = write ? 0x2A : 0x28;
		cdb[2] = block >> 24;
		cdb[3] = block >> 16;
		cdb[4] = block >> 8;
		cdb[5] = block;
		cdb[8] = 1;
	}
}
