/* SPDX-License-Identifier: Apache-2.0 */
/* Boot-protocol ABI checks (the static asserts in the headers do the heavy lifting). */
#include <emberix/bios_handoff.h>
#include <emberix/bootinfo.h>
#include <emberix/layout.h>
#include "harness.h"

int main(void)
{
	CHECK(sizeof(struct eb_bios_handoff) == 0x200 + BIOS_MAX_E820 * 24);
	CHECK(BIOS_HANDOFF_ADDR + sizeof(struct eb_bios_handoff) <= 0x7000);   /* below the stage-2 stack */
	CHECK(sizeof(struct eb_bootinfo) <= 4096);                           /* loader gives one page */
	CHECK(sizeof(struct eb_efi_mem_desc) == 40);
	CHECK(sizeof(struct eb_e820_entry) == 24);
	CHECK(BIOS_HANDOFF_MAGIC == (uint32_t)('E' | 'M' << 8 | 'B' << 16 | 'X' << 24));
	CHECK(EMBERIX_BOOT_MAGIC_BIOS == (uint32_t)('B' | 'I' << 8 | 'O' << 16 | 'S' << 24));
	CHECK(EMBERIX_BOOT_MAGIC_UEFI == (uint32_t)('U' | 'E' << 8 | 'F' << 16 | 'I' << 24));
	TEST_DONE();
}
