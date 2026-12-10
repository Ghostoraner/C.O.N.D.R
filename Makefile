CXX     := $(shell command -v x86_64-elf-g++ 2>/dev/null || command -v g++)
CC      := $(shell command -v x86_64-elf-gcc 2>/dev/null || command -v gcc)
PYTHON  ?= python3
LD      := $(shell command -v x86_64-elf-ld 2>/dev/null || command -v ld)
AS      := nasm
ISO_TOOL := $(shell command -v xorriso 2>/dev/null || command -v genisoimage 2>/dev/null)

ifeq ($(notdir $(ISO_TOOL)),xorriso)
ISO_ARGS := -as mkisofs -R -r -J \
	-b boot/limine/limine-bios-cd.bin \
	-no-emul-boot -boot-load-size 4 -boot-info-table \
	-hfsplus -apm-block-size 2048 \
	--efi-boot boot/limine/limine-uefi-cd.bin \
	-efi-boot-part --efi-boot-image --protective-msdos-label
else
ISO_ARGS := -R -r -J \
	-b boot/limine/limine-bios-cd.bin \
	-no-emul-boot -boot-load-size 4 -boot-info-table \
	-eltorito-alt-boot -eltorito-platform 0xEF \
	-b boot/limine/limine-uefi-cd.bin -no-emul-boot
endif

BUILD   := build
KERNEL  := $(BUILD)/condr.elf
PRE_KERNEL := $(BUILD)/condr.pre.elf
ISO     := $(BUILD)/condr.iso
USB_ISO := $(BUILD)/condr-usb.iso
LIMINE_DIR := limine
LIMINE_BIN := $(LIMINE_DIR)/limine

CXXFLAGS := \
	-std=c++23 -O2 -g -fno-omit-frame-pointer \
	-ffreestanding -fno-exceptions -fno-rtti -fno-stack-protector \
	-fno-stack-check -fno-PIC -fno-pie -fno-lto \
	-mno-red-zone -mcmodel=kernel \
	-mno-80387 -mno-mmx -mno-sse -mno-sse2 \
	-Wall -Wextra -Wno-unused-parameter \
	-Ikernel -Ikernel/include -Iinclude

ASFLAGS  := -f elf64 -g -F dwarf -Iinclude

LDFLAGS  := \
	-nostdlib -static -z max-page-size=0x1000 -z noexecstack \
	-T kernel/linker.ld

# Flags for user-mode ELF images. noexecstack marks the GNU stack
# non-executable, so no objcopy post-processing is needed.
USER_LDFLAGS := -nostdlib -static -z noexecstack -T user/linker.ld

CXX_SRC := $(shell find kernel -name '*.cpp')
ASM_SRC := $(shell find kernel -name '*.asm')
FONT_SRC := kernel/drivers/video/font12x22.bin
USER_ELF := $(BUILD)/user/demo.elf
USER_OBJ := $(BUILD)/user/demo.elf.o
KBD_ELF := $(BUILD)/user/kbd_demo.elf
KBD_OBJ := $(BUILD)/user/kbd_demo.elf.o
ARGS_ELF := $(BUILD)/user/args.elf
ARGS_OBJ := $(BUILD)/user/args.elf.o
MEM_ELF := $(BUILD)/user/mem.elf
MEM_OBJ := $(BUILD)/user/mem.elf.o
EXEC_ELF := $(BUILD)/user/exec.elf
EXEC_OBJ := $(BUILD)/user/exec.elf.o
FDS_ELF := $(BUILD)/user/fds.elf
FDS_OBJ := $(BUILD)/user/fds.elf.o
SYSRET_BAD_ELF := $(BUILD)/user/sysret_bad.elf
SYSRET_BAD_OBJ := $(BUILD)/user/sysret_bad.elf.o
REGS_ELF := $(BUILD)/user/regs.elf
REGS_OBJ := $(BUILD)/user/regs.elf.o
SIGNAL_ELF := $(BUILD)/user/signal.elf
SIGNAL_OBJ := $(BUILD)/user/signal.elf.o
SIG_TARGET_ELF := $(BUILD)/user/sig_target.elf
SIG_TARGET_OBJ := $(BUILD)/user/sig_target.elf.o
DF_ELF := $(BUILD)/user/df.elf
DF_OBJ := $(BUILD)/user/df.elf.o
INT80_BAD_ELF := $(BUILD)/user/int80_bad.elf
INT80_BAD_OBJ := $(BUILD)/user/int80_bad.elf.o
READ_GUARD_ELF := $(BUILD)/user/read_guard.elf
READ_GUARD_OBJ := $(BUILD)/user/read_guard.elf.o
BASE_OBJ := $(CXX_SRC:%.cpp=$(BUILD)/%.o) $(ASM_SRC:%.asm=$(BUILD)/%.o) $(BUILD)/$(FONT_SRC).o $(USER_OBJ) $(KBD_OBJ) $(ARGS_OBJ) $(MEM_OBJ) $(EXEC_OBJ) $(FDS_OBJ) $(SYSRET_BAD_OBJ) $(REGS_OBJ) $(SIGNAL_OBJ) $(SIG_TARGET_OBJ) $(DF_OBJ) $(INT80_BAD_OBJ) $(READ_GUARD_OBJ)
SYMBOL_SRC := $(BUILD)/generated/kernel_symbols.cpp
SYMBOL_OBJ := $(BUILD)/generated/kernel_symbols.o
DEPS    := $(CXX_SRC:%.cpp=$(BUILD)/%.d)

