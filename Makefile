# SPDX-License-Identifier: Apache-2.0
# Emberix build. Needs: GCC (or CC=x86_64-elf-gcc), GNU binutils, GNU make, Python 3.
# Optional: qemu-system-x86_64 + OVMF to run, cppcheck/clang-tidy for `make check`.

CC       ?= gcc
LD       ?= ld
OBJCOPY  ?= objcopy
AS32     ?= as
PYTHON   ?= python3
QEMU     ?= qemu-system-x86_64

B := build
OVMF ?= $(firstword $(wildcard /usr/share/ovmf/OVMF.fd /usr/share/OVMF/OVMF.fd \
        /usr/share/edk2/ovmf/OVMF.fd /usr/share/qemu/OVMF.fd))

REPRO := -ffile-prefix-map=$(CURDIR)=. -fdebug-prefix-map=$(CURDIR)=.
WARN  := -Wall -Wextra -Werror -Wshadow -Wstrict-prototypes

# ---------- kernel ----------
KDEFS :=
ifeq ($(SELFTEST),1)
KDEFS += -DEMBERIX_SELFTEST
endif
ifeq ($(NO_PAGING),1)
KDEFS += -DEMBERIX_NO_PAGING
endif
ifeq ($(PANIC_TEST),1)
KDEFS += -DEMBERIX_PANIC_TEST
endif
ifeq ($(NO_RING3),1)
KDEFS += -DEMBERIX_NO_RING3
endif
ifeq ($(NO_SCHEDTEST),1)
KDEFS += -DEMBERIX_NO_SCHEDTEST
endif

KCFLAGS := -std=c17 -O2 -g $(WARN) $(REPRO) $(KDEFS) \
  -ffreestanding -fno-builtin -nostdinc -isystem $(shell $(CC) -print-file-name=include) \
  -Iinclude -I$(B)/gen -Ikernel/include -Ikernel \
  -mno-red-zone -mgeneral-regs-only -mno-80387 -mcmodel=small -fno-pic -fno-pie \
  -fno-strict-aliasing -fno-common -fno-asynchronous-unwind-tables -fcf-protection=none \
  -fno-omit-frame-pointer -fstack-protector-strong -mstack-protector-guard=global \
  -fno-tree-loop-distribute-patterns -MMD -MP
KASFLAGS := -Iinclude -x assembler-with-cpp -mno-red-zone

