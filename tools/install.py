#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Install MacBootPicker on a disk image that has its own driver, so that the
picker doesn't need a disk of its own.

    install.py show disk.img
    install.py install disk.img new.img
    install.py update disk.img new.img
    install.py remove disk.img new.img

The ROM loads the first Mac SCSI driver of the driver descriptor map (block 0).
We insert ours before the disk's driver, which becomes a "chained" driver (type
-1). Stage 1 loads it after the menu (src/Loader.c). We also add an entry for
our blocks at the end of the partition map. Nothing else changes, so that
"remove" can restore the disk.

Where we put our blocks:
  - stage 1 must be in the first 1 GB of the disk: the ROMs only use 21 bits of
    the block number, and the Mac Plus crashes if it loads something else
  - in an Apple_Free partition if possible, or else at the end of the partition
    map's own area, which most disks barely use
  - we can also enlarge the image (--grow), and put stage 2 there
  - if nothing else works, we can insert blocks near the start of the disk, and
    so move the volumes that follow (--move)

Apple Technote 1189; Inside Macintosh: Devices, "SCSI Manager".
"""

import argparse
import os
import shutil
import struct
import sys

sys.dont_write_bytecode = True

import mkpicker
from mkpicker import BLOCK

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_DRIVER = os.path.join(HERE, '..', 'build', 'Picker.bin')

STAGE1_LIMIT = 0x200000     # blocks that the ROM can load a driver from (1 GB)
GROW_BLOCKS = 2048          # what --grow and --move add (1 MB)
SPARE_BLOCKS = 8            # extra room for a later version, if possible
SPARE_ENTRIES = 4           # free entries to leave in the partition map, if possible
LOG_BLOCKS = mkpicker.LOG_BLOCKS

DDM_ENTRIES, DDM_MAX = 18, 61
TYPE_MAC, TYPE_CHAINED = 1, -1

SIGNATURE = b'BPKR'         # in pmPad of our map entries: stage 1, with stage 2 or not
SIGNATURE2 = b'BPK2'        # stage 2, when it's not after stage 1
DATA_TYPE = b'BootPicker_Data'
PAD = 136                   # offset of pmPad
STATUS_DRIVER = 0x57F       # valid, allocated, bootable..., chain compatible, can chain to next
STATUS_DATA = 0x37

# What we can move: these only contain block numbers relative to their start.
# Drivers, patches and types that we don't know stay where they are.
MOVABLE = ('apple_hfs', 'apple_unix_svr2', 'apple_free')
AUX_MAGIC = b'\xAB\xAD\xBA\xBE'   # in pmPad of A/UX, Linux and NetBSD partitions
AUX_BAD_BLOCKS = PAD + 24           # there, 12 bytes: where A/UX keeps its bad block table


class Error(Exception):
    pass


class Entry:
    """A partition map entry. We only change the fields that we need to."""

    def __init__(self, data):
        self.data = bytearray(data)

    def text(self, offset):
        return bytes(self.data[offset:offset + 32]).split(b'\0')[0].decode('mac_roman')

    def get(self, offset):
        return struct.unpack_from('>I', self.data, offset)[0]

    def put(self, offset, value):
        struct.pack_into('>I', self.data, offset, value)

    start = property(lambda self: self.get(8), lambda self, v: self.put(8, v))
    name = property(lambda self: self.text(16))
    type = property(lambda self: self.text(48))
    signature = property(lambda self: bytes(self.data[PAD:PAD + 4]))

    @property
    def size(self):
        return self.get(12)

    @size.setter
    def size(self, value):
        # pmDataCnt is often the size of the partition, but not always
        if self.get(84) == self.size:
            self.put(84, value)
        self.put(12, value)

    @property
    def end(self):
        return self.start + self.size

    def is_ours(self):
        return self.signature in (SIGNATURE, SIGNATURE2)

    def is_free(self):
        return self.type == 'Apple_Free'

    def is_movable(self):
        # we don't know if the position of the A/UX table is relative
        if self.signature == AUX_MAGIC and any(self.data[AUX_BAD_BLOCKS:AUX_BAD_BLOCKS + 12]):
            return False
        return self.type.lower() in MOVABLE and not self.is_ours()


class Disk:
    """A disk image. Changes stay in memory until commit()."""

    def __init__(self, path):
        self.path = path
        self.file = open(path, 'rb')
        size = os.path.getsize(path)
        if size < 64 * BLOCK or size % BLOCK:
            raise Error('not a disk image: its size is not a number of blocks')
        self.old_blocks = self.blocks = size // BLOCK
        self.changes = {}
        self.inserted = None            # (start, size) of the blocks that insert() added
        self.first = None               # block 0 to write first, when we replace our driver

        self.block0 = bytearray(self.read(0))
        if self.block0[:2] != b'ER':
            if self.read(2)[:2] in (b'BD', b'H+'):
                raise Error('this is a bare volume, without a partition map or a driver')
            raise Error('no driver descriptor map in block 0')
        if struct.unpack_from('>H', self.block0, 2)[0] != BLOCK:
            raise Error('only disks with 512-byte blocks are supported (no CDs yet)')
        first = self.read(1)
        if first[:2] == b'TS':
            raise Error('old partition map (Inside Macintosh IV) not supported')
        if first[:2] != b'PM':
            raise Error('no partition map')
        count = struct.unpack_from('>I', first, 4)[0]
        if not 1 <= count <= 1024:
            raise Error('damaged partition map: %d entries' % count)
        self.entries = []
        for i in range(count):
            data = self.read(1 + i)
            if data[:2] != b'PM':
                raise Error('damaged partition map: entry %d' % (i + 1))
            self.entries.append(Entry(data))
        self.old_count = count

        count = struct.unpack_from('>H', self.block0, 16)[0]
        if count > DDM_MAX:
            raise Error('damaged driver descriptor map: %d drivers' % count)
        self.drivers = [list(struct.unpack_from('>IHh', self.block0, DDM_ENTRIES + 8 * i))
                        for i in range(count)]

    def read_file(self, block, count):
        self.file.seek(block * BLOCK)
        data = self.file.read(count * BLOCK)
        if len(data) != count * BLOCK:
            raise Error('the image ends before block %d' % (block + count))
        return data

    def read(self, block, count=1):
        if self.inserted:
            data = bytearray()
            start, size = self.inserted
            for b in range(block, block + count):
                if start <= b < start + size:
                    data += bytes(BLOCK)
                else:
                    data += self.read_file(b if b < start else b - size, 1)
        else:
            data = bytearray(self.read_file(block, count))
        for i in range(count):
            if block + i in self.changes:
                data[i * BLOCK:(i + 1) * BLOCK] = self.changes[block + i]
        return bytes(data)

    # Driver descriptor map

    def boot_driver(self):
        """Index of the driver that the ROM loads, or None"""
        for i, (start, size, kind) in enumerate(self.drivers):
            if kind == TYPE_MAC:
                return i
        return None

    def set_drivers(self, drivers):
        old = len(self.drivers)
        if len(drivers) > DDM_MAX:
            raise Error('no room for another driver in block 0')
        if len(drivers) > old:
            # some drivers keep their own data further in block 0
            if any(self.block0[DDM_ENTRIES + 8 * old:DDM_ENTRIES + 8 * len(drivers)]):
                raise Error('block 0 contains unknown data after the list of drivers')
        for i in range(max(old, len(drivers))):
            values = drivers[i] if i < len(drivers) else (0, 0, 0)
            struct.pack_into('>IHh', self.block0, DDM_ENTRIES + 8 * i, *values)
        struct.pack_into('>H', self.block0, 16, len(drivers))
        self.drivers = drivers

    # Partition map

    def map_entry(self):
        """The entry of the partition map itself, or None"""
        for e in self.entries:
            if e.type.lower() == 'apple_partition_map' and e.start == 1:
                return e
        return None

    def spare_entries(self):
        """How many entries we can add to the map"""
        used = 1 + len(self.entries)
        # very old disks have a driver right after the map, without an entry
        starts = [d[0] for d in self.drivers if d[0]]
        e = self.map_entry()
        if e:
            return min([e.end] + starts) - used
        end = min([e.start for e in self.entries if e.size] + starts)
        free = 0
        # the blocks of entries that we removed are free too
        while used + free < end and (used + free <= self.old_count or not any(self.read(used + free))):
            free += 1
        return free

    def entry_at(self, start):
        for e in self.entries:
            if e.start == start and e.size:
                return e
        return None

    def ours(self):
        return [e for e in self.entries if e.is_ours()]

    def is_installed(self):
        i = self.boot_driver()
        if i is None:
            return False
        e = self.entry_at(self.drivers[i][0])
        return e is not None and e.signature == SIGNATURE

    def is_picker_disk(self):
        i = self.boot_driver()
        return (i is not None and not self.is_installed()
                and self.read(self.drivers[i][0])[4:8] == b'BPKR')

    # Changes

    def insert(self, start, size):
        """Insert zeroed blocks, and move the partitions that follow"""
        self.inserted = (start, size)
        self.changes = {b + size if b >= start else b: data for b, data in self.changes.items()}
        for e in self.entries:
            if e.start >= start:
                e.start += size
        self.blocks += size
        count = struct.unpack_from('>I', self.block0, 4)[0]
        struct.pack_into('>I', self.block0, 4, count + size)

    def copy(self, path):
        """Copy the original image, with the inserted blocks"""
        shutil.copyfile(self.path, path)
        if self.inserted:
            start, size = self.inserted
            with open(self.path, 'rb') as old, open(path, 'r+b') as new:
                old.seek(start * BLOCK)
                new.seek(start * BLOCK)
                new.truncate()
                new.write(bytes(size * BLOCK))
                shutil.copyfileobj(old, new, 1 << 20)

    def write(self, block, data):
        for i in range(0, len(data), BLOCK):
            self.changes[block + i // BLOCK] = bytes(data[i:i + BLOCK]).ljust(BLOCK, b'\0')

    def commit(self, path):
        """Write the changes. Block 0 comes last, so that the disk still starts
        up as before if we can't finish. To replace or remove our driver, we
        first write a block 0 that doesn't use it."""
        count = len(self.entries)
        for i, e in enumerate(self.entries):
            e.put(4, count)
            self.changes[1 + i] = bytes(e.data)
        for i in range(count, self.old_count):
            self.changes.setdefault(1 + i, bytes(BLOCK))
        entries = sorted(b for b in self.changes if b <= count)
        others = sorted(b for b in self.changes if b > count)

        self.file.close()
        with open(path, 'r+b') as f:
            def put(blocks):
                for b in blocks:
                    f.seek(b * BLOCK)
                    f.write(self.changes[b])
                f.flush()
                os.fsync(f.fileno())
                for b in blocks:
                    f.seek(b * BLOCK)
                    if f.read(BLOCK) != self.changes[b]:
                        raise Error('block %d reads back wrong' % b)

            if self.first:
                f.seek(0)
                f.write(self.first)
                f.flush()
                os.fsync(f.fileno())
            if self.blocks > self.old_blocks:
                f.truncate(self.blocks * BLOCK)
            put(others)
            # last entry first: the first one holds the count that the ROM uses
            put(entries[::-1])
            self.changes[0] = bytes(self.block0)
            put([0])


