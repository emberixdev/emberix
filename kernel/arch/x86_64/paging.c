/* SPDX-License-Identifier: Apache-2.0 */
/* The x86-64 side of paging: loading CR3 and reading the kernel image layout. */
#include <kernel.h>
#include "cpu.h"
#include "../../mm/vmm.h"

extern char __kernel_start[], __kernel_end[], __text_end[], __rodata_start[], __rodata_end[], __data_start[];

void vmm_kernel_image(struct kimage *k)
{
	k->start = (uint64_t)(uintptr_t)__kernel_start;
	k->text_end = ALIGN_UP((uint64_t)(uintptr_t)__text_end, PAGE_SIZE);
	k->rodata_start = (uint64_t)(uintptr_t)__rodata_start;
	k->rodata_end = ALIGN_UP((uint64_t)(uintptr_t)__rodata_end, PAGE_SIZE);
	k->data_start = (uint64_t)(uintptr_t)__data_start;
	k->end = ALIGN_UP((uint64_t)(uintptr_t)__kernel_end, PAGE_SIZE);
}

void vmm_activate(const struct vmm_space *s)
{
	write_cr3(s->pml4);
}