.PHONY: all kernel iso usb-iso run debug test abi-check clean distclean limine

all: kernel

kernel: $(KERNEL)

$(PRE_KERNEL): $(BASE_OBJ) kernel/linker.ld
	@mkdir -p $(dir $@)
	$(LD) $(LDFLAGS) -o $@ $(BASE_OBJ)

$(SYMBOL_SRC): $(PRE_KERNEL) scripts/gen-symbols.py
	@mkdir -p $(dir $@)
	$(PYTHON) scripts/gen-symbols.py $< $@

$(SYMBOL_OBJ): $(SYMBOL_SRC)
	@mkdir -p $(dir $@)
	@$(CXX) $(CXXFLAGS) -c $< -o $@
	@echo "  CXX   $<"

$(KERNEL): $(BASE_OBJ) $(SYMBOL_OBJ) kernel/linker.ld
	@mkdir -p $(dir $@)
	$(LD) $(LDFLAGS) -o $@ $(BASE_OBJ) $(SYMBOL_OBJ)
	@echo "  LD    $@"

$(BUILD)/%.o: %.cpp
	@mkdir -p $(dir $@)
	@$(CXX) $(CXXFLAGS) -MMD -MP -c $< -o $@
	@echo "  CXX   $<"

# Also builds user/*.asm into build/user/*.o
$(BUILD)/%.o: %.asm include/condr/syscall.inc
	@mkdir -p $(dir $@)
	@$(AS) $(ASFLAGS) $< -o $@
	@echo "  AS    $<"

$(BUILD)/%.bin.o: %.bin
	@mkdir -p $(dir $@)
	@$(LD) -r -b binary -z noexecstack -o $@ $<
	@echo "  BIN   $<"

$(USER_ELF): $(BUILD)/user/demo.o user/linker.ld
	@mkdir -p $(dir $@)
	$(LD) $(USER_LDFLAGS) -o $@ $<

$(USER_OBJ): $(USER_ELF)
	@mkdir -p $(dir $@)
	$(LD) -r -b binary -z noexecstack -o $@ $<

$(KBD_ELF): $(BUILD)/user/kbd_demo.o user/linker.ld
	@mkdir -p $(dir $@)
	$(LD) $(USER_LDFLAGS) -o $@ $<

$(KBD_OBJ): $(KBD_ELF)
	@mkdir -p $(dir $@)
	$(LD) -r -b binary -z noexecstack -o $@ $<

$(ARGS_ELF): $(BUILD)/user/args.o user/linker.ld
	@mkdir -p $(dir $@)
	$(LD) $(USER_LDFLAGS) -o $@ $<

$(ARGS_OBJ): $(ARGS_ELF)
	@mkdir -p $(dir $@)
	$(LD) -r -b binary -z noexecstack -o $@ $<

$(MEM_ELF): $(BUILD)/user/mem.o user/linker.ld
	@mkdir -p $(dir $@)
	$(LD) $(USER_LDFLAGS) -o $@ $<

$(MEM_OBJ): $(MEM_ELF)
	@mkdir -p $(dir $@)
	$(LD) -r -b binary -z noexecstack -o $@ $<

$(EXEC_ELF): $(BUILD)/user/exec.o user/linker.ld
	@mkdir -p $(dir $@)
	$(LD) $(USER_LDFLAGS) -o $@ $<

$(EXEC_OBJ): $(EXEC_ELF)
	@mkdir -p $(dir $@)
	$(LD) -r -b binary -z noexecstack -o $@ $<

$(FDS_ELF): $(BUILD)/user/fds.o user/linker.ld
	@mkdir -p $(dir $@)
	$(LD) $(USER_LDFLAGS) -o $@ $<

$(FDS_OBJ): $(FDS_ELF)
	@mkdir -p $(dir $@)
	$(LD) -r -b binary -z noexecstack -o $@ $<

$(SYSRET_BAD_ELF): $(BUILD)/user/sysret_bad.o user/linker.ld
	@mkdir -p $(dir $@)
	$(LD) $(USER_LDFLAGS) -o $@ $<

$(SYSRET_BAD_OBJ): $(SYSRET_BAD_ELF)
	@mkdir -p $(dir $@)
	$(LD) -r -b binary -z noexecstack -o $@ $<

$(REGS_ELF): $(BUILD)/user/regs.o user/linker.ld
	@mkdir -p $(dir $@)
	$(LD) $(USER_LDFLAGS) -o $@ $<