def find_room(disk, want, need, limit, entries):
    """Find blocks for a partition of ours: "want" blocks, or at least "need".
    It must end before block "limit". "entries" is how many entries we'll add
    to the map. Return (start, size, entry to shrink), or None."""
    for e in disk.entries:
        # keep at least a block, as we don't remove entries
        if e.is_free() and min(e.end, disk.blocks) <= limit and e.end <= disk.blocks:
            for size in (want, need):
                if e.size > size:
                    return e.end - size, size, e
    e = disk.map_entry()
    if e and e.end <= limit:
        for spare in (SPARE_ENTRIES, 0):
            free = e.size - len(disk.entries) - entries - spare
            for size in (want, need):
                if free >= size:
                    start = e.end - size
                    if not any(disk.read(start, size)):
                        return start, size, e
    return None


def take_room(disk, room):
    start, size, entry = room
    if entry:
        entry.size -= size
    return start, size


def grow(disk):
    """Add free blocks at the end of the image."""
    count = struct.unpack_from('>I', disk.block0, 4)[0]
    last = max(e.end for e in disk.entries)
    if last > disk.blocks or count > disk.blocks:
        raise Error('the image is shorter than its partitions: can\'t enlarge it')
    for e in disk.entries:
        if e.is_free() and e.end == disk.blocks:
            e.size += GROW_BLOCKS
            break
    else:
        data = mkpicker.map_entry(0, disk.blocks, GROW_BLOCKS, b'Extra', b'Apple_Free', 0)
        disk.entries.append(Entry(data))
    disk.blocks += GROW_BLOCKS
    struct.pack_into('>I', disk.block0, 4, count + GROW_BLOCKS)


