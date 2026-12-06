/* SPDX-License-Identifier: Apache-2.0 */
/* Panic path: no allocation, no locks, works before the framebuffer exists. */
#include <kernel.h>

/* The panic banner is the one message that takes the screen back from a console program: the
 * machine is dead, and a failure nobody can see is the worst outcome there is. */
extern void console_panic_takeover(void);
#include "../arch/x86_64/cpu.h"
#include "../arch/x86_64/trap.h"

extern char __kernel_start[], __kernel_end[], __text_start[], __text_end[];

static const char *const ember_art[] = {
	"      /\\_/\\      ",
	"     ( x.x )     ",
	"  ~~~ > ^ <  ~~~ ",
	"     /|   |\\     ",
	"    (_|___|_)    ",
};

static void banner(void)
{
	console_set_color(COL_BAD, COL_BG);
	kprintf("\n*** EMBERIX KERNEL PANIC ***\n\n");
	console_set_color(COL_EMBER, COL_BG);
	for (size_t i = 0; i < ARRAY_SIZE(ember_art); i++)
		kprintf("%s\n", ember_art[i]);
	kprintf("  Ember is sorry.\n\n");
	console_set_color(COL_FG, COL_BG);
}

static void backtrace(uint64_t rbp)
{
	uint64_t lo = (uint64_t)(uintptr_t)__kernel_start, hi = (uint64_t)(uintptr_t)__kernel_end;
	kprintf("Backtrace (resolve with: addr2line -e build/kernel.elf <addr>):\n");
	for (int depth = 0; depth < 16; depth++) {
		if (rbp < lo || rbp + 16 > hi || (rbp & 7))
			break;
		const uint64_t *frame = (const uint64_t *)(uintptr_t)rbp;
		uint64_t ret = frame[1];
		if (ret < (uint64_t)(uintptr_t)__text_start || ret >= (uint64_t)(uintptr_t)__text_end)
			break;
		kprintf("  #%d %016llx\n", depth, (unsigned long long)ret);
		if (frame[0] <= rbp)
			break;
		rbp = frame[0];
	}
}

static volatile int panicking;

static __noreturn void finish(uint64_t rbp)
{
	backtrace(rbp);
	kprintf("\nSystem halted. It is safe to power off.\n");
	halt_forever();
}

void kpanic(const char *fmt, ...)
{
	irq_disable();
	console_panic_takeover();
	if (panicking++)
		halt_forever();
	banner();
	va_list ap;
	va_start(ap, fmt);
	kvprintf(fmt, ap);
	va_end(ap);
	kprintf("\n\n");
	uint64_t rbp;
	__asm__ volatile("movq %%rbp, %0" : "=r"(rbp));
	finish(rbp);
}

static const char *const exc_name[32] = {
	"Divide error (#DE)", "Debug (#DB)", "Non-maskable interrupt", "Breakpoint (#BP)",
	"Overflow (#OF)", "Bound range exceeded (#BR)", "Invalid opcode (#UD)",
	"Device not available (#NM)", "Double fault (#DF)", "Coprocessor overrun",
	"Invalid TSS (#TS)", "Segment not present (#NP)", "Stack-segment fault (#SS)",
	"General protection fault (#GP)", "Page fault (#PF)", "Reserved",
	"x87 floating point (#MF)", "Alignment check (#AC)", "Machine check (#MC)",
	"SIMD floating point (#XM)", "Virtualization (#VE)", "Control protection (#CP)",
	"Reserved", "Reserved", "Reserved", "Reserved", "Reserved", "Reserved",
	"Hypervisor injection (#HV)", "VMM communication (#VC)", "Security (#SX)", "Reserved",
};

void exception_panic(const struct trapframe *tf)
{
	irq_disable();
	console_panic_takeover();
	if (panicking++)
		halt_forever();
	banner();
	kprintf("CPU exception %llu: %s\n", (unsigned long long)tf->vector,
		tf->vector < 32 ? exc_name[tf->vector] : "?");
	kprintf("error code %#llx  rip %016llx  cs %04llx  rflags %016llx\n",
		(unsigned long long)tf->error, (unsigned long long)tf->rip,
		(unsigned long long)tf->cs, (unsigned long long)tf->rflags);
	if (tf->vector == 14) {
		uint64_t e = tf->error;
		kprintf("page fault at %016llx: %s, %s, %s%s\n", (unsigned long long)read_cr2(),
			(e & 1) ? "protection violation" : "page not present",
			(e & 2) ? "write" : "read", (e & 4) ? "user" : "kernel",
			(e & 16) ? ", instruction fetch" : "");
	}
	kprintf("rax %016llx rbx %016llx rcx %016llx rdx %016llx\n",
		(unsigned long long)tf->rax, (unsigned long long)tf->rbx,
		(unsigned long long)tf->rcx, (unsigned long long)tf->rdx);
	kprintf("rsi %016llx rdi %016llx rbp %016llx rsp %016llx\n",
		(unsigned long long)tf->rsi, (unsigned long long)tf->rdi,
		(unsigned long long)tf->rbp, (unsigned long long)tf->rsp);
	kprintf("r8  %016llx r9  %016llx r10 %016llx r11 %016llx\n",
		(unsigned long long)tf->r8, (unsigned long long)tf->r9,
		(unsigned long long)tf->r10, (unsigned long long)tf->r11);
	kprintf("r12 %016llx r13 %016llx r14 %016llx r15 %016llx\n",
		(unsigned long long)tf->r12, (unsigned long long)tf->r13,
		(unsigned long long)tf->r14, (unsigned long long)tf->r15);
	kprintf("cr0 %016llx cr2 %016llx cr3 %016llx cr4 %016llx\n",
		(unsigned long long)read_cr0(), (unsigned long long)read_cr2(),
		(unsigned long long)read_cr3(), (unsigned long long)read_cr4());
	kprintf("\nOops: the first line of the backtrace is the faulting rip.\n");
	kprintf("  #-1 %016llx\n", (unsigned long long)tf->rip);
	finish(tf->rbp);
}

/* ---- stack protector support (-mstack-protector-guard=global) ---- */
uintptr_t __stack_chk_guard = 0xE3B0C44298FC1C00UL;

__noreturn void __stack_chk_fail(void)
{
	kpanic("stack smashing detected (kernel stack canary was overwritten)");
}

/* Runs before kmain, on the new stack, with the canary check disabled for itself. */
uint64_t g_boot_arg, g_boot_magic, g_entry_tsc;

__attribute__((no_stack_protector)) void kernel_early(uint64_t arg, uint64_t magic, uint64_t tsc)
{
	g_boot_arg = arg;
	g_boot_magic = magic;
	g_entry_tsc = tsc;

	uint64_t seed = rdtsc() * 0x9E3779B97F4A7C15ULL ^ tsc;
	uint64_t r = 0;
	uint8_t ok = 0;
	/* RDRAND on CPUs without it raises #UD; probe CPUID leaf 1 ECX bit 30 first. */
	uint32_t a, b, c, d;
	cpuid(1, 0, &a, &b, &c, &d);
	if (c & (1u << 30)) {
		for (int i = 0; i < 10 && !ok; i++)
			__asm__ volatile("rdrand %0; setc %1" : "=r"(r), "=qm"(ok));
	}
	seed ^= ok ? r : 0;
	__stack_chk_guard = (uintptr_t)(seed & ~0xFFULL);   /* low byte zero stops string overruns */
}
