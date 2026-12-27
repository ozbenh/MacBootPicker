# MacBootPicker

[![GitHub release](https://img.shields.io/github/v/release/ozbenh/MacBootPicker)](https://github.com/ozbenh/MacBootPicker/releases/latest)

A startup disk menu for old Macs masquerading as a SCSI driver.

Written for use with BlueSCSI or equivalent but should work anywhere,
on actual hard disks, on emulators...

![App Screenshot](./assets/menu.png)

## Usage

The Picker can be used as a standalone SCSI disk, or installed into an existing
disk.

### Standalone (the easiest)

Download `picker.img` from the [latest release](https://github.com/ozbenh/MacBootPicker/releases/latest).

Install it as your last SCSI disk image on your BlueSCSI (or equivalent).

For example: `HD6.hda`

### On an existing disk

Download `picker.img` and `tools.tgz` from the [latest release](https://github.com/ozbenh/MacBootPicker/releases/latest),
extract `tools.tgz` in the same folder, and install the picker on a disk image (you
need Python 3):

    python3 tools/install.py install disk.img new.img --driver picker.img

(Or use `--in-place` to change the source image itself)

The picker also loads the disk's own driver. See [Installer details](#installer-details)
for more options.

### Running it

During boot, hold the Option key (On the Mac Plus, you might have to wait until
the beep and start pressing it at that point).

You can also hold B instead, for alternative ROMs that already use Option, such as
GT2ROM.

You then get a boot selector of the volumes of every drive: SCSI disks and their
volumes, floppies, HD20s, and the drives of any other driver loaded at that point.

Use the mouse or the arrow keys (or tab/shift-tab) & enter to select and boot
from a volume; a double-click boots it too. The selection starts on a bootable
floppy if one is present, else on the default startup volume, marked with a dot.

Rescan (or R) reads every drive again.

**Note:** An HD20 that isn't ready, such as one without an image in Snow, takes
up to around 20 seconds to fail each read, which can delay the display of the
menu on those machines.

From the Mac SE onwards, Space (or a click left of the volume, where the dot
goes) makes the selected volume the default in PRAM for the next boots.

**Note:** With some disk drivers (Apple HD SC Setup, LIDO, Silverlining), most
Macs only remember the disk, not the volume, and boot its first one. The dot shows
the volume that will boot. On Power Macs, some of these drivers also make the ROM
wait some 20 seconds more at each boot.

**Note:** The "?" disk can show briefly before the menu, always on the Mac Plus.

## Installer details

| Command | |
|---|---|
| `show` | lists the drivers and partitions of an image |
| `install` | adds the picker |
| `update` | replaces it by another version, and keeps its options |
| `remove` | removes it |

| Option | |
|---|---|
| `--driver FILE` | the picker to install: `picker.img` or `Picker.bin` (default: `build/Picker.bin`) |
| `--in-place` | changes the image itself, instead of writing a new one |
| `--grow` | enlarges the image by 1MB, even if there is room for the picker |
| `--move` | makes room by moving the HFS and Unix partitions by 1MB, even if there is room (not with `--in-place`) |

`install` and `update` also take the options of `mkpicker.py`, see [Modes](#modes).

To find "room" for the picker, the installer uses a number of strategies, and if
they all fail, it offers to enlarge the image by 1MB, trying to move HFS or Unix
partitions up to "make room" if necessary.

The basic strategies are:
- Take the end of a free partition (`Apple_Free`). The ROM can only load drivers below
1GB, so this only works if the disk has one below that limit.
- Shrink the partition map itself. It's usually 63 blocks and only a handful tend
to be used. The full picker needs about 31 at the time of this writing.
- If that still doesn't fit, try to put Stage 1 first in one "chunk" and Stage 2
in another one.

**Note:** Updating the disk's driver using Apple or 3rd party tools, or formatting
the disk, can (and probably will) remove the picker.

The picker on CD images is not supported yet.

## Building

You will need [Retro68](https://github.com/autc04/Retro68) and Python 3.

    make RETRO68=.../Retro68-build/toolchain

This produces this 2MB image: `build/picker.img`

### Extra build options ###

To keep the MacsBug function names in the code (they take some memory):

    make MACSBUG=1

This is mostly pointless though as MacsBug loads way after us.

There are other options to enable different modes of operation, see below.

### Modes ###

MacBootPicker operates as a fake SCSI hard disk driver on a SCSI disk.

It gets loaded by the ROM at boot during SCSI discovery, and can operate in three
different ways depending on how it's built. These are various iterations of the
mechanism during development, I kept them all around in case we hit corner cases
where one works better than the other. I will eventually remove the ones other
than the default if it proves stable long term.


- **ReadHookMode** (the default) patches the _Read trap, and shows the menu once the
ROM has loaded all drivers and starts to boot. This has proven to be the most reliable
across the board in my (albeit limited) testing. The patch is removed before booting.

- **FakeDriveMode** also waits for the ROM to boot, but it installs a driver for an
extra fake drive at the head of the drive queue instead. This is in some ways nicer,
but hits a few limitations. Notably, on the SE and newer, the ROM will boot a PRAM
default device that has a drive number above 15 before our fake drive, so things won't
work with too many volumes. On some models (LC, Quadra 800), a bootable floppy also boots
before it, without the menu. The mechanism is also slightly more complex.

- **ImmediateMode** is older and simpler: it shows the menu as soon as the ROM loads
our driver (from the highest SCSI ID to the lowest, hence the suggestion to use ID 6).
It only lists (and works with) SCSI disks. It can be flaky at identifying partitions
though: it goes by their size and order, and can mix up two partitions of the same
size if the disk's driver adds them in an order of its own.

Only ReadHookMode is built by default. You can choose which ones to build:

    make READ_HOOK_MODE=1 FAKE_DRIVE_MODE=1 IMMEDIATE_MODE=1

Once the binaries are built, `tools/mkpicker.py` can be used to customize the images:

    python3 tools/mkpicker.py build/Picker.bin picker.img --log

| Option | |
|---|---|
| `--log` | writes a log back to blocks 128-131 of the picker disk (with `install.py`: right after the picker) |
| `--always-show` | shows the menu without holding a key |
| `--mode read-hook`, `--mode fake-drive`, `--mode immediate` | chooses the mode if several are built (default: the first one built, in this order) |
| `--auto ID:PART` | tests: chooses HFS partition PART (from 0) of SCSI ID, no menu |
| `--auto drive:N` | tests: chooses drive N of the drive queue, any driver (a floppy: 1 or 2) |
| `--auto` with `--always-show` | tests: the menu moves its selection to that volume, a row every 2 s, and chooses it |
| `--set-pram` | tests: `--auto` also makes its choice the default startup volume, as Space does |
| `--no-driveq`, `--no-bootmask` | tests: without one of the internal selection mechanisms (`--no-driveq`: ImmediateMode only) |

`tools/install.py` takes the same options, and uses `build/Picker.bin` by default.

To read the log of a picker disk image:

    dd if=picker.img bs=512 skip=128 count=4 status=none | tr -d '\0' | tr '\r' '\n'

## Changelog

### 1.1 - 2026-12-27
 - Add support for chain loading and an installer script
 - Work around bugs on Mac Plus with Apple CD driver
 - Don't request more INQUIRY data than a disk provides

### 1.0 - 2026-12-26
 - Initial release

## TODO

* Test test test ...
* ATA support (ATA drives are detected by the picker already, but it needs to be loaded from a SCSI one).
* Ability to chain load a CD-ROM driver -> enable CD booting on machines where the ROM can't
* Control BlueSCSI CD changer to select boot CD
* Other BlueSCSI specific goodies ?
* Add an installer that runs on the Mac, for real disks
* Dig into HFS and select blessed system folder ?
* ....

## Use of AI

AI is a tool. It doesn't replace human judgment. I welcome its use for contributions
but the submitter takes full ownership of the code and/or its defects and needs to show
full understanding of what is contributed.

I used AI myself in developing MacBootPicker. A bulk of the mechanisms originate in code
I wrote almost 30 years ago, but bringing things up in Retro68, testing across models
in emulators, and various experiments that led to the current implementation were AI driven,
the code in its current form is a mix of code I wrote, code Claude wrote, and code Claude
wrote but I had it heavily reworked until it's pretty much what I would have written.
Most of the Python installer is Claude's work.

## License

GPL version 2 or later, see [LICENSE](LICENSE).