def ask(text, question, option):
    if not sys.stdin.isatty():
        raise Error('%s Use %s' % (text, option))
    if input('%s %s? [y/N] ' % (text, question)).strip().lower() not in ('y', 'yes'):
        raise Error('no room for the picker')


def make_room(disk, stage1, others, args):
    """Find room as the options say. Ask before we enlarge the image or move the
    volumes, unless there's an option for it."""
    if args.move:
        return move_layout(disk, stage1, others, args)
    if not args.grow:
        layout = find_layout(disk, stage1, others)
        if layout:
            return layout
    if (disk.blocks + GROW_BLOCKS > STAGE1_LIMIT
            and not find_room(disk, stage1, stage1, STAGE1_LIMIT, 2)):
        # new blocks at the end would be too far for the ROM
        if args.in_place:
            raise Error('there is no room for the picker in the first 1 GB of this disk, and we can\'t'
                        ' move volumes in place: give an output image')
        ask('There is no room for the picker in the first 1 GB of this disk.',
            'Move the volumes by 1 MB in the new image', '--move to move the volumes by 1 MB')
        return move_layout(disk, stage1, others, args)
    if not args.grow:
        ask('There is no room for the picker on this disk.',
            'Enlarge the image by 1 MB', '--grow to enlarge the image by 1 MB')
    return grow_layout(disk, stage1, others)