KSRC_C := $(wildcard kernel/*.c kernel/arch/x86_64/*.c kernel/console/*.c kernel/core/*.c kernel/lib/*.c \
  kernel/mm/*.c kernel/time/*.c kernel/route/*.c kernel/gui/*.c kernel/fs/*.c kernel/image/*.c kernel/drivers/*.c \
  kernel/block/*.c \
  kernel/cinder/*.c kernel/gpu/*.c)
KSRC_S := $(wildcard kernel/arch/x86_64/*.S)
KOBJ := $(patsubst %.c,$(B)/%.o,$(KSRC_C)) $(patsubst %.S,$(B)/%.o,$(KSRC_S)) \
  $(B)/gen/shapes_builtin.o $(B)/gen/spark_table.o $(B)/gen/maps_builtin.o $(B)/gen/user_demo.o \
  $(B)/gen/dll_builtin.o $(B)/gen/testdll_bin.o $(B)/gen/testexe_bin.o $(B)/gen/testnotepad_bin.o $(B)/gen/testspin_bin.o $(B)/gen/testonespark_bin.o $(B)/gen/testconshell_bin.o $(B)/gen/testreg_bin.o $(B)/gen/testregedit_bin.o $(B)/gen/testglcube_bin.o $(B)/gen/testfaultlow_bin.o $(B)/gen/testfaultkernel_bin.o $(B)/gen/testapi2_bin.o $(B)/gen/testapi3_bin.o $(B)/gen/testapi4_bin.o $(B)/gen/testapi5_bin.o $(B)/gen/testapi6_bin.o $(B)/gen/testapi6_32_bin.o $(B)/gen/images_builtin.o \
  $(B)/gen/font_ui.o $(B)/gen/icons_builtin.o $(B)/gen/cinder_apps_builtin.o

# ---------- Shapes (compiled with the demo user "Sam") ----------
SHAPES := windows-classic unix-style
SHAPE_BINS := $(patsubst %,$(B)/shapes/%.flxt,$(SHAPES))
$(B)/shapes/%.flxt: shapes/%.lua tools/shapec.py
	@mkdir -p $(dir $@)
	$(PYTHON) tools/shapec.py $< $@ --var user=Sam
$(B)/gen/shapes_builtin.c: $(SHAPE_BINS) tools/bin2c.py
	@mkdir -p $(dir $@)
	$(PYTHON) tools/bin2c.py $@ windows=$(B)/shapes/windows-classic.flxt unix=$(B)/shapes/unix-style.flxt
$(B)/gen/%.o: $(B)/gen/%.c
	@mkdir -p $(dir $@)
	$(CC) $(KCFLAGS) -c $< -o $@

# ---------- UEFI loader ----------
UCFLAGS := -std=c17 -O2 -g $(WARN) $(REPRO) -ffreestanding -fno-builtin -fPIE -fno-stack-protector \
  -mno-red-zone -fno-asynchronous-unwind-tables -fcf-protection=none -fno-tree-loop-distribute-patterns \
  -Iinclude -Iboot/uefi -nostdinc -isystem $(shell $(CC) -print-file-name=include)

.PHONY: all kernel uefi bios esp run run-bios test test-qemu check size clean lua-test apimaps noring3 fallback
all: kernel uefi bios

kernel: $(B)/kernel.elf $(B)/kernel.bin

$(B)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(KCFLAGS) -c $< -o $@

$(B)/%.o: %.S
	@mkdir -p $(dir $@)
	$(CC) $(KASFLAGS) -c $< -o $@

$(B)/kernel.elf: $(KOBJ) kernel/kernel.ld
	$(LD) -nostdlib -static -z max-page-size=0x1000 --build-id=none -T kernel/kernel.ld -Map=$(B)/kernel.map -o $@ $(KOBJ)

$(B)/kernel.bin: $(B)/kernel.elf
	$(OBJCOPY) -O binary $< $@

# ---------- Spark: the one kernel interface, defined in Lua and generated here ----------
SPARK_LUA := core/lua/ember/spark.lua
$(B)/gen/spark_ids.h: $(SPARK_LUA) tools/sparkgen.py
	@mkdir -p $(dir $@)
	$(PYTHON) tools/sparkgen.py $(SPARK_LUA) $(B)/gen
$(B)/gen/spark_table.c: $(B)/gen/spark_ids.h ;

# ---------- API maps: where a foreign API's calls go ----------
MAPS := win32 posix
MAP_BINS := $(patsubst %,$(B)/maps/%.flxm,$(MAPS))
$(B)/maps/%.flxm: core/lua/maps/%.lua tools/apimapc.py $(SPARK_LUA)
	@mkdir -p $(dir $@)
	$(PYTHON) tools/apimapc.py $< $@ --spark $(SPARK_LUA)
$(B)/gen/maps_builtin.c: $(MAP_BINS) tools/bin2c.py
	@mkdir -p $(dir $@)
	$(PYTHON) tools/bin2c.py $@ map_win32=$(B)/maps/win32.flxm map_posix=$(B)/maps/posix.flxm

# ---------- system DLLs: kernel32.dll, user32.dll, as Cinder modules ----------
# A system library is not a file on disk. Each one is a Lua module compiled into an FLXM
# table and glued into one C table the registry loads once at boot.
DLL_MODULES := kernel32.dll user32.dll
DLL_BINS := $(patsubst %.dll,$(B)/dll/%.flxm,$(DLL_MODULES))
DLL_SPECS := $(foreach d,$(DLL_MODULES),$(d)=$(B)/dll/$(basename $(d)).flxm)
$(B)/dll/%.flxm: core/lua/dll/%.lua tools/apimapc.py $(SPARK_LUA)
	@mkdir -p $(dir $@)
	$(PYTHON) tools/apimapc.py $< $@ --spark $(SPARK_LUA)
$(B)/testdll.pe: tools/mkpedll.py
	@mkdir -p $(dir $@) $(B)/gen
	$(PYTHON) tools/mkpedll.py $@ --layout $(B)/gen/testdll_layout.h
$(B)/testexe.pe: tools/mkpeexe.py
	@mkdir -p $(dir $@)
	$(PYTHON) tools/mkpeexe.py $@

# the message-loop program: assembled by the host's assembler, wrapped into a PE by hand
$(B)/wintest/loop.o: tools/wintest/loop.S
	@mkdir -p $(dir $@)
	$(CC) -c -mno-red-zone -fno-asynchronous-unwind-tables $< -o $@

$(B)/wintest/loop.bin: $(B)/wintest/loop.o tools/wintest/loop.ld
	ld -T tools/wintest/loop.ld -e _start -o $(B)/wintest/loop.elf $<
	objcopy -O binary -j .text -j .data $(B)/wintest/loop.elf $@

$(B)/testloop.pe: $(B)/wintest/loop.bin tools/mkpexe2.py
	$(PYTHON) tools/mkpexe2.py $@ $(B)/wintest/loop.bin user32.dll!RegisterClassExW \
	  user32.dll!CreateWindowExW user32.dll!ShowWindow user32.dll!UpdateWindow \
	  user32.dll!GetMessageW user32.dll!TranslateMessage user32.dll!DispatchMessageW \
	  user32.dll!PostQuitMessage user32.dll!DefWindowProcW \
	  user32.dll!BeginPaint user32.dll!EndPaint user32.dll!GetClientRect \
	  user32.dll!FillRect user32.dll!InvalidateRect user32.dll!SetTextColor \
	  user32.dll!SetBkColor \
	  gdi32.dll!TextOutW gdi32.dll!Rectangle gdi32.dll!CreateSolidBrush \
	  gdi32.dll!DeleteObject \
	  kernel32.dll!ExitProcess

$(B)/gen/testloop_bin.c: $(B)/testloop.pe tools/bin2c.py
	@mkdir -p $(dir $@)
	$(PYTHON) tools/bin2c.py $@ testloop=$(B)/testloop.pe


$(B)/wintest/faultlow.o: tools/wintest/fault.S
	@mkdir -p $(dir $@)
	$(CC) -c -DTARGET=0x1000 -mno-red-zone -fno-asynchronous-unwind-tables $< -o $@

$(B)/wintest/faultlow.bin: $(B)/wintest/faultlow.o tools/wintest/loop.ld
	ld -T tools/wintest/loop.ld -e _start -o $(B)/wintest/faultlow.elf $<
	objcopy -O binary -j .text -j .data $(B)/wintest/faultlow.elf $@

$(B)/testfaultlow.pe: $(B)/wintest/faultlow.bin tools/mkpexe2.py
	$(PYTHON) tools/mkpexe2.py $@ $(B)/wintest/faultlow.bin kernel32.dll!ExitProcess

$(B)/gen/testfaultlow_bin.c: $(B)/testfaultlow.pe tools/bin2c.py
	@mkdir -p $(dir $@)
	$(PYTHON) tools/bin2c.py $@ testfaultlow=$(B)/testfaultlow.pe

$(B)/wintest/faultkernel.o: tools/wintest/fault.S
	@mkdir -p $(dir $@)
	$(CC) -c -DTARGET=0x200000 -mno-red-zone -fno-asynchronous-unwind-tables $< -o $@

$(B)/wintest/faultkernel.bin: $(B)/wintest/faultkernel.o tools/wintest/loop.ld
	ld -T tools/wintest/loop.ld -e _start -o $(B)/wintest/faultkernel.elf $<
	objcopy -O binary -j .text -j .data $(B)/wintest/faultkernel.elf $@

$(B)/testfaultkernel.pe: $(B)/wintest/faultkernel.bin tools/mkpexe2.py
	$(PYTHON) tools/mkpexe2.py $@ $(B)/wintest/faultkernel.bin kernel32.dll!ExitProcess

$(B)/gen/testfaultkernel_bin.c: $(B)/testfaultkernel.pe tools/bin2c.py
	@mkdir -p $(dir $@)
	$(PYTHON) tools/bin2c.py $@ testfaultkernel=$(B)/testfaultkernel.pe

$(B)/wintest/notepad.o: tools/wintest/notepad.S
	@mkdir -p $(dir $@)
	$(CC) -c -mno-red-zone -fno-asynchronous-unwind-tables $< -o $@

$(B)/wintest/notepad.bin: $(B)/wintest/notepad.o tools/wintest/loop.ld
	ld -T tools/wintest/loop.ld -e _start -o $(B)/wintest/notepad.elf $<
	objcopy -O binary -j .text -j .data $(B)/wintest/notepad.elf $@

$(B)/wintest/api.o: tools/wintest/api.S
	@mkdir -p $(dir $@)
	$(CC) -c -mno-red-zone -fno-asynchronous-unwind-tables $< -o $@

$(B)/wintest/api.bin: $(B)/wintest/api.o tools/wintest/loop.ld
	ld -T tools/wintest/loop.ld -e _start -o $(B)/wintest/api.elf $<
	objcopy -O binary -j .text -j .data $(B)/wintest/api.elf $@

# The API test program: one call per bound memory, string and identity import, checked inside the
# program, so a bound name that nothing reaches shows up as a missing check rather than a gap.
$(B)/testapi.pe: $(B)/wintest/api.bin tools/mkpexe2.py
	$(PYTHON) tools/mkpexe2.py $@ $(B)/wintest/api.bin kernel32.dll!GetProcessHeap \
	  kernel32.dll!HeapAlloc kernel32.dll!HeapSize kernel32.dll!HeapFree \
	  kernel32.dll!GlobalAlloc kernel32.dll!GlobalLock kernel32.dll!GlobalSize \
	  kernel32.dll!GlobalUnlock kernel32.dll!GlobalFree kernel32.dll!lstrlenW \
	  kernel32.dll!GetACP kernel32.dll!SetLastError kernel32.dll!GetLastError \
	  kernel32.dll!GetCurrentProcessId kernel32.dll!GetCurrentThreadId \
	  kernel32.dll!ExitProcess \
	  kernel32.dll!CreateFileW kernel32.dll!ReadFile kernel32.dll!WriteFile \
	  kernel32.dll!SetFilePointer kernel32.dll!CloseHandle

$(B)/gen/testapi_bin.c: $(B)/testapi.pe tools/bin2c.py
	$(PYTHON) tools/bin2c.py $@ testapi=$<

$(B)/wintest/api2.o: tools/wintest/api2.S
	@mkdir -p $(dir $@)
	$(CC) -c -mno-red-zone -fno-asynchronous-unwind-tables $< -o $@

$(B)/wintest/api2.bin: $(B)/wintest/api2.o tools/wintest/loop.ld
	ld -T tools/wintest/loop.ld -e _start -o $(B)/wintest/api2.elf $<
	objcopy -O binary -j .text -j .data $(B)/wintest/api2.elf $@

# The sync half of the API test: its own program, because one import section holds 23 names.
$(B)/testapi2.pe: $(B)/wintest/api2.bin tools/mkpexe2.py
	$(PYTHON) tools/mkpexe2.py $@ $(B)/wintest/api2.bin \
	  kernel32.dll!InitializeCriticalSection kernel32.dll!DeleteCriticalSection \
	  kernel32.dll!EnterCriticalSection kernel32.dll!LeaveCriticalSection \
	  kernel32.dll!InterlockedIncrement kernel32.dll!InterlockedDecrement \
	  kernel32.dll!TlsAlloc kernel32.dll!TlsSetValue kernel32.dll!TlsGetValue \
	  kernel32.dll!WaitForSingleObject kernel32.dll!GetLastError \
	  kernel32.dll!ExitProcess \
	  kernel32.dll!lstrlenA kernel32.dll!MultiByteToWideChar kernel32.dll!WideCharToMultiByte \
	  kernel32.dll!WriteConsoleA

$(B)/gen/testapi2_bin.c: $(B)/testapi2.pe tools/bin2c.py
	$(PYTHON) tools/bin2c.py $@ testapi2=$<

$(B)/wintest/api3.o: tools/wintest/api3.S
	@mkdir -p $(dir $@)
	$(CC) -c -mno-red-zone -fno-asynchronous-unwind-tables $< -o $@

$(B)/wintest/api3.bin: $(B)/wintest/api3.o tools/wintest/loop.ld
	ld -T tools/wintest/loop.ld -e _start -o $(B)/wintest/api3.elf $<
	objcopy -O binary -j .text -j .data $(B)/wintest/api3.elf $@

# The paths, environment and version half of the API test: its own program, for the same
# import-section reason as the sync half.
$(B)/testapi3.pe: $(B)/wintest/api3.bin tools/mkpexe2.py
	$(PYTHON) tools/mkpexe2.py $@ $(B)/wintest/api3.bin \
	  kernel32.dll!CompareStringA kernel32.dll!CompareStringW \
	  kernel32.dll!GetCurrentDirectoryA kernel32.dll!SetCurrentDirectoryA \
	  kernel32.dll!GetFullPathNameA kernel32.dll!GetFileAttributesA \
	  kernel32.dll!GetEnvironmentVariableA kernel32.dll!ExpandEnvironmentStringsA \
	  kernel32.dll!GetTempPathA kernel32.dll!GetWindowsDirectoryA \
	  kernel32.dll!GetCommandLineA kernel32.dll!GetVersionExA \
	  kernel32.dll!GetVersion kernel32.dll!ExitProcess \
	  kernel32.dll!HeapAlloc kernel32.dll!HeapFree kernel32.dll!HeapSize

$(B)/gen/testapi3_bin.c: $(B)/testapi3.pe tools/bin2c.py
	$(PYTHON) tools/bin2c.py $@ testapi3=$<

$(B)/wintest/api4.o: tools/wintest/api4.S
	@mkdir -p $(dir $@)
	$(CC) -c -mno-red-zone -fno-asynchronous-unwind-tables $< -o $@

$(B)/wintest/api4.bin: $(B)/wintest/api4.o tools/wintest/loop.ld
	ld -T tools/wintest/loop.ld -e _start -o $(B)/wintest/api4.elf $<
	objcopy -O binary -j .text -j .data $(B)/wintest/api4.elf $@

# The gate's own entry page: a program that calls its import the way a program should, then makes
# the same call by hand with the selector in a register, which must be refused and counted.
$(B)/testapi4.pe: $(B)/wintest/api4.bin tools/mkpexe2.py
	$(PYTHON) tools/mkpexe2.py $@ $(B)/wintest/api4.bin \
	  kernel32.dll!GetVersion kernel32.dll!ExitProcess

$(B)/gen/testapi4_bin.c: $(B)/testapi4.pe tools/bin2c.py
	$(PYTHON) tools/bin2c.py $@ testapi4=$<

$(B)/wintest/api5.o: tools/wintest/api5.S
	@mkdir -p $(dir $@)
	$(CC) -c -mno-red-zone -fno-asynchronous-unwind-tables $< -o $@

$(B)/wintest/api5.bin: $(B)/wintest/api5.o tools/wintest/loop.ld
	ld -T tools/wintest/loop.ld -e _start -o $(B)/wintest/api5.elf $<
	objcopy -O binary -j .text -j .data $(B)/wintest/api5.elf $@

# The entry page is read-only: a program that writes to its own entry must fault.
$(B)/testapi5.pe: $(B)/wintest/api5.bin tools/mkpexe2.py
	$(PYTHON) tools/mkpexe2.py $@ $(B)/wintest/api5.bin \
	  kernel32.dll!GetVersion kernel32.dll!ExitProcess

$(B)/wintest/api6.o: tools/wintest/api6.S
	@mkdir -p $(dir $@)
	$(CC) -c -mno-red-zone -fno-asynchronous-unwind-tables $< -o $@

$(B)/wintest/api6.bin: $(B)/wintest/api6.o tools/wintest/loop.ld
	ld -T tools/wintest/loop.ld -e _start -o $(B)/wintest/api6.elf $<
	objcopy -O binary -j .text $(B)/wintest/api6.elf $@

$(B)/testapi6.pe: $(B)/wintest/api6.bin tools/mkpexe2.py
	$(PYTHON) tools/mkpexe2.py $@ $(B)/wintest/api6.bin \
	  msvcrt.dll!malloc msvcrt.dll!free msvcrt.dll!memcpy msvcrt.dll!memmove \
	  msvcrt.dll!memcmp kernel32.dll!ExitProcess

$(B)/wintest/api6_32.o: tools/wintest/api6_32.S
	@mkdir -p $(dir $@)
	as --32 $< -o $@

$(B)/wintest/api6_32.bin: $(B)/wintest/api6_32.o tools/wintest/loop32.ld
	ld -m elf_i386 -T tools/wintest/loop32.ld -e _start -o $(B)/wintest/api6_32.elf $<
	objcopy -O binary -j .text $(B)/wintest/api6_32.elf $@

$(B)/testapi6_32.pe: $(B)/wintest/api6_32.bin tools/mkpexe2.py
	$(PYTHON) tools/mkpexe2.py --pe32 $@ $(B)/wintest/api6_32.bin \
	  msvcrt.dll!malloc msvcrt.dll!free msvcrt.dll!memcpy msvcrt.dll!memmove \
	  msvcrt.dll!memcmp kernel32.dll!ExitProcess

$(B)/gen/testapi6_32_bin.c: $(B)/testapi6_32.pe tools/bin2c.py
	@mkdir -p $(dir $@)
	$(PYTHON) tools/bin2c.py $@ testapi6_32=$(B)/testapi6_32.pe

$(B)/gen/testapi6_bin.c: $(B)/testapi6.pe tools/bin2c.py
	@mkdir -p $(dir $@)
	$(PYTHON) tools/bin2c.py $@ testapi6=$(B)/testapi6.pe

$(B)/gen/testapi5_bin.c: $(B)/testapi5.pe tools/bin2c.py
	$(PYTHON) tools/bin2c.py $@ testapi5=$<

$(B)/testnotepad.pe: $(B)/wintest/notepad.bin tools/mkpexe2.py
	$(PYTHON) tools/mkpexe2.py $@ $(B)/wintest/notepad.bin user32.dll!RegisterClassExW \
	  user32.dll!CreateWindowExW user32.dll!ShowWindow user32.dll!UpdateWindow \
	  user32.dll!GetMessageW user32.dll!TranslateMessage user32.dll!DispatchMessageW \
	  user32.dll!PostQuitMessage user32.dll!DefWindowProcW \
	  user32.dll!BeginPaint user32.dll!EndPaint user32.dll!GetClientRect \
	  user32.dll!FillRect user32.dll!InvalidateRect user32.dll!SetTextColor \
	  user32.dll!SetBkColor user32.dll!CreateMenu user32.dll!AppendMenuW \
	  user32.dll!SetMenu \
	  gdi32.dll!TextOutW gdi32.dll!Rectangle gdi32.dll!CreateSolidBrush \
	  gdi32.dll!DeleteObject \
	  kernel32.dll!ExitProcess

$(B)/gen/testnotepad_bin.c: $(B)/testnotepad.pe tools/bin2c.py
	@mkdir -p $(dir $@)
	$(PYTHON) tools/bin2c.py $@ testnotepad=$(B)/testnotepad.pe

# Spin: a program that never stops and never faults, for the kill test.
$(B)/wintest/spin.o: tools/wintest/spin.S
	@mkdir -p $(dir $@)
	$(CC) -c -mno-red-zone -fno-asynchronous-unwind-tables $< -o $@

$(B)/wintest/spin.bin: $(B)/wintest/spin.o tools/wintest/loop.ld
	ld -T tools/wintest/loop.ld -e _start -o $(B)/wintest/spin.elf $<
	objcopy -O binary -j .text -j .data $(B)/wintest/spin.elf $@

$(B)/testspin.pe: $(B)/wintest/spin.bin tools/mkpexe2.py
	$(PYTHON) tools/mkpexe2.py $@ $(B)/wintest/spin.bin kernel32.dll!ExitProcess

$(B)/gen/testspin_bin.c: $(B)/testspin.pe tools/bin2c.py
	@mkdir -p $(dir $@)
	$(PYTHON) tools/bin2c.py $@ testspin=$(B)/testspin.pe

# Onesaprk: the one-instruction probe for the console path.
$(B)/wintest/onespark.o: tools/wintest/onespark.S
	@mkdir -p $(dir $@)
	$(CC) -c -mno-red-zone -fno-asynchronous-unwind-tables $< -o $@

$(B)/wintest/onespark.bin: $(B)/wintest/onespark.o tools/wintest/loop.ld
	ld -T tools/wintest/loop.ld -e _start -o $(B)/wintest/onespark.elf $<
	objcopy -O binary -j .text -j .data $(B)/wintest/onespark.elf $@

$(B)/onespark.pe: $(B)/wintest/onespark.bin tools/mkpexe2.py
	$(PYTHON) tools/mkpexe2.py $@ $(B)/wintest/onespark.bin kernel32.dll!ExitProcess

$(B)/gen/testonespark_bin.c: $(B)/onespark.pe tools/bin2c.py
	@mkdir -p $(dir $@)
	$(PYTHON) tools/bin2c.py $@ testonespark=$(B)/onespark.pe

# Conshell: the text shell, a PE like any other program. The version it prints comes from the
# one header every version path reads, so the shell cannot claim a build the kernel is not.
SHELL_VER := $(shell sed -n 's/^#define EMBERIX_VERSION *"\(.*\)"/\1/p' include/emberix/version.h)

$(B)/wintest/conshell.o: tools/wintest/conshell.S include/emberix/version.h
	@mkdir -p $(dir $@)
	$(CC) -c -mno-red-zone -fno-asynchronous-unwind-tables -DEMBERIX_VER_STR='"$(SHELL_VER)"' $< -o $@

$(B)/wintest/conshell.bin: $(B)/wintest/conshell.o tools/wintest/loop.ld
	ld -T tools/wintest/loop.ld -e _start -o $(B)/wintest/conshell.elf $<
	objcopy -O binary -j .text -j .data $(B)/wintest/conshell.elf $@

$(B)/conshell.pe: $(B)/wintest/conshell.bin tools/mkpexe2.py
	$(PYTHON) tools/mkpexe2.py $@ $(B)/wintest/conshell.bin kernel32.dll!WriteConsoleA \
	  kernel32.dll!ReadConsoleInputW kernel32.dll!FreeConsole kernel32.dll!GetStdHandle \
	  kernel32.dll!Sleep kernel32.dll!ExitProcess

$(B)/gen/testconshell_bin.c: $(B)/conshell.pe tools/bin2c.py
	@mkdir -p $(dir $@)
	$(PYTHON) tools/bin2c.py $@ testconshell=$(B)/conshell.pe

# reg.exe: the settings store, as a program. It parses the line the shell hands it, so the
# argument model is reg.exe's (a key, /v, /d, /t) and not the shell's three-word split.
$(B)/wintest/reg.o: tools/wintest/reg.S
	@mkdir -p $(dir $@)
	$(CC) -c -mno-red-zone -fno-asynchronous-unwind-tables $< -o $@

$(B)/wintest/reg.bin: $(B)/wintest/reg.o tools/wintest/loop.ld
	ld -T tools/wintest/loop.ld -e _start -o $(B)/wintest/reg.elf $<
	objcopy -O binary -j .text -j .data $(B)/wintest/reg.elf $@

$(B)/reg.pe: $(B)/wintest/reg.bin tools/mkpexe2.py
	$(PYTHON) tools/mkpexe2.py $@ $(B)/wintest/reg.bin kernel32.dll!WriteConsoleA \
	  kernel32.dll!ReadConsoleInputW kernel32.dll!FreeConsole kernel32.dll!GetStdHandle \
	  kernel32.dll!GetCommandLineA kernel32.dll!Sleep kernel32.dll!ExitProcess

$(B)/gen/testreg_bin.c: $(B)/reg.pe tools/bin2c.py
	@mkdir -p $(dir $@)
	$(PYTHON) tools/bin2c.py $@ testreg=$(B)/reg.pe

# regedit.exe: the settings store in a window, in the shape regedit has. It reaches the store with
# the same three Spark calls reg.exe uses, so there is one path to the store and not two.
$(B)/wintest/regedit.o: tools/wintest/regedit.S
	@mkdir -p $(dir $@)
	$(CC) -c -mno-red-zone -fno-asynchronous-unwind-tables $< -o $@

$(B)/wintest/regedit.bin: $(B)/wintest/regedit.o tools/wintest/loop.ld
	ld -T tools/wintest/loop.ld -e _start -o $(B)/wintest/regedit.elf $<
	objcopy -O binary -j .text -j .data $(B)/wintest/regedit.elf $@

$(B)/regedit.pe: $(B)/wintest/regedit.bin tools/mkpexe2.py
	$(PYTHON) tools/mkpexe2.py $@ $(B)/wintest/regedit.bin user32.dll!RegisterClassExW \
	  user32.dll!CreateWindowExW user32.dll!ShowWindow user32.dll!UpdateWindow \
	  user32.dll!GetMessageW user32.dll!TranslateMessage user32.dll!DispatchMessageW \
	  user32.dll!PostQuitMessage user32.dll!DefWindowProcW \
	  user32.dll!BeginPaint user32.dll!EndPaint user32.dll!GetClientRect \
	  user32.dll!FillRect user32.dll!InvalidateRect user32.dll!SetTextColor \
	  user32.dll!SetBkColor \
	  gdi32.dll!TextOutW \
	  kernel32.dll!Sleep kernel32.dll!ExitProcess

$(B)/gen/testregedit_bin.c: $(B)/regedit.pe tools/bin2c.py
	@mkdir -p $(dir $@)
	$(PYTHON) tools/bin2c.py $@ testregedit=$(B)/regedit.pe

# GlCube: a PE that imports opengl32.dll and draws a turning cube through it.
$(B)/wintest/glcube.o: tools/wintest/glcube.S
	@mkdir -p $(dir $@)
	$(CC) -c -mno-red-zone -fno-asynchronous-unwind-tables $< -o $@

$(B)/wintest/glcube.bin: $(B)/wintest/glcube.o tools/wintest/loop.ld
	ld -T tools/wintest/loop.ld -e _start -o $(B)/wintest/glcube.elf $<
	objcopy -O binary -j .text -j .data $(B)/wintest/glcube.elf $@

$(B)/testglcube.pe: $(B)/wintest/glcube.bin tools/mkpexe2.py
	$(PYTHON) tools/mkpexe2.py $@ $(B)/wintest/glcube.bin \
	  opengl32.dll!glClear opengl32.dll!glClearColor opengl32.dll!glViewport \
	  opengl32.dll!glMatrixMode opengl32.dll!glLoadIdentity opengl32.dll!glFrustum \
	  opengl32.dll!glTranslatef opengl32.dll!glRotatef opengl32.dll!glBegin \
	  opengl32.dll!glEnd opengl32.dll!glVertex3f opengl32.dll!glColor3f \
	  opengl32.dll!glEnable opengl32.dll!glDisable opengl32.dll!glShadeModel \
	  opengl32.dll!glGetError opengl32.dll!glGetString opengl32.dll!wglCreateContext \
	  opengl32.dll!wglMakeCurrent opengl32.dll!wglSwapBuffers \
	  user32.dll!RegisterClassExW user32.dll!CreateWindowExW user32.dll!ShowWindow \
	  user32.dll!UpdateWindow user32.dll!GetMessageW user32.dll!TranslateMessage \
	  user32.dll!DispatchMessageW user32.dll!DefWindowProcW user32.dll!BeginPaint \
	  user32.dll!EndPaint user32.dll!GetClientRect \
	  kernel32.dll!ExitProcess \
	  gdi32.dll!ChoosePixelFormat gdi32.dll!SetPixelFormat

$(B)/gen/testglcube_bin.c: $(B)/testglcube.pe tools/bin2c.py
	@mkdir -p $(dir $@)
	$(PYTHON) tools/bin2c.py $@ testglcube=$(B)/testglcube.pe

$(B)/gen/testexe_bin.c: $(B)/testexe.pe tools/bin2c.py
	@mkdir -p $(dir $@)
	$(PYTHON) tools/bin2c.py $@ testexe=$(B)/testexe.pe

$(B)/gen/testdll_bin.c: $(B)/testdll.pe tools/bin2c.py
	@mkdir -p $(dir $@)
	$(PYTHON) tools/bin2c.py $@ testdll=$(B)/testdll.pe

# ---------- Cinder apps: compiled from core/cinder/apps, embedded for /Apps ----------
$(B)/cinder/%.cin: core/cinder/apps/%.cin tools/cinderbc.py
	@mkdir -p $(dir $@)
	$(PYTHON) tools/cinderbc.py $< $@

$(B)/gen/cinder_apps_builtin.c: $(B)/cinder/demo.cin $(B)/cinder/hello.cin $(B)/cinder/many.cin $(B)/cinder/edges.cin $(B)/cinder/div0.cin $(B)/cinder/lights.cin $(B)/cinder/pad.cin tools/bin2c.py
	@mkdir -p $(dir $@)
	$(PYTHON) tools/bin2c.py $@ cinderdemo=$(B)/cinder/demo.cin cinderhello=$(B)/cinder/hello.cin cindermany=$(B)/cinder/many.cin cinderedges=$(B)/cinder/edges.cin cinderdiv0=$(B)/cinder/div0.cin cinderlights=$(B)/cinder/lights.cin cinderpad=$(B)/cinder/pad.cin
# ---------- images: the pictures the decoders are tested on and the desktop shows ----------
IMG_DIR := $(B)/img
IMAGES := logo.bmp icon.bmp top.bmp ember.png rgb.png gray.png wall.png
IMG_FILES := $(patsubst %,$(IMG_DIR)/%,$(IMAGES))
$(IMG_FILES): tools/mkimages.py
	@mkdir -p $(IMG_DIR)
	$(PYTHON) tools/mkimages.py $(IMG_DIR)
# the three theme wallpapers are photographs kept in the tree (media/), cropped to 400x300
WALLS := luna ember graphite
WALL_SRC := $(patsubst %,media/wall-%.png,$(WALLS))
WALL_IMG := $(patsubst %,$(IMG_DIR)/wall-%.png,$(WALLS))
$(WALL_IMG): $(WALL_SRC) tools/mkimages.py
	@mkdir -p $(IMG_DIR)
	cp media/wall-$(patsubst $(IMG_DIR)/wall-%.png,%,$@).png $@
$(B)/gen/images_builtin.c: $(IMG_FILES) $(WALL_IMG) tools/bin2c.py
	@mkdir -p $(dir $@)
	$(PYTHON) tools/bin2c.py $@ img_logo_bmp=$(IMG_DIR)/logo.bmp img_icon_bmp=$(IMG_DIR)/icon.bmp \
	  img_top_bmp=$(IMG_DIR)/top.bmp img_ember_png=$(IMG_DIR)/ember.png img_rgb_png=$(IMG_DIR)/rgb.png \
	  img_gray_png=$(IMG_DIR)/gray.png img_wall_png=$(IMG_DIR)/wall.png \
	  img_wall_luna_png=$(IMG_DIR)/wall-luna.png img_wall_ember_png=$(IMG_DIR)/wall-ember.png \
	  img_wall_graphite_png=$(IMG_DIR)/wall-graphite.png

# ---------- the desktop's icon set, drawn at build time ----------
ICON_DIR := $(B)/icons
ICONS := folder.png file.png picture.png program.png library.png warning.png mark16.png mark32.png \
	 volume.png network.png
ICON_FILES := $(patsubst %,$(ICON_DIR)/%,$(ICONS))
$(ICON_FILES): tools/mkicons.py
	@mkdir -p $(ICON_DIR)
	$(PYTHON) tools/mkicons.py $(ICON_DIR)
# the icons go into one shared icon file, the way Windows keeps its icons in one library
$(ICON_DIR)/icons.icx: $(ICON_FILES) tools/mkiconpack.py
	$(PYTHON) tools/mkiconpack.py $(ICON_DIR) $(ICON_DIR)/icons.icx
$(B)/gen/icons_builtin.c: $(ICON_DIR)/icons.icx tools/bin2c.py
	@mkdir -p $(dir $@)
	$(PYTHON) tools/bin2c.py $@ img_icons_icx=$(ICON_DIR)/icons.icx

# ---------- the desktop's text font, rendered at build time ----------
$(B)/gen/font_ui.c: tools/mkfont.py kernel/gui/font_ui.h
	@mkdir -p $(dir $@)
	$(PYTHON) tools/mkfont.py $@

$(B)/gen/dll_builtin.c: $(DLL_BINS) tools/dlltable.py
	@mkdir -p $(dir $@)
	$(PYTHON) tools/dlltable.py $@ $(DLL_SPECS)

# Anything that includes spark_ids.h must wait for it (keeps `make -j` honest).
$(KOBJ): $(B)/gen/spark_ids.h

# ---------- the first program in a Cup (Milestone 4) ----------
# A static ELF with no libc and no dynamic linker, linked at the Cup's user base (4 GiB),
# so it needs the large code model: at that address 32-bit absolute relocations overflow.
USER_CFLAGS := -std=c17 -O2 -Wall -Wextra -Werror -ffreestanding -mcmodel=large -fno-pic -fno-pie \
  -fno-stack-protector -mno-red-zone -nostdlib -static -no-pie -Wl,--build-id=none
$(B)/user/demo.elf: user/demo.c user/demo.ld $(B)/gen/spark_ids.h
	@mkdir -p $(dir $@)
	$(CC) $(USER_CFLAGS) -Wl,-T,user/demo.ld -Iinclude -I$(B)/gen user/demo.c -o $@
$(B)/gen/user_demo.c: $(B)/user/demo.elf tools/bin2c.py
	@mkdir -p $(dir $@)
	$(PYTHON) tools/bin2c.py $@ user_demo=$(B)/user/demo.elf

# ---------- UEFI ----------
uefi: $(B)/BOOTX64.EFI

$(B)/uefi/main.o: boot/uefi/main.c boot/uefi/efi.h boot/uefi/elf.h
	@mkdir -p $(dir $@)
	$(CC) $(UCFLAGS) -c $< -o $@

$(B)/uefi/loader.elf: $(B)/uefi/main.o boot/uefi/uefi.ld
	$(LD) -nostdlib -pie --no-dynamic-linker -z norelro -z max-page-size=0x1000 --build-id=none \
	  -T boot/uefi/uefi.ld -e efi_main -o $@ $<

$(B)/BOOTX64.EFI: $(B)/uefi/loader.elf tools/elf2efi.py
	$(PYTHON) tools/elf2efi.py $< $@

# ESP directory tree (QEMU can mount it as a FAT drive without any disk tools)
esp: $(B)/BOOTX64.EFI $(B)/kernel.elf
	@mkdir -p $(B)/esp/EFI/BOOT $(B)/esp/EFI/EMBERIX
	cp $(B)/BOOTX64.EFI $(B)/esp/EFI/BOOT/BOOTX64.EFI
	cp $(B)/kernel.elf $(B)/esp/EFI/EMBERIX/KERNEL.ELF

# ---------- legacy BIOS ----------
bios: $(B)/emberix-bios.img

$(B)/bios/%.o: boot/bios/%.S
	@mkdir -p $(dir $@)
	$(AS32) --32 -o $@ $<

$(B)/bios/stage1.bin: $(B)/bios/stage1.o
	$(LD) -m elf_i386 -Ttext 0x7C00 --oformat binary -o $@ $<
$(B)/bios/stage2.bin: $(B)/bios/stage2.o
	$(LD) -m elf_i386 -Ttext 0x8000 --oformat binary -o $@ $<

$(B)/emberix-bios.img: $(B)/bios/stage1.bin $(B)/bios/stage2.bin $(B)/kernel.bin tools/mkbiosimg.py
	$(PYTHON) tools/mkbiosimg.py $(B)/bios/stage1.bin $(B)/bios/stage2.bin $(B)/kernel.bin $@

# ---------- run ----------
QFLAGS := -m 256M -serial stdio -no-reboot -display gtk
run: esp
	@test -n "$(OVMF)" || { echo "OVMF firmware not found; install 'ovmf' or set OVMF=/path/OVMF.fd"; exit 1; }
	$(QEMU) -bios $(OVMF) -drive format=raw,file=fat:rw:$(B)/esp $(QFLAGS)

run-bios: $(B)/emberix-bios.img
	$(QEMU) -drive format=raw,file=$< $(QFLAGS)

# The safe image: everything except the ring 3 entry, so a failure there can be bisected.
noring3:
	$(MAKE) B=build-noring3 NO_RING3=1 bios
	cp build-noring3/emberix-bios.img $(B)/emberix-bios-noring3.img
	@echo "safe image: $(B)/emberix-bios-noring3.img"

# The safest image: no scheduler self-test and no ring 3 entry, straight to the benchmarks.
fallback:
	$(MAKE) B=build-fallback NO_RING3=1 NO_SCHEDTEST=1 bios
	cp build-fallback/emberix-bios.img $(B)/emberix-bios-fallback.img
	@echo "fallback image: $(B)/emberix-bios-fallback.img"

# ---------- tests ----------
HOSTCC ?= gcc
HFLAGS := -std=gnu17 -g -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
  -Iinclude -I$(B)/gen -Ikernel/include -Ikernel -Ikernel/core -Ikernel/arch/x86_64
K := kernel
HSTUB := tests/hoststubs.c
# per-test source lists
SRC_test_block  := $(K)/block/block.c
SRC_test_ata    := $(K)/drivers/ata.c $(K)/block/block.c
SRC_test_part   := $(K)/block/part.c $(K)/block/block.c
SRC_test_fat    := $(K)/fs/fat.c $(K)/block/block.c
SRC_test_mount  = $(K)/fs/vfs.c $(VFS_MEM) $(K)/fs/fat.c $(K)/block/block.c
SRC_test_ntfs   = $(K)/fs/ntfs.c $(K)/block/block.c
SRC_test_format := $(K)/lib/format.c
SRC_test_memmap := $(K)/lib/format.c $(K)/core/memmap.c $(K)/core/acpi.c $(K)/core/boot.c
SRC_test_acpi   := $(SRC_test_memmap)
SRC_test_bios_abi := $(SRC_test_memmap)
SRC_test_boot   := $(SRC_test_memmap)
SRC_test_pmm    := $(K)/core/memmap.c $(K)/mm/pmm.c
SRC_test_vmm    := $(K)/core/memmap.c $(K)/mm/pmm.c $(K)/mm/vmm.c
SRC_test_heap   := $(K)/core/memmap.c $(K)/mm/pmm.c $(K)/mm/heap.c
SRC_test_fbcon  := $(K)/core/memmap.c $(K)/mm/pmm.c $(K)/mm/heap.c $(K)/console/fbcon.c $(K)/console/font8x16.c
SRC_test_etime  := $(K)/lib/format.c $(K)/time/etime.c
SRC_test_path   := $(K)/route/path.c
SRC_test_route  := $(K)/route/path.c $(K)/route/route.c
SRC_test_spark  := $(K)/core/spark.c $(B)/gen/spark_table.c
SRC_test_apimap := $(K)/route/apimap.c $(K)/core/spark.c $(B)/gen/spark_table.c
SRC_test_dll    := $(K)/core/dll.c $(K)/core/personality.c $(K)/route/apimap.c $(K)/core/spark.c $(B)/gen/spark_table.c $(K)/core/ntver.c \
  $(B)/gen/dll_builtin.c
SRC_test_pe     := $(K)/core/pe.c
SRC_test_pemod  := $(K)/core/pemod.c $(K)/core/pe.c $(K)/lib/format.c $(B)/gen/testdll_bin.c
SRC_fuzz_parsers := $(K)/core/pe.c $(K)/image/image.c $(K)/image/bmp.c $(K)/image/png.c $(K)/image/inflate.c $(B)/gen/images_builtin.c $(B)/gen/testdll_bin.c
SRC_test_ntver  := $(K)/core/ntver.c
SRC_test_cinder := $(K)/cinder/vm.c $(K)/cinder/builtins.c $(B)/gen/cinder_apps_builtin.c
SRC_test_gui    := $(K)/gui/mark.c $(K)/core/version.c $(K)/core/profile.c $(K)/gui/draw.c $(K)/gui/wm.c $(K)/gui/theme.c $(K)/gui/text.c $(K)/gui/controls.c $(K)/console/font8x16.c $(B)/gen/font_ui.c
SRC_test_sparkgui := $(SRC_test_gui) $(K)/gui/sparkgui.c
# A writable file is held in frames now, so anything that links the tree needs the page
# allocator, the heap and the memory map beside it.
VFS_MEM := $(K)/mm/pmm.c $(K)/mm/heap.c $(K)/core/memmap.c

SRC_test_vfs    := $(K)/fs/vfs.c $(VFS_MEM) $(K)/fs/fat.c $(K)/block/block.c
SRC_test_reg    := $(K)/core/reg.c $(K)/lib/format.c $(K)/fs/vfs.c $(VFS_MEM) $(K)/fs/fat.c $(K)/block/block.c
SRC_test_text   := $(K)/gui/text.c $(K)/gui/draw.c $(K)/console/font8x16.c $(B)/gen/font_ui.c
SRC_test_sysgen := $(K)/core/ntver.c $(K)/fs/sysgen.c $(K)/drivers/inf.c $(K)/fs/vfs.c $(VFS_MEM) $(K)/core/dll.c $(K)/core/personality.c $(K)/route/apimap.c \
  $(K)/core/spark.c $(K)/lib/format.c $(B)/gen/spark_table.c $(B)/gen/dll_builtin.c \
  $(B)/gen/icons_builtin.c $(B)/gen/testexe_bin.c $(B)/gen/testreg_bin.c $(B)/gen/testregedit_bin.c $(K)/fs/fat.c \
  $(K)/block/block.c
SRC_test_theme  := $(K)/gui/theme.c $(K)/core/profile.c
SRC_test_kbd    := $(K)/gui/kbd.c
SRC_test_mouse  := $(K)/gui/mouse.c $(K)/gui/kbd.c
SRC_fuzz_mouse  := $(K)/gui/mouse.c $(K)/gui/kbd.c
SRC_fuzz_kbd    := $(K)/gui/kbd.c
DRV_SRC := $(K)/drivers/drvmgr.c $(K)/drivers/inf.c $(K)/drivers/display.c \
  $(K)/block/block.c $(K)/drivers/ata.c $(K)/drivers/net.c $(K)/drivers/e1000.c $(K)/drivers/rtl8139.c $(K)/drivers/ac97.c $(K)/drivers/audio.c $(K)/core/pci.c
SRC_test_apps   := $(K)/gui/mark.c $(K)/core/version.c $(K)/core/profile.c $(K)/gui/controls.c $(K)/gui/smoke.c $(K)/drivers/netstack.c $(K)/drivers/pcm.c $(K)/gpu/gl.c $(K)/gpu/glapi.c $(K)/gui/glapp.c $(K)/gui/vkapp.c $(K)/gpu/vk.c $(K)/gui/apps.c $(K)/gui/shell.c $(K)/gui/wm.c $(K)/gui/draw.c \
  $(K)/gui/cinderapp.c $(K)/gui/ember.c $(K)/cinder/vm.c $(K)/cinder/builtins.c $(B)/gen/cinder_apps_builtin.c \
  $(K)/gui/mouse.c $(K)/gui/startmenu.c $(K)/gui/menuconf.c $(K)/gui/pointer.c $(K)/gui/vmmouse.c \
  $(K)/core/win32.c $(K)/core/msvcrt.c \
  $(K)/gui/games.c \
  $(K)/gui/theme.c $(K)/gui/kbd.c $(DRV_SRC) $(K)/block/part.c \
  $(K)/console/font8x16.c $(K)/fs/vfs.c $(K)/core/ntver.c $(K)/core/pe.c $(K)/core/dll.c $(K)/core/personality.c \
  $(K)/route/apimap.c $(K)/core/spark.c $(B)/gen/spark_table.c $(B)/gen/dll_builtin.c \
  $(K)/gui/text.c $(B)/gen/font_ui.c $(K)/gui/icons.c $(B)/gen/icons_builtin.c \
  $(K)/image/image.c $(K)/image/bmp.c $(K)/image/png.c $(K)/image/inflate.c \
  $(K)/lib/format.c $(B)/gen/images_builtin.c $(B)/gen/testdll_bin.c \
  $(K)/core/ltrans.c $(B)/gen/testluacall_bin.c $(B)/gen/lua_dlls_builtin.c $(B)/gen/testexe_bin.c $(B)/gen/testloop_bin.c $(B)/gen/testnotepad_bin.c $(B)/gen/testspin_bin.c $(B)/gen/testapi_bin.c $(B)/gen/testapi2_bin.c $(B)/gen/testapi3_bin.c $(B)/gen/testapi4_bin.c $(B)/gen/testapi5_bin.c $(B)/gen/testglcube_bin.c $(B)/gen/testreg_bin.c $(B)/gen/testregedit_bin.c $(B)/gen/testfaultlow_bin.c $(B)/gen/testfaultkernel_bin.c $(K)/core/msgq.c \
  $(K)/core/reg.c $(K)/gui/barset.c \
  $(K)/core/memmap.c $(K)/mm/pmm.c $(K)/mm/heap.c \
  $(K)/time/etime.c $(K)/fs/fat.c
# ---------- the objects the big test binaries share ----------
# Six test binaries each compile the whole of SRC_test_apps in one gcc call, so nothing is cached
# until the link succeeds and a run that is cut off starts all six from zero. The sources are
# compiled once here and every one of them links the same objects. This is only sound because the
# compile line is the same for all of them: one $(HFLAGS) and one -DHOST_TEST, and no test target
# adds a define of its own (checked with make -pn). A target that ever needs a different define
# needs its own object directory, not this one.
apps_obj = $(if $(filter $(K)/%,$(1)),$(B)/obj/apps/k/$(patsubst $(K)/%.c,%.o,$(1)),$(B)/obj/apps/b/$(patsubst $(B)/%.c,%.o,$(1)))
APPS_OBJ := $(sort $(foreach s,$(filter %.c,$(SRC_test_apps)),$(call apps_obj,$(s))))
$(B)/obj/apps/k/%.o: $(K)/%.c
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HFLAGS) -DHOST_TEST -MMD -MP -c $< -o $@
$(B)/obj/apps/b/%.o: $(B)/%.c
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HFLAGS) -DHOST_TEST -MMD -MP -c $< -o $@
-include $(APPS_OBJ:.o=.d)
SRC_test_apps := $(APPS_OBJ)

SRC_test_icons  := $(K)/gui/icons.c $(K)/image/image.c $(K)/image/bmp.c $(K)/image/png.c \
  $(K)/image/inflate.c $(B)/gen/icons_builtin.c
SRC_test_image  := $(K)/image/image.c $(K)/image/bmp.c $(K)/image/png.c $(K)/image/inflate.c \
  $(B)/gen/images_builtin.c
SRC_fuzz_peload = $(SRC_test_peload)
SRC_test_pemod_disk = $(SRC_test_peload) $(K)/core/pemod.c $(K)/core/pemod_disk.c $(K)/fs/vfs.c $(K)/mm/heap.c $(K)/lib/format.c $(K)/fs/fat.c $(K)/block/block.c
SRC_test_peload := $(K)/core/ntver.c $(K)/core/pe_load.c $(K)/core/pe.c $(K)/core/dll.c $(K)/core/personality.c $(K)/route/apimap.c \
  $(K)/core/spark.c $(B)/gen/spark_table.c $(B)/gen/dll_builtin.c $(B)/gen/testdll_bin.c \
  $(K)/core/memmap.c $(K)/mm/pmm.c $(K)/mm/vmm.c
SRC_test_elf    := $(K)/core/elf.c
SRC_test_demoptr := $(K)/core/elf.c
SRC_test_usermap := $(K)/core/memmap.c $(K)/mm/pmm.c $(K)/mm/vmm.c
SRC_test_sched  := $(K)/core/sched.c tests/schedstubs.c
SRC_test_profile := $(K)/core/profile.c
SRC_test_logon   := $(K)/core/profile.c $(K)/gui/mouse.c $(K)/gui/kbd.c
SRC_test_keyroute := $(SRC_test_apps) $(K)/gui/keyroute.c
SRC_test_e2e     := $(SRC_test_apps) $(K)/gui/keyroute.c
SRC_test_vmmouse := $(K)/gui/vmmouse.c $(K)/gui/mouse.c
SRC_test_msgq   := $(K)/core/msgq.c
SRC_test_pci    := $(K)/core/pci.c $(K)/lib/format.c
SRC_test_inf    := $(K)/drivers/inf.c $(K)/lib/format.c
SRC_test_display := $(K)/drivers/display.c $(K)/core/pci.c $(K)/lib/format.c
SRC_test_gate = $(SRC_mkshot)
SRC_test_kjmp := 
SRC_test_netstack := $(K)/drivers/netstack.c $(K)/drivers/netip.c $(K)/drivers/netdhcp.c $(K)/drivers/netdns.c $(K)/drivers/nettcp.c $(K)/drivers/nethttp.c $(K)/drivers/netif.c $(K)/drivers/netwget.c $(K)/lib/md5.c $(K)/fs/vfs.c $(VFS_MEM) $(K)/drivers/pcm.c $(K)/fs/fat.c $(K)/block/block.c
SRC_test_net    := $(K)/drivers/net.c $(K)/core/pci.c $(K)/lib/format.c
SRC_test_drvmgr := $(DRV_SRC) $(K)/fs/vfs.c $(VFS_MEM) $(K)/lib/format.c $(K)/fs/fat.c
SRC_mkshot      := $(SRC_test_apps) $(K)/fs/sysgen.c $(K)/gui/keyroute.c
SRC_bench_frame := $(SRC_mkshot)
SRC_test_stress := $(SRC_mkshot)
SRC_test_ember := $(SRC_mkshot)
SRC_test_exe    := $(SRC_mkshot)
SRC_test_glapi  := $(SRC_mkshot)
SRC_test_rtl8139 := $(K)/drivers/rtl8139.c
SRC_test_e1000  := $(K)/drivers/e1000.c
SRC_test_ac97   := $(K)/drivers/ac97.c
SRC_test_games  := $(K)/gui/games.c $(K)/gui/draw.c $(K)/gui/theme.c $(K)/core/profile.c $(K)/gui/text.c \
                   $(K)/lib/format.c $(K)/console/font8x16.c $(B)/gen/font_ui.c
SRC_gamesdump   := $(SRC_test_games)
SRC_test_gl     := $(SRC_test_gui) $(K)/gpu/gl.c
SRC_test_vk     := $(SRC_test_gl) $(K)/gpu/vk.c
TESTNAMES := test_format test_memmap test_acpi test_bios_abi test_boot test_pmm test_vmm test_heap \
  test_sparkgui   test_cinder test_pci test_inf test_display test_net test_netstack test_kjmp test_gate test_drvmgr test_etime test_path test_route test_spark test_apimap test_dll test_ntver test_gui test_vfs test_image test_apps test_theme test_kbd test_keyroute test_e2e test_vmmouse test_msgq test_mouse fuzz_mouse test_sysgen test_text test_icons fuzz_parsers fuzz_peload fuzz_kbd test_pe test_peload test_elf test_stress test_games test_exe test_ember test_gl test_vk test_glapi test_e1000 test_rtl8139 test_ac97 test_sched test_switch test_gdt test_usermap test_cupmem test_trap
SRC_test_grants := $(K)/core/grants.c
SRC_test_filecalls := $(K)/core/spark_file.c $(K)/lib/format.c $(K)/fs/vfs.c $(VFS_MEM) $(K)/fs/fat.c $(K)/block/block.c
TESTNAMES := $(TESTNAMES) test_grants test_filecalls test_fbcon test_pemod test_block test_ata test_part test_fat test_mount test_ntfs test_profile test_logon test_reg
TESTS := $(patsubst %,$(B)/tests/%,$(TESTNAMES))
# A test binary is one gcc call over the tree's sources and the headers they include, and a
# one-step compile has no per-object .d to read back. So the dependency is named instead: every
# header in the tree. It costs a rebuild of the tests when a header changes, and it buys the thing
# that matters - a stale test binary cannot sit in build/ passing a check the source no longer
# makes. That is how a red test_gui survived a whole green suite after the 0.6.0-m1 cut.
TREE_HEADERS := $(shell find include kernel tests -name '*.h' 2>/dev/null)

.SECONDEXPANSION:
$(B)/tests/%: tests/%.c $$(SRC_$$*) $(HSTUB) tests/harness.h $(TREE_HEADERS)
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HFLAGS) -DHOST_TEST $< $(SRC_$*) $(HSTUB) -o $@
# The real switch.S, without the sanitizers: they cannot follow a stack that moves.
$(B)/tests/test_switch: tests/test_switch.c $(K)/arch/x86_64/switch.S tests/harness.h $(TREE_HEADERS)
	@mkdir -p $(dir $@)
	$(HOSTCC) -std=gnu17 -g -O1 -Wall -Wextra -Werror -Iinclude -Ikernel/include \
	  tests/test_switch.c $(K)/arch/x86_64/switch.S -o $@

# Takes the program as an argument, like demoelf, so it is not in the generic loop.
$(B)/tests/test_demoptr: tests/test_demoptr.c $(K)/core/elf.c $(HSTUB) tests/harness.h $(TREE_HEADERS)
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HFLAGS) -DHOST_TEST tests/test_demoptr.c $(K)/core/elf.c $(HSTUB) -o $@

test: $(TESTS) $(B)/tests/gamesdump $(B)/tests/test_demoptr $(SHAPE_BINS) $(MAP_BINS) $(B)/gen/spark_table.c $(B)/user/demo.elf
	@echo "== the embedded program, parsed by the kernel's own reader"
	@$(HOSTCC) $(HFLAGS) -DHOST_TEST tests/demoelf.c $(K)/core/elf.c $(HSTUB) -o $(B)/tests/demoelf
	@$(B)/tests/demoelf $(B)/user/demo.elf
	@echo "== the demo's own pointers against the user-pointer rule"
	@$(B)/tests/test_demoptr $(B)/user/demo.elf
	@rm -f $(B)/test-failures
	@echo "== tree: HEAD $$(git rev-parse --short HEAD)$$(git diff --quiet 2>/dev/null || echo ' + uncommitted changes')"
	@echo "== newest test binary: $$(ls -t $(TESTS) | head -1) built $$(date -r $$(ls -t $(TESTS) | head -1) '+%Y-%m-%d %H:%M:%S')"
	@for t in $(TESTS); do echo "== $$t"; EMBERIX_MAPS=$(B)/maps $$t || { echo "   !! $$t failed"; echo "$$t" >> $(B)/test-failures; }; done
	@$(PYTHON) tools/shapec.py shapes/windows-classic.lua $(B)/shapes/again.flxt --var user=Sam >/dev/null && \
	  cmp $(B)/shapes/again.flxt $(B)/shapes/windows-classic.flxt && echo "== shapec output is deterministic"
	@$(PYTHON) tools/sparkgen.py --check $(SPARK_LUA)
	@$(PYTHON) tools/apimapc.py core/lua/maps/win32.lua $(B)/maps/again.flxm >/dev/null && \
	  cmp $(B)/maps/again.flxm $(B)/maps/win32.flxm && echo "== apimapc output is deterministic"
	@$(PYTHON) tools/apimapc.py core/lua/dll/kernel32.lua $(B)/dll/again.flxm >/dev/null && \
	  cmp $(B)/dll/again.flxm $(B)/dll/kernel32.flxm && echo "== dll module compile is deterministic"
	@echo "== the C games dump their state for the Cinder twins to match"
	@mkdir -p $(B)/gen
	@$(B)/tests/gamesdump $(B)/gen/games_dump_c.txt
	@$(PYTHON) tools/luatest.py || { code=$$?; if [ $$code -eq 2 ]; then \
	  echo "   (Lua suite skipped: install lua5.4 or run 'pip install lupa')"; else exit $$code; fi; }
	@echo "== the volumes the writers left, judged by fsck.fat"
	@sh tools/fsck-volumes.sh
	@if [ -s $(B)/test-failures ]; then echo "== the tests that failed, in one list:"; sed 's/^/   /' $(B)/test-failures; echo "== $$(wc -l < $(B)/test-failures) of the test binaries above failed"; exit 1; fi
	@echo "all host tests passed: HEAD $$(git rev-parse --short HEAD)$$(git diff --quiet 2>/dev/null || echo ' + uncommitted changes'), newest test binary $$(date -r $$(ls -t $(TESTS) | head -1) '+%Y-%m-%d %H:%M:%S')"

# The shared core Lua files and the Cinder scripts, on a real Lua 5.4.
lua-test:
	@$(PYTHON) tools/luatest.py

# Boots both paths in QEMU with an isa-debug-exit device; needs qemu + OVMF.
test-qemu:
	$(MAKE) B=build-selftest SELFTEST=1 esp bios
	./tools/qemu-test.sh build-selftest "$(OVMF)"

check:
	@command -v cppcheck >/dev/null && cppcheck --error-exitcode=1 --enable=warning,portability -q -Iinclude -Ikernel/include kernel boot || echo "cppcheck not installed"
	@command -v clang-tidy >/dev/null && echo "run: clang-tidy $(KSRC_C) -- -Iinclude -Ikernel/include" || echo "clang-tidy not installed"

size: kernel
	@size $(B)/kernel.elf; ls -l $(B)/kernel.bin $(B)/BOOTX64.EFI $(B)/emberix-bios.img 2>/dev/null

# The mark's PNG assets in media/mark, rendered by the same drawing code the kernel runs, so an
# asset can never drift from what the system shows.
mark-assets: $(B)/tools/mkmark
	@mkdir -p media/mark
	@$(B)/tools/mkmark $(B)/tools
	@for f in $(B)/tools/mark-*.ppm $(B)/tools/social-preview.ppm $(B)/tools/social-preview-wave.ppm; do \
		ffmpeg -y -loglevel error -i $$f media/mark/$$(basename $$f .ppm).png || exit 1; \
	done
	@echo "media/mark: $$(ls media/mark | wc -l) PNGs"

$(B)/tools/mkmark: tools/mkmark.c $(K)/gui/mark.c $(K)/core/version.c $(K)/gui/draw.c $(K)/console/font8x16.c $(B)/gen/font_ui.c
	@mkdir -p $(B)/tools
	$(HOSTCC) $(HFLAGS) -DHOST_TEST $^ -o $@

clean:
	rm -rf build build-selftest

# Header dependencies. Without them a change to a header (version.h included) leaves stale
# objects in place: 0.4.2-m4 was briefly built with the 0.4.1 banner for exactly this reason.
-include $(KOBJ:.o=.d)

# a Win32 program calling a DLL that is written in Cinder (the Lua translator's end-to-end proof)
$(B)/wintest/luacall.o: tools/wintest/luacall.S
	@mkdir -p $(dir $@)
	$(CC) -c -mno-red-zone -fno-asynchronous-unwind-tables $< -o $@

$(B)/wintest/luacall.bin: $(B)/wintest/luacall.o tools/wintest/loop.ld
	ld -T tools/wintest/loop.ld -e _start -o $(B)/wintest/luacall.elf $<
	objcopy -O binary -j .text -j .data $(B)/wintest/luacall.elf $@

$(B)/testluacall.pe: $(B)/wintest/luacall.bin tools/mkpexe2.py
	$(PYTHON) tools/mkpexe2.py $@ $(B)/wintest/luacall.bin luamath.dll!Add luamath.dll!Mul \
	  luamath.dll!Shout luamath.dll!Boom kernel32.dll!ExitProcess

$(B)/gen/testluacall_bin.c: $(B)/testluacall.pe tools/bin2c.py
	@mkdir -p $(dir $@)
	$(PYTHON) tools/bin2c.py $@ testluacall=$(B)/testluacall.pe

$(B)/cinder/dll/%.cin: core/cinder/dll/%.cin tools/cinderbc.py
	@mkdir -p $(dir $@)
	$(PYTHON) tools/cinderbc.py $< $@

$(B)/gen/lua_dlls_builtin.c: $(B)/cinder/dll/luamath.cin tools/bin2c.py
	@mkdir -p $(dir $@)
	$(PYTHON) tools/bin2c.py $@ luamathdll=$(B)/cinder/dll/luamath.cin
