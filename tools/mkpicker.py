#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Build a MacBootPicker disk image: Picker.bin as the SCSI driver of a small
disk, to put at SCSI ID 6 (the first ID the ROM loads a driver from).

Layout, in 512-byte blocks:
    0           driver descriptor map, one Mac SCSI driver
    1-63        partition map
    64-127      driver, Apple_Driver43 "Macintosh" (the ROM checks the
                checksum of drivers whose name starts with "Maci"). The ROM
                loads only its stage 1 (size at offset 14), which loads
                stage 2 from the next block on: see src/Loader.c
    128-135     log written by the picker at boot (BootPicker_Log)
    136-end     Apple_HFS: the ROM loads a disk's driver only if the disk
                has one; the picker installs no drive, so it's never mounted

Apple Technote 1189; Inside Macintosh: Devices, "SCSI Manager".
"""

import argparse
import struct
import sys

BLOCK = 512
MAP_START, MAP_BLOCKS = 1, 63
DRIVER_START, DRIVER_BLOCKS = 64, 64
LOG_START, LOG_BLOCKS = 128, 8      # the picker writes the first kLogBlocks (Picker.h)
HFS_START = 136

HEADER_VERSION = 5          # Stage1Header in Picker.h
CONFIG_FIELD = 18           # offset of the offset of PickerConfig
CFG_ALWAYS_SHOW = 0x01
CFG_AUTO_CHOOSE = 0x02
CFG_SET_PRAM = 0x04
CFG_NO_DRIVEQ = 0x08
CFG_NO_BOOTMASK = 0x10
MODES = {'read-hook': 1, 'fake-drive': 2, 'immediate': 4}   # kReadHookMode...
BUILT_MODES = 18            # offset in PickerConfig, followed by the mode to use
STAGE2_SIZE = 20            # offset in PickerConfig of the size of stage 2 in memory
AUTO_DRIVE = 0xFE           # --auto drive:N: drive N of the queue, any driver


def checksum(data):
    """The ROM's 16-bit driver checksum (TN1189, "Driver Checksums")."""
    s = 0
    for b in data[:len(data) & 0xFFFF]:
        s = (s + b) & 0xFFFF
        s = ((s << 1) | (s >> 15)) & 0xFFFF
    return s or 0xFFFF


def map_entry(count, start, size, name, ptype, status, boot=None):
    e = bytearray(BLOCK)
    struct.pack_into('>2sHIII', e, 0, b'PM', 0, count, start, size)
    e[16:16 + len(name)] = name
    e[48:48 + len(ptype)] = ptype
    struct.pack_into('>III', e, 80, 0, size, status)
    if boot:
        size_bytes, cksum = boot
        struct.pack_into('>IIIIIII', e, 92, 0, size_bytes, 0, 0, 0, 0, cksum)
        e[120:125] = b'68000'
    return e


def configure(driver, args, stage2_start, log_block):
    """Fill the settings (PickerConfig in Picker.h) of the driver."""
    config = struct.unpack_from('>H', driver, CONFIG_FIELD)[0]
    if driver[config:config + 4] != b'BPCF':
        sys.exit('no BPCF settings at offset %d of the driver' % config)
    flags = 0
    auto_id, auto_index = 0, 0
    if args.always_show:
        flags |= CFG_ALWAYS_SHOW
    if args.auto:
        flags |= CFG_AUTO_CHOOSE
        what, index = args.auto.split(':')
        auto_id = AUTO_DRIVE if what == 'drive' else int(what)
        auto_index = int(index)
    if args.set_pram:
        flags |= CFG_SET_PRAM
    if args.no_driveq:
        flags |= CFG_NO_DRIVEQ
    if args.no_bootmask:
        flags |= CFG_NO_BOOTMASK
    built = [name for name in MODES if driver[config + BUILT_MODES] & MODES[name]]
    if not built:
        sys.exit('no mode in this build')
    mode = args.mode or built[0]
    if mode not in built:
        sys.exit('this build has no %s mode, only: %s' % (mode, ', '.join(built)))
    if args.no_driveq and mode != 'immediate':
        sys.exit('--no-driveq is for the immediate mode only')
    driver[config + BUILT_MODES + 1] = MODES[mode]
    stage2_blocks = (len(driver) + BLOCK - 1) // BLOCK - stage1_blocks(driver)
    struct.pack_into('>BBhIIH', driver, config + 4, flags, auto_id, auto_index,
                     log_block, stage2_start, stage2_blocks)
    # stage 1 reads whole blocks, and the globals after them aren't on the disk
    size = struct.unpack_from('>I', driver, stage1_blocks(driver) * BLOCK + 4)[0]
    struct.pack_into('>I', driver, config + STAGE2_SIZE, max(size, stage2_blocks * BLOCK))