def find_layout(disk, stage1, others):
    """Find room for stage 1 and for the other blocks, together if possible.
    Return a list of one or two rooms, or None."""
    total = stage1 + others
    room = find_room(disk, total + SPARE_BLOCKS, total, STAGE1_LIMIT, 1)
    if room:
        return [room]
    room1 = find_room(disk, stage1 + 1, stage1, STAGE1_LIMIT, 2)
    if not room1:
        return None
    room1[2].size -= room1[1]           # find_room mustn't see these blocks again
    room2 = find_room(disk, others + SPARE_BLOCKS, others, disk.blocks, 2)
    room1[2].size += room1[1]
    return [room1, room2] if room2 else None


def install(disk, driver, args):
    if disk.is_picker_disk():
        raise Error('this disk only contains the picker: make a new one with mkpicker.py')
    index = disk.boot_driver()
    if index is None:
        raise Error('this disk has no Mac SCSI driver, so no Mac can start up from it')
    old = disk.drivers[index]
    old_entry = disk.entry_at(old[0])
    # HD SC Setup didn't always give the driver an entry. The ROM loads it anyway
    old_type = old_entry.type if old_entry else 'Apple_Driver'
    if not old_type.startswith('Apple_Driver'):
        raise Error('the driver at block %d is in a partition of type %s' % (old[0], old_type))
    if old_entry and old_entry.get(96) > old[1] * BLOCK:
        raise Error('the driver at block %d is larger than its entry in block 0' % old[0])

    stage1 = mkpicker.stage1_blocks(driver)
    stage2 = (len(driver) + BLOCK - 1) // BLOCK - stage1
    others = stage2 + (LOG_BLOCKS if args.log else 0)

    if disk.spare_entries() < 1:
        raise Error('the partition map is full')
    rooms = [take_room(disk, room) for room in make_room(disk, stage1, others, args)]
    start1, size1 = rooms[0]
    if start1 + stage1 > STAGE1_LIMIT:
        raise Error('no room for stage 1 in the first 1 GB of the disk')
    start2 = rooms[1][0] if len(rooms) > 1 else start1 + stage1
    log = start2 + stage2 if args.log else 0
    mkpicker.configure(driver, args, start2, log)

    # the ROM picks our entry point from the type, so use the same as the driver
    code = driver[:mkpicker.stage1_size(driver)]
    e = Entry(mkpicker.map_entry(0, start1, size1, b'Macintosh', old_type.encode('mac_roman'),
                                 STATUS_DRIVER, (len(code), mkpicker.checksum(code))))
    e.data[PAD:PAD + 4] = SIGNATURE
    disk.entries.append(e)
    if len(rooms) > 1:
        e = Entry(mkpicker.map_entry(0, start2, rooms[1][1], b'BootPicker', DATA_TYPE, STATUS_DATA))
        e.data[PAD:PAD + 4] = SIGNATURE2
        disk.entries.append(e)
    if disk.spare_entries() < 0:
        raise Error('the partition map is full')

    for start, size in rooms:
        disk.write(start, bytes(size * BLOCK))
    disk.write(start1, driver[:stage1 * BLOCK])
    disk.write(start2, driver[stage1 * BLOCK:])

    drivers = [list(d) for d in disk.drivers]
    drivers[index][2] = TYPE_CHAINED
    drivers.insert(index, [start1, stage1, TYPE_MAC])
    disk.set_drivers(drivers)


