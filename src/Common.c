/* -*- tab-width: 4; c-basic-offset: 4 -*- vim: set ts=4 sw=4: */
/* SPDX-License-Identifier: GPL-2.0-or-later */

/*******************************************************************************
*
*	Functions that both stages use. We link this file into each of them. Keep
*	it small, as stage 1 stays in memory.
*
*******************************************************************************/

#include "Picker.h"
#include "SCSI.h"

void ClearBytes(void *p, unsigned short count)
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
void MakeCDB(char *cdb, unsigned long block, Boolean write)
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

/*
 * Find the driver that follows ours in block 0. The ROM loads the first Mac
 * SCSI driver, so that's us, and the next one has the chained type. Return
 * NULL if there's none. Used by the primary loader, and by the Immediate mode
 * scanner to determine if our own disk has a driver.
 */
DDMap *FindNextDriver(Block0 *block)
{
	DDMap	*map;
	short	i, wanted;

	wanted = kDriverTypeMacSCSI;
	for (i = 0, map = block->ddMap; i < block->sbDrvrCount && i < 61; i++, map++)
		if (map->ddType == wanted)
		{
			if (wanted == kDriverTypeMacSCSIChained)
				return map;
			wanted = kDriverTypeMacSCSIChained;
		}
	return NULL;
}