def stage1_size(driver):
    return struct.unpack_from('>I', driver, 14)[0]


def stage1_blocks(driver):
    return (stage1_size(driver) + BLOCK - 1) // BLOCK


def load_driver(path):
    """Read the driver from Picker.bin, or from a picker disk image, and check it."""
    driver = bytearray(open(path, 'rb').read())
    if driver[:2] == b'ER' and driver[DRIVER_START * BLOCK + 4:][:4] == b'BPKR':
        driver = driver[DRIVER_START * BLOCK:]
        config = struct.unpack_from('>H', driver, CONFIG_FIELD)[0]
        stage2_blocks = struct.unpack_from('>H', driver, config + 16)[0]
        driver = driver[:(stage1_blocks(driver) + stage2_blocks) * BLOCK]
    if len(driver) & 1:
        driver.append(0)
    if len(driver) > DRIVER_BLOCKS * BLOCK:
        sys.exit('driver too big: %d bytes' % len(driver))
    if driver[4:8] != b'BPKR':
        sys.exit('%s is not a MacBootPicker driver' % path)
    version = struct.unpack_from('>H', driver, 12)[0]
    if version != HEADER_VERSION:
        sys.exit('driver header version %d, expected %d' % (version, HEADER_VERSION))
    stage1 = stage1_size(driver)
    if stage1 == 0 or stage1 & 1 or driver[stage1_blocks(driver) * BLOCK:][:4] != b'BPK2':
        sys.exit('no stage 2 after stage 1 (%d bytes)' % stage1)
    return driver


def add_options(p):
    """The options that configure() needs."""
    p.add_argument('--always-show', action='store_true', help='show the menu without holding a key')
    p.add_argument('--auto', metavar='ID:PART',
                   help='tests: choose HFS partition PART (from 0) of SCSI ID, no menu; or'
                   ' drive:N, drive N of the queue (boot-time menu: a floppy is drive 1)')
    p.add_argument('--set-pram', action='store_true',
                   help='tests: also set the PRAM default startup device (it stays)')
    p.add_argument('--no-driveq', action='store_true', help='tests, immediate mode only: no drive queue steering')
    p.add_argument('--no-bootmask', action='store_true', help='tests: no BootMask steering')
    p.add_argument('--mode', choices=list(MODES),
                   help='how to show the menu, among the modes in this build (default: the first'
                   ' one of this list)')
    p.add_argument('--log', action='store_true', help='write a boot log on the disk')


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('driver', help='Picker.bin')
    p.add_argument('image', help='disk image to write')
    p.add_argument('--size-mb', type=int, default=2)
    add_options(p)
    args = p.parse_args()

    driver = load_driver(args.driver)
    stage1 = stage1_size(driver)
    configure(driver, args, DRIVER_START + stage1_blocks(driver), LOG_START if args.log else 0)

    blocks = args.size_mb * 1024 * 1024 // BLOCK
    img = bytearray(blocks * BLOCK)

    # driver descriptor map
    struct.pack_into('>2sHIHHIH', img, 0, b'ER', BLOCK, blocks, 1, 1, 0, 1)
    struct.pack_into('>IHH', img, 18, DRIVER_START, stage1_blocks(driver), 1)

    entries = [
        (MAP_START, MAP_BLOCKS, b'Apple', b'Apple_partition_map', 0x37, None),
        (DRIVER_START, DRIVER_BLOCKS, b'Macintosh', b'Apple_Driver43', 0x7F,
         (stage1, checksum(driver[:stage1]))),
        (LOG_START, LOG_BLOCKS, b'BootPicker log', b'BootPicker_Log', 0x37, None),
        (HFS_START, blocks - HFS_START, b'BootPicker', b'Apple_HFS', 0x37, None),
    ]
    for i, (start, size, name, ptype, status, boot) in enumerate(entries):
        e = map_entry(len(entries), start, size, name, ptype, status, boot)
        img[(MAP_START + i) * BLOCK:(MAP_START + i + 1) * BLOCK] = e

    img[DRIVER_START * BLOCK:DRIVER_START * BLOCK + len(driver)] = driver
    open(args.image, 'wb').write(img)
    print('%s: %d blocks, driver %d bytes, stage 1 %d bytes, checksum %04X' % (
        args.image, blocks, len(driver), stage1, checksum(driver[:stage1])))


if __name__ == '__main__':
    main()