def grow_layout(disk, stage1, others):
    """Enlarge the image. Keep stage 1 near the start of the disk if possible,
    as the ROM can't load it from past 1 GB."""
    grow(disk)
    e = disk.map_entry()
    end = next(e for e in disk.entries if e.is_free() and e.end == disk.blocks)
    room2 = (end.end - others - SPARE_BLOCKS, others + SPARE_BLOCKS, end)
    room1 = find_room(disk, stage1 + 1, stage1, STAGE1_LIMIT, 2)
    if room1 and room1[2] is not end:
        return [room1, room2]
    total = stage1 + others + SPARE_BLOCKS
    if disk.blocks <= STAGE1_LIMIT:
        return [(end.end - total, total, end)]
    raise Error('no room for stage 1 in the first 1 GB of the disk')


def move_layout(disk, stage1, others, args):
    """Insert blocks after everything that we can't move, and before the volumes
    that follow."""
    if args.in_place:
        raise Error('can\'t move volumes in place: give an output image')
    fixed = [(e.end, 'partition %d (%s)' % (i + 1, e.type))
             for i, e in enumerate(disk.entries) if e.size and not e.is_movable()]
    fixed += [(d[0] + d[1], 'the driver at block %d' % d[0]) for d in disk.drivers]
    end, what = max(fixed)
    end = max(end, 1 + len(disk.entries))
    if any(e.start < end < e.end for e in disk.entries if e.is_movable()):
        raise Error('damaged partition map: partitions overlap')
    starts = [e.start for e in disk.entries if e.size and e.start >= end]
    if not starts:
        raise Error('there are no volumes to move after %s' % what)
    start = min(starts)
    total = stage1 + others + SPARE_BLOCKS
    if start + total > STAGE1_LIMIT:
        raise Error('no room for stage 1 in the first 1 GB of the disk, and we can\'t move %s' % what)

    # insert() moves the partitions, not our own entries
    spare = disk.spare_entries()
    disk.insert(start, GROW_BLOCKS)
    if spare < 2:
        return [(start, GROW_BLOCKS, None)]
    data = mkpicker.map_entry(0, start + total, GROW_BLOCKS - total, b'Extra', b'Apple_Free', 0)
    disk.entries.append(Entry(data))
    return [(start, total, None)]


