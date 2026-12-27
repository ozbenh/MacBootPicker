# SPDX-License-Identifier: GPL-2.0-or-later

# RETRO68 is the Retro68 toolchain folder
#
# Note: Only its compiler, assembler and linker are used,
# none of the runtime is used or linked in.

RETRO68 ?= $(HOME)/hackplace/macfoo/Retro68-build/toolchain
PREFIX = $(RETRO68)/bin/m68k-apple-macos-
CC = $(PREFIX)gcc
LD = $(RETRO68)/m68k-apple-macos/bin/ld.real
OBJCOPY = $(PREFIX)objcopy

export TMPDIR ?= /var/tmp

# Modes to build in, 1 or 0 (see README.md). mkpicker.py --mode picks one.
READ_HOOK_MODE ?= 1
FAKE_DRIVE_MODE ?= 0
IMMEDIATE_MODE ?= 0

ifeq ($(filter 1,$(READ_HOOK_MODE) $(FAKE_DRIVE_MODE) $(IMMEDIATE_MODE)),)
$(error Build at least one mode)
endif

# The menu shows this version. If two disks contain the picker, the newer
# version takes over the hooks.
VERSION_MAJOR ?= 1
VERSION_MINOR ?= 0

# 1 to keep the function names that MacsBug shows. They stay in memory too.
MACSBUG ?= 0

DEFINES = -DkBuildReadHookMode=$(READ_HOOK_MODE) -DkBuildFakeDriveMode=$(FAKE_DRIVE_MODE) \
	-DkBuildImmediateMode=$(IMMEDIATE_MODE) \
	-DkVersionMajor=$(VERSION_MAJOR) -DkVersionMinor=$(VERSION_MINOR)

CFLAGS = -pipe -Os -m68000 -mpcrel -ffreestanding -fno-builtin -ffixed-a5 -fno-inline-functions-called-once \
	-fno-exceptions -fno-asynchronous-unwind-tables -Wall -Wno-multichar -Wno-pointer-sign -fno-strict-aliasing \
	--param=min-pagesize=0 $(DEFINES) $(EXTRA_CFLAGS)
ASFLAGS = -m68000 $(DEFINES) -I$(B)/generated

# gcc always adds the MacsBug names. With a section for each function, they
# get their own sections, which we can remove.
ifneq ($(MACSBUG),1)
CFLAGS += -ffunction-sections
REMOVE_MACSBUG = $(OBJCOPY) -R '.text.*.macsbug' $@
endif

# The two stages are separate binaries. They find each other's entry points
# through their headers (Stage1Header and Stage2Header in Picker.h).
STAGE1_OBJS = Header1.o Loader.o Common.o
STAGE2_OBJS = Header2.o Picker.o Scan.o Menu.o Default.o Log.o SCSI.o Glue.o Util.o Common.o

# The files of each mode
ifneq ($(filter 1,$(READ_HOOK_MODE) $(FAKE_DRIVE_MODE)),)
STAGE1_OBJS += Stub.o StubGlue.o
STAGE2_OBJS += Hook.o
endif
ifeq ($(READ_HOOK_MODE),1)
STAGE2_OBJS += ReadHook.o
endif
ifeq ($(FAKE_DRIVE_MODE),1)
STAGE2_OBJS += FakeDrive.o
endif
ifeq ($(IMMEDIATE_MODE),1)
STAGE2_OBJS += Immediate.o
endif
B = build

IMAGE_SIZE_MB ?= 2

all: $(B)/picker.img

# Rebuild everything when the flags change
$(B)/flags: FORCE | $(B)
	@echo '$(CFLAGS)' | cmp -s - $@ || echo '$(CFLAGS)' > $@

$(B)/image-size: FORCE | $(B)
	@echo '$(IMAGE_SIZE_MB)' | cmp -s - $@ || echo '$(IMAGE_SIZE_MB)' > $@

$(B)/%.o: src/%.c src/Picker.h src/SCSI.h $(B)/flags | $(B)
	$(CC) $(CFLAGS) $(ART_CFLAGS) -c $< -o $@
	$(REMOVE_MACSBUG)

# Icons, cursor and logo, drawn as text
ART = $(wildcard art/*.txt art/*/*.txt)

$(B)/Menu.o $(B)/Scan.o $(B)/Immediate.o: $(B)/generated/artwork.h
$(B)/Menu.o $(B)/Scan.o $(B)/Immediate.o: ART_CFLAGS = -I$(B)/generated

$(B)/generated/artwork.h: tools/mkart.py $(ART)
	mkdir -p $(@D)
	python3 tools/mkart.py -o $@ $(ART)

# Sizes and offsets of C structures, for the assembly files
$(B)/generated/offsets.h: src/Offsets.c src/Picker.h $(B)/flags
	mkdir -p $(@D)
	$(CC) $(CFLAGS) -S $< -o $(B)/Offsets.s
	sed -n 's/^->/#define /p' $(B)/Offsets.s > $@

# .S files go through the C preprocessor, to include Picker.h
$(B)/%.o: src/%.S src/Picker.h $(B)/generated/offsets.h $(B)/flags | $(B)
	$(CC) $(ASFLAGS) -c $< -o $@

$(B)/Stage1.bin: $(addprefix $(B)/,$(STAGE1_OBJS))
$(B)/Stage2.bin: $(addprefix $(B)/,$(STAGE2_OBJS))

# The binary of stage 1 contains its zeroed globals, as the ROM doesn't clear them. Stage 1 clears
# those of stage 2, so we don't store them.
$(B)/Stage1.bin: BINFLAGS = --set-section-flags .bss=alloc,load,contents

# Trick: We link twice, at two different addresess, and compare the result. Any difference means
# we have relocs which we shouldn't.
$(B)/Stage1.bin $(B)/Stage2.bin: $(B)/%.bin: src/Picker.ld
	$(LD) --no-warn-rwx-segments -T src/Picker.ld --defsym BASE=0 -Map $(B)/$*.map -o $(B)/$*.elf $(filter %.o,$^)
	$(LD) --no-warn-rwx-segments -T src/Picker.ld --defsym BASE=0x10000 -o $(B)/$*-10000.elf $(filter %.o,$^)
	$(OBJCOPY) -O binary $(BINFLAGS) $(B)/$*.elf $@
	$(OBJCOPY) -O binary $(BINFLAGS) $(B)/$*-10000.elf $(B)/$*-10000.bin
	cmp $@ $(B)/$*-10000.bin
	@echo "$*.bin: $$(stat -c %s $@) bytes"

# The whole driver: stage 1, padded to a disk block, then stage 2
$(B)/Picker.bin: $(B)/Stage1.bin $(B)/Stage2.bin
	dd if=$(B)/Stage1.bin of=$@ bs=512 conv=sync status=none
	cat $(B)/Stage2.bin >> $@

$(B)/picker.img: $(B)/Picker.bin tools/mkpicker.py $(B)/image-size
	python3 tools/mkpicker.py $(B)/Picker.bin $@ --size-mb $(IMAGE_SIZE_MB)

$(B):
	mkdir -p $(B)

clean:
	rm -rf $(B)

# Delete a binary if the check above fails, or the next make would use it
.DELETE_ON_ERROR:

.PHONY: all clean FORCE