$(REGS_OBJ): $(REGS_ELF)
	@mkdir -p $(dir $@)
	$(LD) -r -b binary -z noexecstack -o $@ $<

$(SIGNAL_ELF): $(BUILD)/user/signal.o user/linker.ld
	@mkdir -p $(dir $@)
	$(LD) $(USER_LDFLAGS) -o $@ $<

$(SIGNAL_OBJ): $(SIGNAL_ELF)
	@mkdir -p $(dir $@)
	$(LD) -r -b binary -z noexecstack -o $@ $<

$(SIG_TARGET_ELF): $(BUILD)/user/sig_target.o user/linker.ld
	@mkdir -p $(dir $@)
	$(LD) $(USER_LDFLAGS) -o $@ $<

$(SIG_TARGET_OBJ): $(SIG_TARGET_ELF)
	@mkdir -p $(dir $@)
	$(LD) -r -b binary -z noexecstack -o $@ $<

$(DF_ELF): $(BUILD)/user/df.o user/linker.ld
	@mkdir -p $(dir $@)
	$(LD) $(USER_LDFLAGS) -o $@ $<

$(DF_OBJ): $(DF_ELF)
	@mkdir -p $(dir $@)
	$(LD) -r -b binary -z noexecstack -o $@ $<

$(INT80_BAD_ELF): $(BUILD)/user/int80_bad.o user/linker.ld
	@mkdir -p $(dir $@)
	$(LD) $(USER_LDFLAGS) -o $@ $<

$(INT80_BAD_OBJ): $(INT80_BAD_ELF)
	@mkdir -p $(dir $@)
	$(LD) -r -b binary -z noexecstack -o $@ $<

$(READ_GUARD_ELF): $(BUILD)/user/read_guard.o user/linker.ld
	@mkdir -p $(dir $@)
	$(LD) $(USER_LDFLAGS) -o $@ $<

$(READ_GUARD_OBJ): $(READ_GUARD_ELF)
	@mkdir -p $(dir $@)
	$(LD) -r -b binary -z noexecstack -o $@ $<

-include $(DEPS)

$(LIMINE_BIN):
	git clone https://github.com/limine-bootloader/limine.git \
		--branch=v8.x-binary --depth=1 $(LIMINE_DIR)
	$(MAKE) -C $(LIMINE_DIR)

limine: $(LIMINE_BIN)

iso: $(KERNEL) $(LIMINE_BIN)
	@rm -rf $(BUILD)/iso_root
	@mkdir -p $(BUILD)/iso_root/boot/limine
	@mkdir -p $(BUILD)/iso_root/EFI/BOOT
	cp $(KERNEL) $(BUILD)/iso_root/boot/condr.elf
	cp boot/limine.conf $(BUILD)/iso_root/boot/limine/limine.conf
	cp $(LIMINE_DIR)/limine-bios.sys $(LIMINE_DIR)/limine-bios-cd.bin \
		$(LIMINE_DIR)/limine-uefi-cd.bin $(BUILD)/iso_root/boot/limine/
	cp $(LIMINE_DIR)/BOOTX64.EFI $(BUILD)/iso_root/EFI/BOOT/
	$(ISO_TOOL) $(ISO_ARGS) -o $(ISO) $(BUILD)/iso_root
	$(LIMINE_BIN) bios-install $(ISO)
	@echo "  ISO   $(ISO)"

usb-iso: $(KERNEL) $(LIMINE_BIN)
	@if ! command -v xorriso >/dev/null 2>&1; then \
		echo "error: xorriso is required to build a hybrid BIOS/UEFI USB image" >&2; \
		exit 1; \
	fi
	@$(MAKE) iso ISO_TOOL="$$(command -v xorriso)"
	cp $(ISO) $(USB_ISO)
	@echo "  USB ISO   $(USB_ISO)"

run: iso
	./scripts/run-qemu.sh $(ISO)

debug: iso
	./scripts/run-qemu.sh $(ISO) -s -S

abi-check:
	$(PYTHON) scripts/check-abi.py
	$(PYTHON) scripts/test-check-abi.py
	$(CC) -std=c11 -Wall -Wextra -Werror -Iinclude -x c -fsyntax-only scripts/abi_header_test.c
	$(CXX) -std=c++17 -Wall -Wextra -Werror -Iinclude -x c++ -fsyntax-only scripts/abi_header_test.c
	$(CC) -std=c11 -Wall -Wextra -Werror -Iinclude -Iuser -x c -fsyntax-only scripts/abi_user_wrapper_test.c
	$(CXX) -std=c++17 -Wall -Wextra -Werror -Iinclude -Iuser -x c++ -fsyntax-only scripts/abi_user_wrapper_test.c

test: iso abi-check
	python3 scripts/test-qemu.py $(ISO)

clean:
	rm -rf $(BUILD)

distclean: clean
	rm -rf $(LIMINE_DIR)