def remove(disk):
    """Undo install(). An image that we enlarged keeps its size, and the volumes
    that we moved stay there."""
    if disk.is_installed():
        index = disk.boot_driver()
        drivers = [list(d) for d in disk.drivers]
        for d in drivers[index + 1:]:
            if d[2] == TYPE_CHAINED:
                d[2] = TYPE_MAC
                break
        else:
            raise Error('no driver after ours in block 0')
        del drivers[index]
        disk.set_drivers(drivers)
        disk.first = bytes(disk.block0)
    elif not disk.ours():
        raise Error('the picker is not installed on this disk')

    # if another tool replaced block 0, only our partitions are left
    for e in disk.ours():
        if any(d[0] == e.start for d in disk.drivers):
            raise Error('another driver uses our partition')
        disk.write(e.start, bytes(e.size * BLOCK))
        for other in disk.entries:
            if other.end == e.start and (other.is_free() or other is disk.map_entry()):
                other.size += e.size
                disk.entries.remove(e)
                break
            if other.start == e.end and other.is_free():
                other.start = e.start
                other.size += e.size
                disk.entries.remove(e)
                break
        else:
            free = mkpicker.map_entry(0, e.start, e.size, b'Extra', b'Apple_Free', 0)
            e.data[:] = free


def read_settings(disk):
    """Our settings on a disk that has the picker: flags, autoID, autoIndex, mode, log"""
    start, size, kind = disk.drivers[disk.boot_driver()]
    data = disk.read(start, size)
    config = struct.unpack_from('>H', data, mkpicker.CONFIG_FIELD)[0]
    if data[config:config + 4] != b'BPCF':
        raise Error('the settings of the installed picker are damaged')
    flags, auto_id, auto_index, log = struct.unpack_from('>BBhI', data, config + 4)
    return flags, auto_id, auto_index, data[config + mkpicker.BUILT_MODES + 1], log


def keep_settings(disk, args):
    """Take the settings of the installed picker for "update"."""
    flags, auto_id, auto_index, mode, log = read_settings(disk)
    args.always_show = bool(flags & mkpicker.CFG_ALWAYS_SHOW)
    args.set_pram = bool(flags & mkpicker.CFG_SET_PRAM)
    args.no_driveq = bool(flags & mkpicker.CFG_NO_DRIVEQ)
    args.no_bootmask = bool(flags & mkpicker.CFG_NO_BOOTMASK)
    args.auto = None
    if flags & mkpicker.CFG_AUTO_CHOOSE:
        args.auto = '%s:%d' % ('drive' if auto_id == mkpicker.AUTO_DRIVE else auto_id, auto_index)
    args.mode = next((name for name in mkpicker.MODES if mkpicker.MODES[name] == mode), None)
    args.log = log != 0


def show(disk):
    print('%s: %d blocks (%d MB)' % (disk.path, disk.blocks, disk.blocks // 2048))
    print('\nDrivers in block 0:')
    boot = disk.boot_driver()
    for i, (start, size, kind) in enumerate(disk.drivers):
        what = {TYPE_MAC: 'Mac SCSI', TYPE_CHAINED: 'Mac SCSI, chained'}.get(kind, 'type %d' % kind)
        print('  block %-8d %4d blocks  %s%s' % (start, size, what, '  <- the ROM loads this' if i == boot else ''))
    print('\nPartitions (the map has room for %d more):' % max(disk.spare_entries(), 0))
    for i, e in enumerate(disk.entries):
        print('  %2d  block %-8d %8d blocks  %-20s %s%s' % (
            i + 1, e.start, e.size, e.type, e.name, '  <- MacBootPicker' if e.is_ours() else ''))
    print()
    if disk.is_installed():
        print('MacBootPicker is installed.')
    elif disk.is_picker_disk():
        print('This disk only contains MacBootPicker.')
    elif disk.ours():
        print('MacBootPicker was installed, but another tool replaced its driver.')
    else:
        print('MacBootPicker is not installed.')


def open_output(args):
    """Return the path to change, after making a copy if needed."""
    if args.in_place:
        if args.output:
            raise Error('give an output image or --in-place, not both')
        return args.image
    if not args.output:
        raise Error('give an output image, or --in-place to change this one')
    if os.path.exists(args.output):
        raise Error('%s already exists' % args.output)
    return args.output


def main():
    p = argparse.ArgumentParser(description='Install MacBootPicker on a disk image that has its own driver')
    sub = p.add_subparsers(dest='action', required=True, metavar='show | install | update | remove')
    for action, text in (('show', 'list the drivers and partitions'),
                         ('install', 'add the picker'),
                         ('update', 'replace the picker by another version, and keep its settings'
                          ' unless you give new ones'),
                         ('remove', 'remove the picker')):
        q = sub.add_parser(action, help=text, description=text)
        q.add_argument('image', help='disk image')
        if action == 'show':
            continue
        q.add_argument('output', nargs='?', help='image to create')
        q.add_argument('--in-place', action='store_true', help='change the image instead of creating one')
        if action != 'remove':
            q.add_argument('--driver', default=DEFAULT_DRIVER, help='Picker.bin, or a picker disk image'
                           ' (default: build/Picker.bin)')
            q.add_argument('--grow', action='store_true',
                           help='enlarge the image by 1 MB, even if there is room for the picker')
            q.add_argument('--move', action='store_true',
                           help='insert 1 MB before the volumes, even if there is room for the picker.'
                           ' This moves the HFS and Unix partitions')
            mkpicker.add_options(q)
    args = p.parse_args()

    created = None
    try:
        disk = Disk(args.image)
        if args.action == 'show':
            show(disk)
            return
        if args.action != 'remove':
            driver = mkpicker.load_driver(args.driver)
        if args.action == 'install' and disk.is_installed():
            raise Error('the picker is already installed: use update')
        if args.action == 'update':
            if not disk.is_installed():
                raise Error('the picker is not installed on this disk')
            if not (args.always_show or args.auto or args.set_pram or args.no_driveq
                    or args.no_bootmask or args.mode or args.log):
                keep_settings(disk, args)
        if args.action != 'install' or disk.ours():
            remove(disk)
        if args.action != 'remove':
            install(disk, driver, args)
        path = open_output(args)
        if not args.in_place:
            created = path
            disk.copy(path)
        disk.commit(path)
        created = None
        print('%s: %s done' % (path, args.action))
        if disk.inserted:
            print('The image is now %d MB. The volumes after block %d moved by %d blocks.' % (
                disk.blocks // 2048, disk.inserted[0], disk.inserted[1]))
        elif disk.blocks > disk.old_blocks:
            print('The image is now %d MB. Its new blocks start at block %d.' % (
                disk.blocks // 2048, disk.old_blocks))
            if disk.blocks > STAGE1_LIMIT:
                print('Part of the picker is past 1 GB. Very old disks can\'t read that far, but '
                      'BlueSCSI and emulators can.')
    except (Error, OSError) as e:
        if created:
            os.remove(created)
        sys.exit('install.py: %s' % e)


if __name__ == '__main__':
    main()
