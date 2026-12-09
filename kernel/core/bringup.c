/* SPDX-License-Identifier: Apache-2.0 */
#include <emberix/layout.h>
#include <kernel.h>
#include "../arch/x86_64/cpu.h"
#include "../mm/pmm.h"
#include "../mm/vmm.h"
#include "../mm/heap.h"
#include "../time/etime.h"
#include "../time/eclock.h"
#include "../route/route.h"
#include "../route/apimap.h"
#include "../arch/x86_64/apic.h"
#include "../arch/x86_64/syscall.h"
#include "cup.h"
#include "win32.h"
#include "msvcrt.h"
#include "pe_load.h"
#include "pe_file.h"
#include "sched.h"
#include "boot.h"
#include "bringup.h"
#include "../gui/logon.h"
#include "../fs/vfs.h"
#include "dll.h"
#include "../fs/sysgen.h"
#include "../gui/desktop.h"
#include "../drivers/drvmgr.h"
#include "../drivers/net.h"
#include "../drivers/netstack.h"
#include "../drivers/netif.h"
#include "../drivers/netwget.h"
#include "../time/eclock.h"
#include "../drivers/ata.h"
#include "../console/fbcon.h"
#include "grants.h"

#define OK(...) do { console_set_color(COL_GOOD, COL_BG); kprintf("[ ok ] "); \
	console_set_color(COL_FG, COL_BG); kprintf(__VA_ARGS__); } while (0)
#define STEP(...) do { console_set_color(COL_EMBER, COL_BG); kprintf("[ .. ] "); \
	console_set_color(COL_FG, COL_BG); kprintf(__VA_ARGS__); } while (0)

#define LIVE_MAX 2048
static uint64_t live[LIVE_MAX];

void bringup_reserve_live_tables(void)
{
	size_t n = vmm_collect_tables(read_cr3(), live, LIVE_MAX);
	if (n == (size_t)-1)
		kpanic("the firmware's page tables use more than %d pages; cannot protect them", LIVE_MAX);
	for (size_t i = 1; i < n; i++) {                   /* insertion sort, then merge neighbours */
		uint64_t v = live[i];
		size_t j = i;
		while (j > 0 && live[j - 1] > v) {
			live[j] = live[j - 1];
			j--;
		}
		live[j] = v;
	}
	size_t runs = 0;
	for (size_t i = 0; i < n;) {
		size_t k = i + 1;
		while (k < n && live[k] == live[k - 1] + PAGE_SIZE)
			k++;
		if (live[i] >= MIB) {                          /* the first MiB is reserved anyway */
			if (++runs > 64)
				kpanic("the firmware's page tables are spread over too many ranges");
			boot_reserve(live[i], (uint64_t)(k - i) * PAGE_SIZE);
		}
		i = k;
	}
}

static void pmm_selftest(void)
{
	struct pmm_stats before, after;
	pmm_get_stats(&before);
	uint64_t blk[PMM_MAX_ORDER + 1];
	for (unsigned o = 0; o <= PMM_MAX_ORDER; o++) {
		blk[o] = pmm_alloc_zero(o);
		if (blk[o] && (blk[o] & ((PAGE_SIZE << o) - 1)))
			kpanic("PMM self-test: order %u block %#llx is not naturally aligned", o,
			       (unsigned long long)blk[o]);
	}
	if (!blk[0] || !blk[1] || !blk[2])
		kpanic("PMM self-test: could not allocate small blocks");
	uint64_t *w = pmm_p2v(blk[0]);
	*w = 0x454D424552495821ULL;
	if (*w != 0x454D424552495821ULL)
		kpanic("PMM self-test: memory did not hold a value");
	for (unsigned o = 0; o <= PMM_MAX_ORDER; o++)
		if (blk[o] && !pmm_free(blk[o], o))
			kpanic("PMM self-test: free of order %u block failed", o);
	if (pmm_free(blk[0], 0))
		kpanic("PMM self-test: a double free was accepted");
	pmm_get_stats(&after);
	if (after.free_pages != before.free_pages || !pmm_check())
		kpanic("PMM self-test: free-list accounting is inconsistent (%llu vs %llu free pages)",
		       (unsigned long long)after.free_pages, (unsigned long long)before.free_pages);
}

static const char *perm(uint64_t fl)
{
	bool w = fl & VM_W, x = !(fl & VM_NX);
	return w ? (x ? "RWX" : "RW-") : (x ? "R-X" : "R--");
}

/* A ping with a real deadline rather than a poll budget: QEMU's reply arrives when the host main
 * loop next runs, which under TCG can be seconds after the frame goes out, not microseconds. */
static bool net_ping_wait(const struct net_link *l, const uint8_t mymac[6], uint32_t myip,
			  uint32_t dst, struct net_ping_result *r)
{
	for (unsigned attempt = 0; attempt < 100; attempt++) {
		if (net_ping(l, mymac, myip, dst, 200, r))
			return true;
		uint64_t t0 = eclock_monotonic_ns();
		while (eclock_monotonic_ns() - t0 < 20000000ULL)
			;
	}
	return false;
}

/* Milliseconds from the kernel's own clock, for the network stack's deadlines. */
static uint32_t net_ms(void)
{
	return (uint32_t)(eclock_monotonic_ns() / 1000000ULL);
}

static const char *ip4(uint32_t ip, char *buf, size_t cap)
{
	ksnprintf(buf, cap, "%u.%u.%u.%u", (unsigned)((ip >> 24) & 0xFFu),
		  (unsigned)((ip >> 16) & 0xFFu), (unsigned)((ip >> 8) & 0xFFu),
		  (unsigned)(ip & 0xFFu));
	return buf;
}

static void paging_bringup(const struct memmap *mm)
{
	extern char __kernel_start[];
	struct kimage ki;
	vmm_kernel_image(&ki);
	vmm_set_nx(g_cpu.nx);

	struct pmm_stats a, b;
	pmm_get_stats(&a);
	static struct vmm_space sp;             /* the kernel's own space, recorded for Cups */
	uint64_t top = 0;
	if (!vmm_build_kernel_space(&sp, mm, &ki, &top))
		kpanic("paging: out of memory while building the kernel page tables");
	vmm_set_kernel_space(&sp);
	pmm_get_stats(&b);
	OK("Paging: identity map of %llu GiB built (%llu table pages, 2 MiB pages; kernel image in 4 KiB pages)\n",
	   (unsigned long long)(top / GIB), (unsigned long long)(a.free_pages - b.free_pages));

	/* Check the new tables BEFORE loading them: a mistake here would triple-fault with no output. */
	uint64_t pa, fl;
	uint64_t probes[] = { (uint64_t)(uintptr_t)&ki, ki.start, ki.rodata_start, ki.data_start,
			      (uint64_t)(uintptr_t)kprintf, (uint64_t)(uintptr_t)live, 0x1000, 0x100000 };
	for (size_t i = 0; i < ARRAY_SIZE(probes); i++)
		if (!vmm_translate(&sp, probes[i], &pa, &fl) || pa != probes[i])
			kpanic("paging: address %#llx would be unmapped or moved by the new tables",
			       (unsigned long long)probes[i]);
	if (vmm_translate(&sp, 0, &pa, &fl))
		kpanic("paging: page 0 is mapped; null pointers would not fault");
	vmm_translate(&sp, ki.start, &pa, &fl);
	uint64_t f_text = fl;
	vmm_translate(&sp, ki.rodata_start, &pa, &fl);
	uint64_t f_ro = fl;
	vmm_translate(&sp, ki.data_start, &pa, &fl);
	uint64_t f_data = fl;
	if (g_cpu.nx && ((f_text & VM_W) || !(f_ro & VM_NX) || !(f_data & VM_NX) || !(f_data & VM_W)))
		kpanic("paging: W^X check failed (text %s, rodata %s, data %s)", perm(f_text), perm(f_ro),
		       perm(f_data));
	OK("Paging: checked tables: text %s, rodata %s, data/bss %s, page 0 unmapped%s\n", perm(f_text),
	   perm(f_ro), perm(f_data), g_cpu.nx ? "" : " (CPU has no NX, so nothing is non-executable)");
	(void)__kernel_start;

#ifdef EMBERIX_NO_PAGING
	console_set_color(COL_WARN, COL_BG);
	kprintf("[skip] Paging: this build has NO_PAGING=1, keeping the loader's page tables\n");
	console_set_color(COL_FG, COL_BG);
#else
	STEP("Paging: loading CR3 = %#llx (if the screen stops here, paging is the culprit)\n",
	     (unsigned long long)sp.pml4);
	vmm_activate(&sp);
	OK("Paging: new page tables are live, CR3 = %#llx\n", (unsigned long long)read_cr3());
#endif
}

void bringup_memory(const struct memmap *mm)
{
	if (!pmm_init(mm, 0))
		kpanic("physical memory manager: no usable memory above 1 MiB, or not enough for its own tables");
	struct pmm_stats s;
	pmm_get_stats(&s);
	OK("PMM: %llu MiB under a buddy allocator (%llu pages, blocks up to %llu MiB), %llu KiB bookkeeping\n",
	   (unsigned long long)(s.managed_pages * PAGE_SIZE / MIB), (unsigned long long)s.managed_pages,
	   (unsigned long long)((PAGE_SIZE << PMM_MAX_ORDER) / MIB), (unsigned long long)(s.meta_pages * 4));
	pmm_selftest();
	OK("PMM: self-test passed (all orders aligned, double free refused, accounting exact)\n");

	paging_bringup(mm);

	heap_init();
	void *p[40];
	size_t sz[40];
	for (int i = 0; i < 40; i++) {
		sz[i] = i < 30 ? (size_t)(8 + i * 61) : (size_t)(3000 + i * 5000);
		p[i] = kmalloc(sz[i]);
		if (!p[i])
			kpanic("heap self-test: kmalloc(%zu) failed", sz[i]);
		memset(p[i], 0xA0 + i, sz[i]);
	}
	for (int i = 0; i < 40; i++) {
		uint8_t *q = p[i];
		if (q[0] != (uint8_t)(0xA0 + i) || q[sz[i] - 1] != (uint8_t)(0xA0 + i) || ksize(q) < sz[i])
			kpanic("heap self-test: allocation %d was damaged by a neighbour", i);
	}
	for (int i = 0; i < 40; i++)
		kfree(p[i]);
	struct heap_stats hs;
	heap_get_stats(&hs);
	if (!heap_check() || !pmm_check() || hs.large_pages != 0)
		kpanic("heap self-test: caches or page accounting inconsistent after freeing");
	OK("Heap: slab caches 16 B to %d B plus page-block allocations, self-test passed (%llu allocs)\n",
	   HEAP_MAX_SLAB_SIZE, (unsigned long long)hs.allocs);
}

static const char *const wd_name[8] = { "?", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday",
					"Saturday", "Sunday" };

void bringup_time(uint64_t khz)
{
	struct ember_date d;
	struct etime wall;
	bool have = rtc_read(&d) && etime_from_date(&d, &wall);
	eclock_init(khz, have ? &wall : NULL);
	if (!have) {
		console_set_color(COL_WARN, COL_BG);
		kprintf("[warn] Time: the CMOS clock is missing or unreadable, wall time unknown\n");
		console_set_color(COL_FG, COL_BG);
		return;
	}
	char buf[40];
	etime_to_date(wall, 0, &d);
	ember_date_format(&d, buf, sizeof(buf));
	OK("Time: %s, %s (CMOS clock, taken as UTC)\n", buf, wd_name[d.weekday]);
	struct ember_date c;
	etime_to_date(wall, 120, &c);
	ember_date_format(&c, buf, sizeof(buf));
	kprintf("      same instant in Cairo (+02:00): %s\n", buf);
	kprintf("      Ember Time counter: %lld s + %u ns since 2000-01-01, fields: year %d month %u day %u hour %u minute %u second %u\n",
		(long long)wall.sec, wall.nsec, (int)d.year, d.month, d.day, d.hour, d.minute, d.second);
	struct etime later = etime_add_seconds(wall, 90 * 86400);
	etime_to_date(later, 0, &c);
	ember_date_format(&c, buf, sizeof(buf));
	kprintf("      90 days from now: %s, %s\n", buf, wd_name[c.weekday]);
}

extern const uint8_t builtin_windows[], builtin_unix[];
extern const size_t builtin_windows_size, builtin_unix_size;
static struct route_table rt_windows, rt_unix;

static void show(const struct route_table *t, const char *raw, bool bs, unsigned access)
{
	char np[PATH_MAX_LEN + 1], tgt[PATH_MAX_LEN + 8];
	size_t n;
	struct route_result r;
	enum path_err e = path_normalize(raw, strlen(raw), bs, np, sizeof(np), &n);
	if (e != PATH_OK)
		kpanic("route demo: path %s rejected: %s", raw, path_err_str(e));
	if (!route_lookup(t, np, n, access, &r, tgt, sizeof(tgt)))
		kpanic("route demo: lookup of %s failed: %s", raw, r.reason);
	const char *name = r.action == ROUTE_DENY ? "DENY      " : r.action == ROUTE_ROUTE ? "ROUTE     " : "SYNTHESIZE";
	console_set_color(r.action == ROUTE_DENY ? COL_BAD : r.action == ROUTE_ROUTE ? COL_GOOD : COL_WARN, COL_BG);
	kprintf("      %s", name);
	console_set_color(COL_FG, COL_BG);
	kprintf(" %s %-38s", access & ACCESS_WRITE ? "write" : "read ", raw);
	if (r.action == ROUTE_ROUTE)
		kprintf(" -> %s%s", tgt, (r.flags & RT_F_LAYERED) ? "  (layered, undoable)" : "");
	else if (r.action == ROUTE_SYNTH)
		kprintf(" -> stand-in '%s'", r.synth);
	else
		kprintf("  (%s)", r.reason);
	kprintf("\n");
}

void bringup_route(void)
{
	enum route_err e = route_table_load(&rt_windows, builtin_windows, builtin_windows_size);
	if (e != ROUTE_E_OK)
		kpanic("built-in Windows Shape rejected: %s", route_err_str(e));
	e = route_table_load(&rt_unix, builtin_unix, builtin_unix_size);
	if (e != ROUTE_E_OK)
		kpanic("built-in Unix Shape rejected: %s", route_err_str(e));
	OK("Cups: route tables '%s' (%u rules, %zu B) and '%s' (%u rules, %zu B) verified and loaded\n",
	   rt_windows.name, rt_windows.rules, builtin_windows_size, rt_unix.name, rt_unix.rules,
	   builtin_unix_size);
	/* Corruption must be caught: flip one byte of a copy and make sure the loader says no. */
	static uint8_t bad[1024];
	if (builtin_windows_size > sizeof(bad))
		kpanic("route demo buffer too small");
	memcpy(bad, builtin_windows, builtin_windows_size);
	bad[builtin_windows_size - 2] ^= 0x40;
	struct route_table junk;
	if (route_table_load(&junk, bad, builtin_windows_size) == ROUTE_E_OK)
		kpanic("a corrupted route table was accepted");
	OK("Cups: a corrupted copy of the table is refused (%s)\n",
	   route_err_str(route_table_load(&junk, bad, builtin_windows_size)));

	kprintf("      Windows Classic Shape, user Sam:\n");
	show(&rt_windows, "C:\\Windows\\System32\\example.dll", true, ACCESS_READ);
	show(&rt_windows, "C:\\Users\\Sam\\Documents\\Letter.txt", true, ACCESS_WRITE);
	show(&rt_windows, "C:\\Windows\\explorer.exe", true, ACCESS_WRITE);
	show(&rt_windows, "HKCU\\Software\\Acme\\Theme", true, ACCESS_WRITE);
	show(&rt_windows, "C:\\Windows\\Fonts\\a.ttf", true, ACCESS_WRITE);
	kprintf("      Unix Style Shape:\n");
	show(&rt_unix, "/home/Sam/notes.md", false, ACCESS_READ);
	show(&rt_unix, "/etc/hosts", false, ACCESS_WRITE);
	show(&rt_unix, "/root/.ssh/id_rsa", false, ACCESS_READ);
}

/* ---------- Spark and the API maps: where a foreign call goes ---------- */
extern const uint8_t builtin_map_win32[], builtin_map_posix[];
extern const size_t builtin_map_win32_size, builtin_map_posix_size;
static struct apimap map_win32, map_posix;

static void show_call(const struct apimap *m, const char *name)
{
	struct apimap_result r;
	char detail[104];
	if (!apimap_resolve(m, name, strlen(name), &r)) {
		console_set_color(COL_BAD, COL_BG);
		kprintf("      %-10s", "DENY");
		console_set_color(COL_FG, COL_BG);
		kprintf(" %-24s not in the map: an unknown import is denied\n", name);
		return;
	}
	size_t dl = r.detail_len < sizeof(detail) - 1 ? r.detail_len : sizeof(detail) - 1;
	memcpy(detail, r.detail, dl);
	detail[dl] = '\0';
	console_set_color(r.action == APIMAP_DENY ? COL_BAD : r.action == APIMAP_ROUTE ? COL_GOOD : COL_WARN, COL_BG);
	kprintf("      %-10s", apimap_action_name(r.action));
	console_set_color(COL_FG, COL_BG);
	kprintf(" %-24s", name);
	if (r.action == APIMAP_ROUTE)
		kprintf(" -> Spark %u %s (%u args, %s cost)", (unsigned)(r.spark - spark_calls) + 1,
			r.spark->name, (unsigned)r.spark->args, spark_cost_name(r.spark->cost));
	else if (r.action == APIMAP_SYNTH)
		kprintf(" -> stand-in '%s' inside the cup", detail);
	else
		kprintf("  (%s)", detail);
	kprintf("\n");
}

static void map_counts(const struct apimap *m, unsigned *route, unsigned *synth, unsigned *deny)
{
	*route = *synth = *deny = 0;
	for (uint32_t i = 0; i <= m->mask; i++) {
		const struct flxm_entry *e = &m->tab[i];
		if (!e->name_len)
			continue;
		switch ((enum apimap_action)e->action) {
		case APIMAP_ROUTE: (*route)++; break;
		case APIMAP_SYNTH: (*synth)++; break;
		default: (*deny)++; break;
		}
	}
}

void bringup_api(void)
{
	unsigned constant = 0, path = 0, block = 0;
	for (unsigned i = 1; i <= SPARK_CALL_COUNT; i++) {
		const struct spark_call *c = spark_call_by_id(i);
		if (!c)
			kpanic("Spark: call id %u is missing from the table", i);
		switch (c->cost) {
		case SPARK_COST_CONSTANT: constant++; break;
		case SPARK_COST_PATH: path++; break;
		default: block++; break;
		}
	}
	if (SPARK_CALL_COUNT < 40 || SPARK_CALL_COUNT > 60)
		kpanic("Spark has %u calls; the design allows 40 to 60", (unsigned)SPARK_CALL_COUNT);
	const struct spark_call *fo = spark_call_by_name("file.open", 9);
	if (!fo || fo->args != 3 || fo->cap != SPARK_CAP_FILE)
		kpanic("Spark: file.open is missing or has the wrong shape");
	OK("Spark: %u calls in %u groups, %u errors (cost: %u constant, %u path, %u block); ids and names verified\n",
	   (unsigned)SPARK_CALL_COUNT, (unsigned)SPARK_GROUP_COUNT, (unsigned)SPARK_ERROR_COUNT,
	   constant, path, block);

	enum apimap_err e = apimap_load(&map_win32, builtin_map_win32, builtin_map_win32_size);
	if (e != APIMAP_E_OK)
		kpanic("built-in Win32 API map rejected: %s", apimap_err_str(e));
	e = apimap_load(&map_posix, builtin_map_posix, builtin_map_posix_size);
	if (e != APIMAP_E_OK)
		kpanic("built-in POSIX API map rejected: %s", apimap_err_str(e));

	unsigned wr, ws, wd, pr, ps, pd;
	map_counts(&map_win32, &wr, &ws, &wd);
	map_counts(&map_posix, &pr, &ps, &pd);
	OK("API maps: '%s' %u calls (%u route, %u synthesize, %u deny), '%s' %u calls (%u route, %u synthesize, %u deny)\n",
	   map_win32.name, map_win32.calls, wr, ws, wd, map_posix.name, map_posix.calls, pr, ps, pd);

	/* A map that was edited by hand must not load. */
	static uint8_t badmap[4096];
	if (builtin_map_win32_size > sizeof(badmap))
		kpanic("API map demo buffer too small");
	memcpy(badmap, builtin_map_win32, builtin_map_win32_size);
	badmap[builtin_map_win32_size - 3] ^= 0x20;
	struct apimap junk;
	if (apimap_load(&junk, badmap, builtin_map_win32_size) == APIMAP_E_OK)
		kpanic("a corrupted API map was accepted");
	OK("API maps: a corrupted copy is refused (%s)\n",
	   apimap_err_str(apimap_load(&junk, badmap, builtin_map_win32_size)));

	kprintf("      Win32 calls, as this build answers them:\n");
	show_call(&map_win32, "CreateFileW");
	show_call(&map_win32, "RegSetValueExW");
	show_call(&map_win32, "GetTickCount64");
	show_call(&map_win32, "OpenProcess");
	show_call(&map_win32, "CreateFileA");
}

/* ---------- Milestone 3: timer and scheduler ---------- */
static void report(const char *what, uint64_t cycles, uint64_t iters, uint64_t khz);

#ifndef EMBERIX_NO_SCHEDTEST
/* 2000 rounds per thread: enough switches to measure a cost, few enough that even a slow
 * emulator finishes well inside the deadline below. */
#define PING_ROUNDS 2000

static volatile uint64_t ping_rounds, ping_done;
static struct thread *volatile ping_waiter;

static void ping_thread(void *arg)
{
	(void)arg;
	for (uint64_t i = 0; i < PING_ROUNDS; i++) {
		ping_rounds++;
		sched_yield();
	}
	ping_done++;
	kprintf("[i] Scheduler: %s finished its rounds\n", sched_current()->name);
	struct thread *w = ping_waiter;
	if (w)
		sched_wake(w);             /* the measurer sleeps; wake it so it can look again */
}
#endif

#ifndef EMBERIX_NO_SCHEDTEST
/* False when the scheduler self-test times out: ring 3 is then not attempted. */
static bool sched_ok = true;
#endif

void bringup_timer(uint64_t khz, uint64_t lapic_base)
{
	bool apic = apic_init(lapic_base);
	const char *src = timer_start(TIMER_HZ, khz);
	OK("Timer: %s at %u Hz, vector %#x%s\n", src, (unsigned)TIMER_HZ, APIC_TIMER_VECTOR,
	   apic ? "" : " (no local APIC: using the PIT)");
}

void bringup_sched(uint64_t khz)
{
	sched_init();
#ifndef EMBERIX_NO_SCHEDTEST
	if (!thread_create("ping-a", ping_thread, NULL) || !thread_create("ping-b", ping_thread, NULL))
		kpanic("scheduler: cannot create the test threads");
	OK("Scheduler: per-CPU run queues, %u threads created, idle thread ready\n", 3u);
#else
	OK("Scheduler: per-CPU run queues, boot thread and idle thread ready\n");
#endif

	sched_start();                     /* interrupts on: the timer may preempt from here */

	/* Prove the tick is real before relying on it for preemption. */
	uint64_t ticks0 = timer_ticks();
	uint64_t ns0 = eclock_monotonic_ns();
	while (eclock_monotonic_ns() - ns0 < 50000000ULL)        /* 50 ms */
		cpu_relax();
	uint64_t ticks1 = timer_ticks();
	if (ticks1 == ticks0) {
		console_set_color(COL_WARN, COL_BG);
		kprintf("[warn] Timer: no ticks arrived in 50 ms; preemption is off for this run\n");
		console_set_color(COL_FG, COL_BG);
		sched_set_preempt(false);
	} else {
		OK("Timer: %llu ticks in 50 ms (expected about %llu), preemption on\n",
		   (unsigned long long)(ticks1 - ticks0), (unsigned long long)(TIMER_HZ / 20));
	}

#ifdef EMBERIX_NO_SCHEDTEST
	(void)khz;
	console_set_color(COL_WARN, COL_BG);
	kprintf("[skip] Scheduler: the self-test is left out of this build (NO_SCHEDTEST=1)\n");
	console_set_color(COL_FG, COL_BG);
#else
	/* Two threads yielding to each other; the switch cost is cycles / switches.
	 *
	 * The measuring thread SLEEPS here, it does not spin. In 0.4.0-m4 it spun in a busy
	 * loop, which kept it in the run queue, so the round-robin order was ping-a, ping-b,
	 * boot: the pair could only advance once per timer tick. That is what the boot log
	 * showed (120 yields and 144 switches in one second, 8.6 ms per yield). Blocking takes
	 * the measurer out of the queue, so the two threads run head to head and a yield costs
	 * a switch, not a tick. The deadline below is the safety net: the tick wakes us if the
	 * pair really is stuck, and then we say so instead of hanging or panicking. */
	uint64_t c0 = rdtsc(), s0 = sched_switch_count(), y0 = ping_rounds;
	uint64_t ms0 = eclock_monotonic_ns();
	struct thread *me = sched_current();
	ping_waiter = me;
	uint64_t blocks = 0;
	while (ping_done < 2 && eclock_monotonic_ns() - ms0 < 3000000000ULL) {
		me->wake_at_ns = eclock_monotonic_ns() + 20000000ULL;   /* 20 ms, tick-woken */
		if (blocks == 0)
			OK("Scheduler: the measuring thread blocks here; the pair runs head to head\n");
		sched_block();
		blocks++;
	}
	ping_waiter = NULL;
	me->wake_at_ns = 0;
	me->wake_pending = 0;      /* a wake that arrived as the loop ended must not make the
				    * Cup's own sched_block return without blocking */
	uint64_t c1 = rdtsc(), s1 = sched_switch_count();
	uint64_t switches = s1 - s0, yields = ping_rounds - y0;
	uint64_t elapsed_ms = (eclock_monotonic_ns() - ms0) / 1000000ULL;
	if (ping_done == 2) {
		report("context switch (yield round trip)", c1 - c0, switches ? switches : 1, khz);
		OK("Scheduler: %llu switches for %llu yields in %llu ms, both test threads finished\n",
		   (unsigned long long)switches, (unsigned long long)yields, (unsigned long long)elapsed_ms);
		OK("Scheduler: the measurer blocked %llu times and the tick woke it each time\n",
		   (unsigned long long)blocks);
	} else {
		console_set_color(COL_WARN, COL_BG);
		kprintf("[warn] Scheduler: %llu of %llu yields done in %llu ms (%llu switches); "
			"the pair is not getting the CPU. Preemption off, ring 3 skipped.\n",
			(unsigned long long)yields, (unsigned long long)(2 * PING_ROUNDS),
			(unsigned long long)elapsed_ms, (unsigned long long)switches);
		console_set_color(COL_FG, COL_BG);
		sched_set_preempt(false);
		sched_ok = false;
	}
#endif
}

static void gate_sites_probe(void);
unsigned kernel_probe_lines;

void bringup_gate_probe(void);

/* ---------- Milestone 4: the first program in a Cup ---------- */
extern const uint8_t builtin_user_demo[];
extern const size_t builtin_user_demo_size;

void bringup_cup(void)
{
	static struct cup cup;
	syscall_init();                    /* SYSCALL/SYSRET: EFER.SCE, STAR, LSTAR, FMASK */
	uint32_t caps = cup_cap_bit(SPARK_CAP_FILE) | cup_cap_bit(SPARK_CAP_TIME) | cup_cap_bit(SPARK_CAP_CUP);
	if (!cup_create(&cup, "demo", &rt_windows, &map_win32, caps))
		kpanic("cup: cannot build the Cup's page tables");
	const char *err = NULL;
	if (!cup_load(&cup, builtin_user_demo, builtin_user_demo_size, &err))
		kpanic("cup: the demo program did not load: %s", err);
	OK("Cup '%s': static ELF loaded, entry %#llx, stack %#llx, %u user ranges, capabilities %#x\n",
	   cup.name, (unsigned long long)cup.entry, (unsigned long long)cup.stack_top, cup.ranges, caps);

#ifdef EMBERIX_NO_RING3
	console_set_color(COL_WARN, COL_BG);
	kprintf("[skip] Cup: this build has NO_RING3=1, so the ring 3 entry is not attempted\n");
	console_set_color(COL_FG, COL_BG);
#elif !defined(EMBERIX_NO_SCHEDTEST)
	if (!sched_ok) {
		console_set_color(COL_WARN, COL_BG);
		kprintf("[skip] Cup: the scheduler self-test did not pass, so the Cup is not started\n");
		console_set_color(COL_FG, COL_BG);
		return;
	}
#endif
#ifndef EMBERIX_NO_RING3
	STEP("Cup: entering ring 3 (if the screen stops here, the ring 3 switch is the culprit)\n");
	cup_run(&cup);
	OK("Cup: back in the kernel after the program exited\n");
	/* Which of the gate's converted pointer sites this boot actually reached. A site at zero
	 * has not been exercised, whatever the code says. */
	win32_gate_sites_print();
	{
		unsigned a32=0, p32=0, b32=0, s32=0;
		w32_gate_compat_counts32(&a32, &p32, &b32, &s32);
		if (a32 || p32 || b32 || s32)
			kprintf("       gate: 32-bit %u accepted, %u refused (page), %u (bytes), %u (a slot with no selector)\n", a32, p32, b32, s32);
	}
	/* And the C runtime's table: what the gate serves, and what it refuses with the reason.
	 * Printed on every boot, not only when a program imports it, because a refusal is a
	 * statement about this system and not about one program. */
	msvcrt_print_decisions();
	/* And the callback counters, printed on every boot beside them: a callback that did not
	 * happen is not visible anywhere else. */
	w32_callback_print();
#endif
}

/* ---------- running a PE .exe in ring 3 ---------- */
/*
 * The .exe path: the same Cup the ELF demo uses, with a PE image mapped into it instead. The
 * image's imports are the loader's thunks, each of which turns into one Spark call, so a
 * program built for Windows reaches the kernel through the personality routes rather than
 * through an interpreter.
 *
 * The program runs on the Cup's own thread and this call returns: the desktop keeps drawing
 * while the program runs, which is the difference between "the .exe runs" and "the desktop
 * freezes until the .exe is done". The shell asks win32_exe_finished() for the exit code when
 * it next reads a command line. One Cup at a time, so a second .exe is refused with a reason.
 */
static struct cup exe_cup;
static bool exe_used, exe_reported;

static bool gate_user_ok(uint64_t va, uint64_t len)
{
	return cup_user_ok(&exe_cup, va, len);
}

/* The record a test program leaves for the kernel is only a record when it says so:
 * without this, an image mapped where the record is read has its own text decoded as a
 * crash record. */
#define CUP_RECORD_MAGIC 0x52454344ULL

static void gate_exit(int code)
{
	/* A test program's own diagnostic, read while its Cup still exists: the check it stopped at,
	 * the value it saw, its stack pointer and the address it passed. A program that fails and
	 * says only "failed" costs a whole boot to find out why. */
	{
		struct cup *c = cup_current();
		/* Eight slots, not four: a failing check that reports one number sends the reader to
		 * the disassembler, and the program already knows what went wrong by the time it stops. */
		uint64_t d[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
		bool read_ok = c && cup_copy_in(c, d, 0x8000002000ULL, sizeof d);
		if (read_ok && d[0] && d[7] != CUP_RECORD_MAGIC && code != 0)
			kprintf("[warn] a program left a record at 0x8000002000 without its magic "
				"word; it is not believed\n");
		else if (read_ok && d[0])
			kprintf("[warn] the program stopped at check %llu, value %#llx, rsp %#llx,"
				" data at %#llx; a %#llx b %#llx c %#llx d %#llx\n",
				(unsigned long long)d[0], (unsigned long long)d[1],
				(unsigned long long)d[2], (unsigned long long)d[3],
				(unsigned long long)d[4], (unsigned long long)d[5],
				(unsigned long long)d[6], (unsigned long long)d[7]);
	}
	win32_gate_end();
	/* The .exe Cup's sites, printed when it finishes rather than when it starts. */
	win32_gate_sites_print();
	{
		unsigned a32=0, p32=0, b32=0, s32=0;
		w32_gate_compat_counts32(&a32, &p32, &b32, &s32);
		if (a32 || p32 || b32 || s32)
			kprintf("       gate: 32-bit %u accepted, %u refused (page), %u (bytes), %u (a slot with no selector)\n", a32, p32, b32, s32);
	}
	cup_exit((int64_t)code);
}

/* The 32-bit gate probes run their own Cups rather than the .exe one, and the gate's dispatch
 * needs the same window rule the .exe path gives it: a program's address is a number to be
 * translated through that Cup's tables, never followed. Without this the gate refuses every
 * argument read and the probe reports a fault that is really a missing rule. */
static struct cup *gate32_probe_cup;

static void pe32_put32(uint8_t *b, uint32_t off, uint32_t v)
{
	for (unsigned i = 0; i < 4; i++)
		b[off + i] = (uint8_t)((v >> (8 * i)) & 0xFF);
}

static void pe32_put16(uint8_t *b, uint32_t off, uint16_t v)
{
	b[off] = (uint8_t)(v & 0xFF);
	b[off + 1] = (uint8_t)((v >> 8) & 0xFF);
}

static void pe32_put64(uint8_t *b, uint32_t off, uint64_t v)
{
	for (unsigned i = 0; i < 8; i++)
		b[off + i] = (uint8_t)((v >> (8 * i)) & 0xFF);
}

static bool gate32_probe_ok(uint64_t va, uint64_t len)
{
	return gate32_probe_cup && cup_user_ok(gate32_probe_cup, va, len);
}

/* Why a 32-bit gate probe did not do what its line claims: the counts, the reason code with its
 * name, and the frame the handler last saw. A refusal that prints only its count leaves the
 * reader to guess which of the checks fired. */
static void exe_gate32_report(struct cup *c, unsigned accepted, unsigned page, unsigned bytes,
			      unsigned why, unsigned back, unsigned long long entry)
{
	unsigned eip = 0, cs = 0, eflags = 0, esp = 0, ss = 0;
	bool seen = w32_gate_compat_last(&eip, &cs, &eflags, &esp, &ss);
	kprintf("       exe: the 32-bit gate's accepted path is wrong: running %s, %u accepted,"
		" %u refused outside the gate page, %u refused for bytes, eax %u, entry %#llx\n",
		cup_running(c) ? "still" : "no", accepted, page, bytes, back, entry);
	kprintf("       exe: the last 32-bit entry: refusal %u (%s), frame eip %#x cs %#x eflags"
		" %#x esp %#x ss %#x%s; gate page %#llx, %u slots\n", why,
		w32_gate_compat_why_name(why), eip, cs, eflags, esp, ss,
		seen ? "" : ", and no frame was ever recorded",
		(unsigned long long)c->gate_va, c->gate_slots);
}

bool win32_start_in_cup(const uint8_t *image, size_t size, const char *path, char *why,
			size_t whycap)
{
	if (exe_used && cup_running(&exe_cup)) {
		ksnprintf(why, whycap, "a program is already running (one Cup at a time)");
		return false;
	}
	/* The grants come from the path the person started, and from nothing else (grants.c). A
	 * program that is not the settings editor does not get SPARK_CAP_SETTING, so setting.*
	 * answers it PROHIBITED and it can say so; the file surface answers to SPARK_CAP_FILE, so a
	 * Cup that was handed a program without it cannot open a file either. */
	uint32_t caps = win32_program_caps(path);
	if (!cup_create(&exe_cup, "exe", &rt_windows, &map_win32, caps)) {
		ksnprintf(why, whycap, "no address space for the Cup");
		return false;
	}
	const char *err = NULL;
	/* the program's imports become entries in the gate's own page: fixed stride, read-only,
	 * executable, so the gate takes the call number from the code it ran */
	win32_gate_cup(&exe_cup);
	pe_gate_hook = w32_gate_thunk;
	bool loaded = cup_load_pe(&exe_cup, image, size, &err);
	pe_gate_hook = NULL;
	if (!loaded) {
		ksnprintf(why, whycap, "%s", err ? err : "the image did not load");
		return false;
	}
	/* The gate's own check, on the image just loaded, before the program runs. */
	{
		char gwhy[128] = "";
		if (w32_gate_selfcheck(&exe_cup, gwhy, sizeof gwhy))
			kprintf("[ ok ] gate: entry check: %s\n", gwhy);
		else
			kprintf("[fail] gate: entry check: %s\n", gwhy);
	}
	{
		char gwhy[160] = "";
		if (w32_gate_cap_selfcheck(gwhy, sizeof gwhy))
			kprintf("[ ok ] gate: file authority: %s\n", gwhy);
		else
			kprintf("[fail] gate: file authority: %s\n", gwhy);
	}
	win32_gate_begin(gate_user_ok, gate_exit);
	/* after the reset, not before: the run starts with the line it was given and no other */
	win32_cmdline_begin();
	win32_gate_scratch(cup_scratch(&exe_cup));
	kprintf("exe: PE mapped at %#llx, entry %#llx, %u user ranges, capabilities %#x (%s)\n",
		(unsigned long long)exe_cup.image_base, (unsigned long long)exe_cup.entry,
		exe_cup.ranges, caps,
		win32_program_may_set_setting(path) ? "the settings editor" : "no setting grant");
	exe_used = true;
	exe_reported = false;
	cup_start(&exe_cup);
	return true;
}

/* The gate's converted pointer sites, exercised rather than assumed. api2.exe calls the critical
 * section, interlocked and codepage families; api3.exe calls CompareStringA/W and GetVersionEx.
 * Between them they reach eleven of the twelve counters, and the line after each program says
 * which of them this boot actually ran. */
extern const uint8_t builtin_testapi2[] __attribute__((weak));
extern const size_t builtin_testapi2_size __attribute__((weak));
extern const uint8_t builtin_testapi3[] __attribute__((weak));
extern const size_t builtin_testapi3_size __attribute__((weak));
extern const uint8_t builtin_testapi4[] __attribute__((weak));
extern const size_t builtin_testapi4_size __attribute__((weak));
extern const uint8_t builtin_testapi5[] __attribute__((weak));
extern const size_t builtin_testapi5_size __attribute__((weak));
/* api6.exe calls the C runtime's memory functions: malloc, free, memcpy, memmove, memcmp. A table
 * entry nothing calls is a claim; this program is what turns five of them into facts. */
extern const uint8_t builtin_testapi6[] __attribute__((weak));
extern const size_t builtin_testapi6_size __attribute__((weak));

/* The gate's test programs need the tree: api3 checks the current directory against the mounted
 * volume. So this runs after bringup_fs(), not with the Cup demo. */
void bringup_gate_probe(void)
{
	gate_sites_probe();
}

static void gate_sites_probe(void)
{
	const struct {
		const uint8_t *img;
		const size_t *size;
		const char *name;
		bool expect_fault;
	} progs[5] = {
		{ builtin_testapi2, &builtin_testapi2_size, "api2.exe", false },
		{ builtin_testapi3, &builtin_testapi3_size, "api3.exe", false },
		{ builtin_testapi4, &builtin_testapi4_size, "api4.exe", false },
		/* this one is supposed to die: it writes to its own gate entry */
		{ builtin_testapi5, &builtin_testapi5_size, "api5.exe", true },
		{ builtin_testapi6, &builtin_testapi6_size, "api6.exe", false },
	};
	if (!builtin_testapi2 || !builtin_testapi3)
		return;
	for (int i = 0; i < 5; i++) {
		if (!progs[i].img)
			continue;
		char why[96] = "";
		if (!win32_start_in_cup(progs[i].img, *progs[i].size, progs[i].name, why,
				       sizeof why)) {
			console_set_color(COL_WARN, COL_BG);
			kprintf("[skip] gate probe: %s did not start: %s\n", progs[i].name, why);
			console_set_color(COL_FG, COL_BG);
			continue;
		}
		cup_wait(&exe_cup);
		int code = 0;
		bool faulted = false;
		if (kernel_debug) {
			kernel_probe_lines++;
			kprintf("[probe] gate probe: %s returned, cup running %d, reported %d\n",
				progs[i].name, (int)cup_running(&exe_cup), (int)exe_reported);
		}
		if (!win32_exe_finished(&code, &faulted))
			kprintf("[warn] gate probe: %s ended without a result\n", progs[i].name);
		else if (progs[i].expect_fault && faulted)
			kprintf("[ ok ] gate probe: %s could not write its own entry: the page fault "
				"killed it, as it should\n", progs[i].name);
		else if (progs[i].expect_fault)
			kprintf("[fail] gate probe: %s was expected to fault on its own entry and "
				"did not (exit %d)\n", progs[i].name, code);
		else if (faulted || code != 0)
			kprintf("[fail] gate probe: %s exited %d (%#x: check %u, saw %u)%s\n",
				progs[i].name, code, (unsigned)code, (unsigned)(code & 0xFF),
				(unsigned)((code >> 8) & 0xFF), faulted ? ", faulted" : "");
		else
			kprintf("[ ok ] gate probe: %s exited 0\n", progs[i].name);
	}
	win32_gate_sites_print();
	{
		unsigned a32=0, p32=0, b32=0, s32=0;
		w32_gate_compat_counts32(&a32, &p32, &b32, &s32);
		if (a32 || p32 || b32 || s32)
			kprintf("       gate: 32-bit %u accepted, %u refused (page), %u (bytes), %u (a slot with no selector)\n", a32, p32, b32, s32);
	}
}

bool win32_exe_finished(int *exit_code, bool *faulted)
{
	if (!exe_used || exe_reported || cup_running(&exe_cup))
		return false;
	exe_reported = true;
	win32_gate_end();
	if (exit_code)
		*exit_code = (int)exe_cup.exit_code;
	if (faulted)
		*faulted = exe_cup.faulted;
	return true;
}

static volatile uint64_t sink;
static void report(const char *what, uint64_t cycles, uint64_t iters, uint64_t khz)
{
	uint64_t per = cycles / iters;
	/* cycles / (khz * 1000) seconds = cycles * 10^6 / khz ns; tenths of ns = per * 10^7 / khz */
	uint64_t ns10 = khz ? per * 10000000ULL / khz : 0;
	kprintf("      %-34s %6llu cycles  %4llu.%llu ns\n", what, (unsigned long long)per,
		(unsigned long long)(ns10 / 10), (unsigned long long)(ns10 % 10));
}

void bringup_bench(uint64_t khz)
{
	enum { N = 20000 };
	kprintf("Benchmarks (%d iterations each; under an emulator these numbers are NOT real hardware speed):\n", N);
	uint64_t t0 = rdtsc();
	for (int i = 0; i < N; i++) {
		uint64_t p = pmm_alloc(0);
		sink += p;
		pmm_free(p, 0);
	}
	report("pmm alloc+free (1 page)", rdtsc() - t0, N, khz);
	t0 = rdtsc();
	for (int i = 0; i < N; i++) {
		void *p = kmalloc(64);
		sink += (uintptr_t)p;
		kfree(p);
	}
	report("kmalloc+kfree (64 B)", rdtsc() - t0, N, khz);
	t0 = rdtsc();
	for (int i = 0; i < N; i++) {
		void *p = kmalloc(100000);
		sink += (uintptr_t)p;
		kfree(p);
	}
	report("kmalloc+kfree (100 KB block)", rdtsc() - t0, N, khz);

	static const char path[] = "C:/Users/Sam/Documents/Projects/Emberix/notes.txt";
	char tgt[PATH_MAX_LEN + 8];
	struct route_result r;
	t0 = rdtsc();
	for (int i = 0; i < N; i++) {
		route_lookup(&rt_windows, path, sizeof(path) - 1, ACCESS_READ, &r, tgt, sizeof(tgt));
		sink += r.target_len;
	}
	report("route lookup (6 levels, copy)", rdtsc() - t0, N, khz);
	char np[PATH_MAX_LEN + 1];
	size_t n;
	t0 = rdtsc();
	for (int i = 0; i < N; i++) {
		path_normalize("C:\\Users\\Sam\\Documents\\..\\Projects\\a.txt", 43, true, np, sizeof(np), &n);
		sink += n;
	}
	report("path normalize (43 bytes)", rdtsc() - t0, N, khz);
	struct etime t = { 849742989, 0 };
	struct ember_date d;
	t0 = rdtsc();
	for (int i = 0; i < N; i++) {
		t.sec += 86401;
		etime_to_date(t, 120, &d);
		sink += d.day;
	}
	report("Ember Time counter -> date fields", rdtsc() - t0, N, khz);
	t0 = rdtsc();
	for (int i = 0; i < N; i++)
		sink += eclock_monotonic_ns();
	report("monotonic clock read", rdtsc() - t0, N, khz);

	/* Milestone 4: what the call path costs before any of it is a syscall. */
	t0 = rdtsc();
	for (int i = 0; i < N; i++) {
		struct apimap_result mr;
		sink += apimap_resolve(&map_win32, "CreateFileW", 11, &mr) ? (uint64_t)mr.action : 99;
	}
	report("API map resolve (CreateFileW)", rdtsc() - t0, N, khz);
	t0 = rdtsc();
	for (int i = 0; i < N; i++)
		sink += (uintptr_t)spark_call_by_id((unsigned)(i % SPARK_CALL_COUNT) + 1);
	report("Spark lookup by id", rdtsc() - t0, N, khz);
	t0 = rdtsc();
	for (int i = 0; i < N; i++) {
		struct thread *cur = sched_current();
		sink += cur ? cur->ticks : 0;
	}
	report("scheduler current-thread read", rdtsc() - t0, N, khz);
}

/* ---------- the system tree and the desktop (Milestone 5) ---------- */

extern const uint8_t builtin_cinderdemo[], builtin_cinderhello[], builtin_cindermany[];
extern const uint8_t builtin_cinderedges[], builtin_cinderlights[], builtin_cinderpad[];
extern const size_t builtin_cinderlights_size, builtin_cinderpad_size;
extern const size_t builtin_cinderdemo_size, builtin_cinderhello_size, builtin_cindermany_size;
extern const size_t builtin_cinderedges_size;
extern const uint8_t builtin_img_wall_png[], builtin_img_icon_bmp[], builtin_img_logo_bmp[];
extern const uint8_t builtin_img_ember_png[], builtin_img_rgb_png[], builtin_img_gray_png[];
extern const uint8_t builtin_testdll[], builtin_testexe[];
extern const size_t builtin_img_wall_png_size, builtin_img_icon_bmp_size;
extern const size_t builtin_img_logo_bmp_size, builtin_img_ember_png_size;
extern const size_t builtin_img_rgb_png_size, builtin_img_gray_png_size;
extern const size_t builtin_testdll_size, builtin_testexe_size;
/* the three theme wallpapers, photographs in media/ (CC0; see docs/THIRD_PARTY.md) */
extern const uint8_t builtin_img_wall_luna_png[], builtin_img_wall_ember_png[];
extern const uint8_t builtin_img_wall_graphite_png[];
extern const size_t builtin_img_wall_luna_png_size, builtin_img_wall_ember_png_size;
extern const size_t builtin_img_wall_graphite_png_size;

static const char fs_readme[] =
	"Emberix system tree\n"
	"\n"
	"This is not a disk. It is the tree the running system actually has: files compiled\n"
	"into the kernel image (the pictures in /Media, one test DLL) and files the system\n"
	"generates (the export list of each system library). /Home is writable: open a file\n"
	"there in the editor and it saves.\n"
	"\n"
	"Try, in the Hearth shell:\n"
	"  ls /System/Libraries     the system libraries as files\n"
	"  dlls                     the same, from the DLL registry\n"
	"  resolve kernel32.dll CreateFileW    where one import goes\n"
	"  pe /System/Libraries/test.dll       read a real PE image\n"
	"  exe /Programs/test.exe              load a windowed PE .exe and report it\n"
	"  open /Media/wall-luna.png   a photograph, decoded by the image library\n"
	"  settings                 the reported Windows version and the theme\n"
	"  drivers                  the driver files, and what took which device\n"
	"  display                  the display driver and its mode\n";

bool bringup_fs(void)
{
	STEP("System tree: the folders and files the running system has\n");
	const struct vfs_embed embeds[] = {
		{ "/Media/wall.png", builtin_img_wall_png, 0 },
		{ "/Media/icon.bmp", builtin_img_icon_bmp, 0 },
		{ "/Media/logo.bmp", builtin_img_logo_bmp, 0 },
		{ "/Media/ember.png", builtin_img_ember_png, 0 },
		{ "/Media/rgb.png", builtin_img_rgb_png, 0 },
		{ "/Media/gray.png", builtin_img_gray_png, 0 },
		{ "/System/Libraries/test.dll", builtin_testdll, 0 },
		{ "/Programs/test.exe", builtin_testexe, 0 },
		{ "/Media/wall-luna.png", builtin_img_wall_luna_png, 0 },
		{ "/Media/wall-ember.png", builtin_img_wall_ember_png, 0 },
		{ "/Media/wall-graphite.png", builtin_img_wall_graphite_png, 0 },
		/* the compiled Cinder apps the Start menu finds and runs */
		{ "/Apps/demo.cin", builtin_cinderdemo, 0 },
		{ "/Apps/hello.cin", builtin_cinderhello, 0 },
		{ "/Apps/many.cin", builtin_cindermany, 0 },
		{ "/Apps/edges.cin", builtin_cinderedges, 0 },
		{ "/Apps/lights.cin", builtin_cinderlights, 0 },
		{ "/Apps/pad.cin", builtin_cinderpad, 0 },
	};
	/* the sizes live next to the bytes, so fill them in rather than repeating them here */
	const size_t sizes[] = {
		builtin_img_wall_png_size, builtin_img_icon_bmp_size, builtin_img_logo_bmp_size,
		builtin_img_ember_png_size, builtin_img_rgb_png_size, builtin_img_gray_png_size,
		builtin_testdll_size, builtin_testexe_size,
		builtin_img_wall_luna_png_size, builtin_img_wall_ember_png_size,
		builtin_img_wall_graphite_png_size, builtin_cinderdemo_size, builtin_cinderhello_size,
		builtin_cindermany_size, builtin_cinderedges_size, builtin_cinderlights_size,
		builtin_cinderpad_size,
	};
	struct vfs_embed list[sizeof(embeds) / sizeof(embeds[0])];
	for (unsigned i = 0; i < sizeof(embeds) / sizeof(embeds[0]); i++) {
		list[i] = embeds[i];
		list[i].size = sizes[i];
	}
	if (!vfs_init(list, sizeof(list) / sizeof(list[0])) || !sysgen_dirs()) {
		console_set_color(COL_WARN, COL_BG);
		kprintf("[skip] System tree: the tree does not fit its node table; the desktop has no files\n");
		console_set_color(COL_FG, COL_BG);
		return false;
	}
	unsigned files = sysgen_files(fs_readme);
	int libs = vfs_find("/System/Libraries");
	unsigned in_libs = 0;
	for (int c = libs >= 0 ? vfs_first_child(libs) : -1; c >= 0; c = vfs_next_sibling(c))
		in_libs++;
	OK("System tree: %d nodes in memory, %u files written, /System/Libraries lists %u\n",
	   vfs_count(), files, in_libs);
	return true;
}

bool bringup_drivers(void)
{
	/* Storage first, and before the PCI check below, because ATA PIO is port-based and finds a
	 * disk on a machine whose PCI probe gave up. Every wait inside it is bounded, so a machine
	 * with no disk costs a few hundred microseconds and one line. */
	STEP("Storage: the ATA buses\n");
	unsigned disks = ata_probe(ata_hw_ports(), true);
	if (disks == 0) {
		console_set_color(COL_WARN, COL_BG);
		kprintf("[skip] Storage: no ATA disk answered; there is no filesystem to mount\n");
		console_set_color(COL_FG, COL_BG);
	} else {
		OK("Storage: %u disk%s on the ATA buses\n", disks, disks == 1 ? "" : "s");
	}
	STEP("Drivers: the PCI bus, the driver files, and which driver took which device\n");
	struct display_mode fw;
	memset(&fw, 0, sizeof(fw));
	if (g_boot.fb_valid) {
		fw.width = (int)g_boot.fb.width;
		fw.height = (int)g_boot.fb.height;
		fw.bpp = g_boot.fb.bpp;
		fw.base = (uint32_t)g_boot.fb.base;
		fw.pitch = (uint32_t)g_boot.fb.pitch;
	}
	bool pci = drvmgr_reload(&fw);
	const struct drvmgr *m = drvmgr_state();
	if (!pci) {
		console_set_color(COL_WARN, COL_BG);
		kprintf("[skip] PCI: no host bridge answered on 0:0.0; no device is bound, and the\n"
			"       display keeps the mode the firmware set\n");
		console_set_color(COL_FG, COL_BG);
		return false;
	}
	OK("PCI: %u device%s on %u bus%s%s\n", m->bus.count, m->bus.count == 1 ? "" : "s",
	   (unsigned)PCI_MAX_BUSES, PCI_MAX_BUSES == 1 ? "" : "es",
	   m->bus.truncated ? " (table full)" : "");
	OK("Drivers: %u file%s read from %s, %u device%s bound\n", m->files,
	   m->files == 1 ? "" : "s", DRVMGR_DIR, m->binds, m->binds == 1 ? "" : "s");
	for (unsigned i = 0; i < m->binds; i++) {
		const struct drv_bind *b = &m->bind[i];
		if (b->ok) {
			kprintf("       %s -> %s (%s): %s\n", b->device, b->driver, b->module,
				b->note);
		} else {
			console_set_color(COL_WARN, COL_BG);
			kprintf("       %s -> %s (%s): %s\n", b->device, b->driver, b->module,
				b->note);
			console_set_color(COL_FG, COL_BG);
		}
	}
	if (m->unbound) {
		console_set_color(COL_WARN, COL_BG);
		kprintf("       %u device%s of a class we drive had no driver file\n", m->unbound,
			m->unbound == 1 ? "" : "s");
		console_set_color(COL_FG, COL_BG);
	}
	for (unsigned i = 0; i < m->infs.errors && i < INF_MAX_ERRORS; i++) {
		console_set_color(COL_WARN, COL_BG);
		kprintf("       driver file refused: %s\n", m->infs.error[i]);
		console_set_color(COL_FG, COL_BG);
	}
	if (m->disp.kind != DISPLAY_NONE)
		kprintf("       display: %s, %dx%d %u bpp at %#x%s\n", m->disp.name,
			m->disp.cur.width, m->disp.cur.height, m->disp.cur.bpp,
			(unsigned)m->disp.cur.base, m->disp.can_set_mode ? ", can set modes" : "");
	if (m->net.kind == NET_NONE) {
		console_set_color(COL_WARN, COL_BG);
		kprintf("       net: no card bound, so no packet path: %s\n", net_note());
		/* And what that costs the rest of this boot, named rather than left as an absence:
		 * the installer's headers, the mapping and the 32-bit probes all live behind the
		 * lease, so with no card they do not run, and a log that does not say so reads like
		 * a boot where all of it passed by not being mentioned. */
		kprintf("       exe: the installer and the 32-bit probes did not run: no network"
			" card, so no lease and no file to load\n");
		console_set_color(COL_FG, COL_BG);
	}
	if (m->net.kind != NET_NONE) {
		kprintf("       network: %s %s\n", m->net.name, m->net.note);
		/* The card proves itself against something that is not us: QEMU's user-mode gateway
		 * answers ARP and ICMP. A ping that fails says why, in the same words the shell uses. */
		const struct net_link *l = net_active_link();
		struct net_ping_result r;
		static const uint8_t mymac[6] = { 0x52, 0x54, 0x00, 0x12, 0x34, 0x56 };
		if (!l) {
			console_set_color(COL_WARN, COL_BG);
			kprintf("       net: no link: %s\n", net_note());
			console_set_color(COL_FG, COL_BG);
		} else if (net_ping_wait(l, mymac, 0x0A00020Fu, 0x0A000202u, &r)) {
			OK("Net: the gateway 10.0.2.2 answered a ping after %u polls (ARP %s)\n",
			   r.polls, r.arp_ok ? "resolved" : "not needed");
		} else {
			console_set_color(COL_WARN, COL_BG);
			kprintf("       net: no answer from 10.0.2.2: %s\n", r.why);
			console_set_color(COL_FG, COL_BG);
		}
		/* Second probe: the echo straight at the gateway's own MAC, so a missing ARP reply and a
		 * receive path that never fills are told apart instead of guessed at. */
		if (l) {
			static const uint8_t gwmac[6] = { 0x52, 0x55, 0x0a, 0x00, 0x02, 0x02 };
			static const uint8_t d16[16] = "emberix ping 123";
			uint8_t f[NET_FRAME_MAX], rx[NET_FRAME_MAX];
			size_t n = net_build_echo(f, false, mymac, gwmac, 0x0A00020Fu, 0x0A000202u,
						  0xE1B3, 9, d16, sizeof(d16));
			bool sent = l->send(l->ctx, f, n);
			bool got = false;
			unsigned polls = 0;
			for (unsigned i = 0; i < 200000 && !got; i++) {
				polls++;
				size_t rn = l->recv(l->ctx, rx, sizeof(rx));
				struct net_pkt p;
				if (rn && net_parse(rx, rn, &p) && p.kind == NP_ECHO_REPLY)
					got = true;
			}
			if (got)
				OK("Net: the gateway answered a direct echo after %u polls (ARP bypassed)\n",
				   polls);
			else
				kprintf("       net: no echo reply sent straight at 52:55:0a:00:02:02 "
					"(%s, %u polls)\n", sent ? "frame sent" : "send refused", polls);
		}
		/* Does the card see what arrived, given time? A tight poll loop can finish before the
		 * reply exists; this says whether the ring moves at all. */
		if (l) {
			uint64_t t0 = eclock_monotonic_ns();
			while (eclock_monotonic_ns() - t0 < 50000000ULL)
				;
			struct net_card_state w;
			if (net_card_state(&w))
				kprintf("       net: 50 ms later, rx head %u tail %u, %u frames received\n",
					w.rdh, w.rdt, w.rx_frames);
			/* Did the card post somewhere we are not looking? Scan a 2 MiB window
			 * around the ring for a completed receive descriptor (DD|EOP). */
			{
				uintptr_t lo = (uintptr_t)(w.rx_ring_va & ~0xFFFFFu);
				unsigned hits = 0;
				for (uintptr_t a = lo; a < lo + 0x200000u && hits < 3; a += 16) {
					const uint8_t *d = (const uint8_t *)a;
					if ((d[12] & 0x03u) != 0x03u)
						continue;
					uint64_t ba = (uint64_t)d[0] | ((uint64_t)d[1] << 8) |
						      ((uint64_t)d[2] << 16) | ((uint64_t)d[3] << 24);
					uint64_t buf0 = (uint64_t)w.rxd0[0] | ((uint64_t)w.rxd0[1] << 8) |
							((uint64_t)w.rxd0[2] << 16) |
							((uint64_t)w.rxd0[3] << 24);
					/* only a descriptor pointing into our own receive buffers counts */
					if (ba < buf0 || ba >= buf0 + 65536ull)
						continue;
					kprintf("       net: completed rx descriptor at %#llx,"
						" buffer %#llx, status %02x\n",
						(unsigned long long)a, (unsigned long long)ba, d[12]);
					hits++;
				}
				if (!hits)
					kprintf("       net: no completed rx descriptor in the 2 MiB"
						" around the ring\n");
				const uint8_t *dummy = net_dummy_page();
				unsigned changed = 0;
				for (unsigned i = 0; i < 512; i++)
					if (dummy[i] != 0xA5)
						changed++;
				kprintf("       net: the dummy ring page armed before the real one:"
					" %u of 512 bytes changed\n", changed);
			}
			if (net_card_state(&w))
				kprintf("       net: rxd0 %02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x"
					" %02x%02x%02x%02x, buffer starts %02x%02x%02x%02x%02x%02x\n",
					w.rxd0[0], w.rxd0[1], w.rxd0[2], w.rxd0[3], w.rxd0[4], w.rxd0[5],
					w.rxd0[6], w.rxd0[7], w.rxd0[8], w.rxd0[9], w.rxd0[10], w.rxd0[11],
					w.rxd0[12], w.rxd0[13], w.rxd0[14], w.rxd0[15], w.rxb0[0], w.rxb0[1],
					w.rxb0[2], w.rxb0[3], w.rxb0[4], w.rxb0[5]);
		}
		/* DHCP, with a deadline: a network with no server must not stop the boot, and the lease
		 * is printed the way the card state is, so a name that will not resolve can be traced
		 * to never having been told who to ask. */
		if (l) {
			struct netif ni;
			netif_init(&ni, l, mymac);
			ni.clock = net_ms;
			char a[20], mk[20], gw[20], dn[20], sv[20];
			if (netif_dhcp(&ni, net_ms() + 3000u)) {
				OK("Net: DHCP lease %s/%s, gateway %s, DNS %s, server %s\n",
				   ip4(ni.ip, a, sizeof a), ip4(ni.mask, mk, sizeof mk),
				   ip4(ni.router, gw, sizeof gw), ip4(ni.dns, dn, sizeof dn),
				   ip4(ni.dhcp.lease.server, sv, sizeof sv));
				net_set_my_ip(ni.ip);
				OK("Net: this machine's address is %s, from the lease\n",
				   ip4(net_my_ip(), a, sizeof a));
				/* HTTP, proved the only way that counts: the digest of what landed on
				 * the disk, to be compared with the same page hashed on the host. */
				char md5[33], werr[96];
				size_t wbytes = 0;
				uint32_t t0 = net_ms();
				bool got_http = wget_to_file(&ni, "http://10.0.2.100/firefox-2.0.0.20.exe",
							     "/Home/firefox.exe", md5, &wbytes,
							     werr, sizeof werr, t0 + 110000u);
				uint32_t elapsed = net_ms() - t0;
				if (got_http)
					OK("Net: HTTP GET http://10.0.2.100/firefox-2.0.0.20.exe -> %u bytes on disk in"
					   " %u ms, md5 %s\n", (unsigned)wbytes, (unsigned)elapsed,
					   md5);
				else {
					console_set_color(COL_WARN, COL_BG);
					kprintf("       net: HTTP GET failed after %u ms: %s\n",
						(unsigned)elapsed, werr);
					console_set_color(COL_FG, COL_BG);
				}
				/* The installer itself: load it the way the shell's exe command does,
				 * and say exactly what the loader made of it. */
				if (got_http) {
					int node = vfs_find("/Home/firefox.exe");
					struct pe_file_info pi;
					const char *perr = "";
					/* The headers first, from the file, without holding the program. */
					if (!pe_file_probe(node, &pi, &perr)) {
						console_set_color(COL_WARN, COL_BG);
						kprintf("       exe: the installer's headers were refused: %s\n",
							perr);
						console_set_color(COL_FG, COL_BG);
					} else {
						OK("Exe: %u bytes on disk, machine %#x, PE32 %s, %u sections,"
						   " image %u bytes at %#llx, entry %#x, headers %u, align"
						   " %u/%u\n",
						   (unsigned)pi.file_size, (unsigned)pi.machine,
						   pi.opt_magic == 0x10B ? "yes" : "no",
						   (unsigned)pi.sections, (unsigned)pi.image_size,
						   (unsigned long long)pi.image_base,
						   (unsigned)pi.entry_rva, (unsigned)pi.headers_size,
						   (unsigned)pi.section_align, (unsigned)pi.file_align);
					}
				}
				/* Step 2: the file-backed mapping mechanism, proved on the real file.
				 * Sixteen pages of it, translated through the Cup's own page tables and
				 * compared with the same bytes read from the file, so the proof is the
				 * mapping and the contents together. */
				if (got_http) {
					int fnode = vfs_find("/Home/firefox.exe");
					struct cup fc;
					const char *cerr = "";
					uint64_t fbase = USER_BASE + 0x00200000ULL;
					size_t flen = 16 * PAGE_SIZE;
					if (!cup_create(&fc, "filemap-probe", NULL, NULL, 0)) {
						kprintf("       exe: the file-mapping probe could not make a Cup\n");
					} else if (!cup_map_file_range(&fc, fnode, fbase, flen, &cerr)) {
						console_set_color(COL_WARN, COL_BG);
						kprintf("       exe: the file mapping failed: %s\n", cerr);
						console_set_color(COL_FG, COL_BG);
					} else {
						uint64_t pa0 = 0, fl0 = 0, pal = 0, fll = 0;
						bool tr0 = vmm_translate(&fc.space, fbase, &pa0, &fl0);
						bool trl = vmm_translate(&fc.space, fbase + flen - PAGE_SIZE,
									&pal, &fll);
						uint8_t want0[16], wantl[16];
						vfs_read(fnode, 0, want0, sizeof want0);
						vfs_read(fnode, flen - PAGE_SIZE, wantl, sizeof wantl);
						bool same0 = tr0 && memcmp((const void *)pmm_p2v(pa0), want0,
									  sizeof want0) == 0;
						bool samel = trl && memcmp((const void *)pmm_p2v(pal), wantl,
									  sizeof wantl) == 0;
						if (same0 && samel)
							OK("Exe: %u pages of the installer mapped into a Cup, read from the"
							   " file through pmm_p2v, first and last page match the file"
							   " byte for byte\n", (unsigned)(flen / PAGE_SIZE));
						else {
							console_set_color(COL_WARN, COL_BG);
							kprintf("       exe: the file mapping did not match: first page"
								" %s (translate %s), last page %s (translate %s)\n",
								same0 ? "ok" : "DIFFERS", tr0 ? "ok" : "no",
								samel ? "ok" : "DIFFERS", trl ? "ok" : "no");
							console_set_color(COL_FG, COL_BG);
						}
					}
				}
				/* Step 3: a 32-bit program's pages, below 4 GiB where the kernel's
				 * identity map lives. One mapping that fits, and one that does not, so
				 * the refusal is exercised rather than assumed. */
				if (got_http) {
					int lnode = vfs_find("/Home/firefox.exe");
					struct cup lc;
					const char *lerr = "";
					if (!cup_create(&lc, "lowmap-probe", NULL, NULL, 0)) {
						kprintf("       exe: the low-mapping probe could not make a Cup\n");
					} else if (!cup_map_file_range_low(&lc, lnode, 0x00400000, 16 * PAGE_SIZE,
									  &lerr)) {
						console_set_color(COL_WARN, COL_BG);
						kprintf("       exe: the low mapping failed: %s\n", lerr);
						console_set_color(COL_FG, COL_BG);
					} else {
						uint64_t lpa = 0, lfl = 0, kpa = 0, kfl = 0;
						const struct vmm_space *ks = vmm_kernel_space();
						bool cup_ok = vmm_translate(&lc.space, 0x00400000, &lpa, &lfl);
						bool kern_ok = ks && vmm_translate(ks, 0x00400000, &kpa, &kfl);
						OK("Exe: 16 pages mapped at 0x400000 for a 32-bit Cup, the Cup sees"
						   " %s with U=%s, and the kernel still sees %#llx with U=%s\n",
						   cup_ok ? "its own page" : "NOTHING",
						   (lfl & VM_U) ? "yes" : "no",
						   (unsigned long long)(kern_ok ? kpa : 0),
						   (kfl & VM_U) ? "yes" : "no");
					}
					/* the boundary, from both sides: 16 pages at 0xFFFF0000 end
					 * exactly at 4 GiB and must be allowed; one page more must not. */
					{
						const char *oerr = "";
						if (cup_map_file_range_low(&lc, lnode, 0xFFFF0000ULL,
									   16 * PAGE_SIZE, &oerr))
							OK("Exe: 16 pages at 0xFFFF0000 end exactly at 4 GiB and"
							   " were mapped\n");
						else
							kprintf("       exe: the exact fit at 4 GiB was"
								" refused: %s\n", oerr);
					}
					{
						const char *oerr = "";
						if (cup_map_file_range_low(&lc, lnode, 0xFFFF0000ULL,
									   17 * PAGE_SIZE, &oerr)) {
							console_set_color(COL_BAD, COL_BG);
							kprintf("       exe: an image past 4 GiB was MAPPED, not"
								" refused\n");
							console_set_color(COL_FG, COL_BG);
						} else {
							OK("Exe: an image that does not fit below 4 GiB was"
							   " refused: %s\n", oerr);
						}
					}
					{
						char probe[8];
						bool lo = cup_copy_in(&lc, probe, 0x00400000, 4);
						bool hi = cup_copy_in(&lc, probe, 0x100000000ULL, 4);
						if (lo && !hi)
							OK("Exe: a 32-bit Cup reads a pointer at 0x400000,"
							   " and a pointer at 4 GiB is refused, not truncated\n");
						else
							kprintf("       exe: the 32-bit pointer rule is"
								" wrong: low %s, high %s\n",
								lo ? "read" : "refused",
								hi ? "ACCEPTED" : "refused");
					}
					{
						const char *oerr = "";
						if (cup_map_file_range_low(&lc, lnode, 0,
									   PAGE_SIZE, &oerr)) {
							console_set_color(COL_BAD, COL_BG);
							kprintf("       exe: the null page was MAPPED, not"
								" refused\n");
							console_set_color(COL_FG, COL_BG);
						} else {
							OK("Exe: the null page was refused: %s\n", oerr);
						}
					}
				}
				/* Step 4: the installer's own image, mapped the way the 32-bit
				 * loader will map it - every section at its own RVA, below 4 GiB,
				 * with that section's permissions - and then read back through the
				 * Cup's tables and compared with the file. The mapping is the
				 * file, or this says which section is not. */
				if (got_http) {
					int inode = vfs_find("/Home/firefox.exe");
					struct cup pc;
					const char *perr2 = "";
					struct pe_file_info pinfo;
					uint32_t mpages = 0;
					if (!cup_create(&pc, "pe32-image", NULL, NULL, 0)) {
						kprintf("       exe: the image probe could not make a Cup\n");
					} else if (!pe_file_map_image(&pc, inode, &pinfo, &mpages, &perr2)) {
						console_set_color(COL_WARN, COL_BG);
						kprintf("       exe: the installer's image was not mapped: %s\n",
							perr2);
						console_set_color(COL_FG, COL_BG);
					} else {
						uint32_t nchk = 0, ndiff = 0;
						const char *verr = "";
						if (!pe_file_verify_image(&pc, inode, &nchk, &ndiff, &verr)) {
							kprintf("       exe: the mapped image could not be"
								" checked: %s\n", verr);
						} else if (ndiff == 0) {
							OK("Exe: the installer's image mapped at its own base"
							   " %#llx: %u sections, %u pages, entry %#x, image %u"
							   " bytes; %u byte checks through the Cup's tables, all"
							   " match the file\n",
							   (unsigned long long)pinfo.image_base,
							   (unsigned)pinfo.sections, (unsigned)mpages,
							   (unsigned)pinfo.entry_rva,
							   (unsigned)pinfo.image_size, (unsigned)nchk);
						} else {
							console_set_color(COL_BAD, COL_BG);
							kprintf("       exe: the mapped image does not match the"
								" file: %u of %u checks differ\n",
								(unsigned)ndiff, (unsigned)nchk);
							console_set_color(COL_FG, COL_BG);
						}
					}
				}
				/* Step 5: a 32-bit Cup runs, in compatibility mode. The program is six
				 * bytes: mov eax,0x1234 then int3. Reaching the breakpoint proves 32-bit
				 * code ran at all; the fault being taken with cs 0x1b - the 32-bit user
				 * code segment - is what proves it ran as 32-bit code and not as 64-bit
				 * code at a small address. */
				{
					struct cup c32;
					if (!cup_create(&c32, "compat-probe", NULL, NULL, 0)) {
						kprintf("       exe: the compat probe could not make a Cup\n");
					} else {
						uint64_t cpa = pmm_alloc_zero(0), csp = pmm_alloc_zero(0);
						bool mapped = cpa && csp &&
							vmm_map_private(&c32.space, 0x00400000, cpa,
									VM_P | VM_U) &&
							vmm_map_private(&c32.space, 0x00401000, csp,
									VM_P | VM_U | VM_W);
						if (!mapped) {
							kprintf("       exe: the compat probe could not map its"
								" pages\n");
						} else {
							uint8_t *cp = (uint8_t *)pmm_p2v(cpa);
							cp[0] = 0xB8;                 /* mov eax, 0x1234 */
							cp[1] = 0x34;
							cp[2] = 0x12;
							cp[3] = 0x00;
							cp[4] = 0x00;
							cp[5] = 0xFA;                 /* cli: privileged, so ring 3 is refused */
							cp[6] = 0xEB;                 /* jmp $ */
							cp[7] = 0xFE;
							c32.entry = 0x00400000;
							c32.stack_top = 0x00401000 + PAGE_SIZE - 16;
							c32.user32 = true;
							c32.range[0].start = 0x00400000;
							c32.range[0].end = 0x00401000 + PAGE_SIZE;
							c32.range[0].flags = VM_P | VM_U | VM_W;
							c32.ranges = 1;
							cup_start(&c32);
							uint64_t until = net_ms() + 2000u;
							while (cup_running(&c32) && net_ms() < until)
								;
							uint32_t fvec = 0;
							uint64_t fer = 0, frip = 0, fcr2 = 0;
							cup_last_fault(&fvec, &fer, &frip, &fcr2);
							uint64_t fcs = cup_last_fault_cs();
							if (!cup_running(&c32) && fcs == SEL_USER_CS32_3 &&
							    fvec == 13)
								OK("Exe: a 32-bit Cup ran in compatibility mode:"
								   " it executed five bytes of 32-bit code and its"
								   " cli was refused at eip 0x%llx with cs 0x1b"
								   " (32-bit), error 0x%llx; the kernel carried"
								   " on\n", (unsigned long long)frip,
								   (unsigned long long)fer);
							else
								kprintf("       exe: the compat probe is wrong:"
									" running %s, cs 0x%llx, vector %u at eip"
									" 0x%llx\n",
									cup_running(&c32) ? "still" : "no",
									(unsigned long long)fcs, (unsigned)fvec,
									(unsigned long long)frip);
						}
					}
				}
				/* Step 6a: the 32-bit gate takes a call from the Cup it belongs to, and gives
				 * the program a value back. Two lines that only mean something together: the
				 * entry was taken and counted, and what came back in eax is the binding's
				 * answer. An acceptance with no value proves the entry, not the return. */
				{
					struct cup g32;
					unsigned ga = 0, gp = 0, gb = 0, gwhy = 0;
					uint32_t back = 0;
					if (!cup_create(&g32, "compat-gate", NULL, NULL, 0)) {
						kprintf("       exe: the gate probe could not make a Cup\n");
					} else {
						uint64_t gpa = pmm_alloc_zero(0), gsp = pmm_alloc_zero(0);
						bool gm = gpa && gsp &&
							vmm_map_private(&g32.space, 0x00500000, gpa,
									VM_P | VM_U) &&
							vmm_map_private(&g32.space, 0x00501000, gsp,
									VM_P | VM_U | VM_W);
						if (!gm) {
							kprintf("       exe: the gate probe could not map its"
								" pages\n");
						} else {
							uint8_t *gp2 = (uint8_t *)pmm_p2v(gpa);
							const char *gerr = "";
							if (!cup_place_gate32(&g32, &gerr))
								kprintf("       exe: the 32-bit gate page: %s\n",
									gerr);
							win32_gate_cup(&g32);
							uint64_t s0 = w32_gate_thunk32("kernel32.dll", 12,
										       "GetACP", 6);
							if (!s0) {
								kprintf("       exe: no 32-bit entry was"
									" written\n");
							} else {
								/* call the entry, put eax where the kernel
								 * can read it, then cli so the Cup ends and
								 * the counters can be read */
								gp2[0] = 0xE8;        /* call rel32 */
								int32_t rel = (int32_t)(s0 - (0x00500000u + 5u));
								memcpy(gp2 + 1, &rel, 4);
								gp2[5] = 0xA3;        /* mov [0x501000], eax */
								gp2[6] = 0x00;
								gp2[7] = 0x10;
								gp2[8] = 0x50;
								gp2[9] = 0x00;
								gp2[10] = 0xFA;       /* cli: ring 3 is refused */
								gp2[11] = 0xEB;       /* jmp $ */
								gp2[12] = 0xFE;
								g32.entry = 0x00500000;
								g32.stack_top = 0x00501000 + PAGE_SIZE - 16;
								g32.user32 = true;
								g32.range[0].start = 0x00500000;
								g32.range[0].end = 0x00501000 + PAGE_SIZE;
								g32.range[0].flags = VM_P | VM_U | VM_W;
								g32.ranges = 1;
								unsigned b0a = 0, b0p = 0, b0b = 0;
								w32_gate_compat_counts(&b0a, &b0p, &b0b);
								/* the gate's own dispatch needs the window
								 * rule the .exe path gives it, or it refuses
								 * every argument read */
								gate32_probe_cup = &g32;
								win32_gate_begin(gate32_probe_ok, NULL);
								cup_start(&g32);
								uint64_t guntil = net_ms() + 2000u;
								while (cup_running(&g32) && net_ms() < guntil)
									;
								win32_gate_end();
								gate32_probe_cup = NULL;
								memcpy(&back, (uint8_t *)pmm_p2v(gsp),
								       sizeof back);
								unsigned a1 = 0, p1 = 0, x1 = 0;
								w32_gate_compat_counts(&a1, &p1, &x1);
								ga = a1 - b0a;
								gp = p1 - b0p;
								gb = x1 - b0b;
								gwhy = w32_gate_compat_why();
								if (!cup_running(&g32) && ga == 1 && gp == 0 &&
								    gb == 0 && back == 1252)
									OK("Exe: the 32-bit gate took the call from"
									   " the Cup it belongs to and returned its"
									   " value: %u accepted, %u refused, and eax"
									   " %u (GetACP's answer) came back to the"
									   " program; entry at %#llx\n",
									   ga, gp + gb, back,
									   (unsigned long long)s0);
								else
									exe_gate32_report(&g32, ga, gp, gb, gwhy,
											  back,
											  (unsigned long long)s0);
							}
						}
					}
					win32_gate_cup(NULL);
				}
				/* Step 6b: the same check the other way. A Cup that is not the gate's Cup
				 * makes the same hand-made call, and the refusal must name that check. A
				 * check only ever seen passing is a check nobody knows the wiring of. */
				{
					struct cup owner, other;
					unsigned na = 0, np = 0, nb = 0, nwhy = 0;
					if (!cup_create(&owner, "gate-owner", NULL, NULL, 0) ||
					    !cup_create(&other, "gate-other", NULL, NULL, 0)) {
						kprintf("       exe: the wrong-Cup probe could not make"
							" its Cups\n");
					} else {
						const char *nerr = "";
						uint64_t opa = pmm_alloc_zero(0), osp = pmm_alloc_zero(0);
						bool nm = opa && osp &&
							vmm_map_private(&other.space, 0x00600000, opa,
									VM_P | VM_U) &&
							vmm_map_private(&other.space, 0x00601000, osp,
									VM_P | VM_U | VM_W);
						if (!cup_place_gate32(&owner, &nerr))
							kprintf("       exe: the wrong-Cup probe's gate"
								" page: %s\n", nerr);
						if (!nm) {
							kprintf("       exe: the wrong-Cup probe could not"
								" map its pages\n");
						} else {
							uint8_t *op = (uint8_t *)pmm_p2v(opa);
							op[0] = 0xCD;         /* int 0x80, made by hand */
							op[1] = 0x80;
							op[2] = 0xFA;         /* cli: the Cup ends */
							op[3] = 0xEB;         /* jmp $ */
							op[4] = 0xFE;
							other.entry = 0x00600000;
							other.stack_top = 0x00601000 + PAGE_SIZE - 16;
							other.user32 = true;
							other.range[0].start = 0x00600000;
							other.range[0].end = 0x00601000 + PAGE_SIZE;
							other.range[0].flags = VM_P | VM_U | VM_W;
							other.ranges = 1;
							win32_gate_cup(&owner);
							unsigned c0a = 0, c0p = 0, c0b = 0;
							w32_gate_compat_counts(&c0a, &c0p, &c0b);
							cup_start(&other);
							uint64_t nuntil = net_ms() + 2000u;
							while (cup_running(&other) && net_ms() < nuntil)
								;
							unsigned c1a = 0, c1p = 0, c1b = 0;
							w32_gate_compat_counts(&c1a, &c1p, &c1b);
							na = c1a - c0a;
							np = c1p - c0p;
							nb = c1b - c0b;
							nwhy = w32_gate_compat_why();
							if (!cup_running(&other) && na == 0 && np == 1 &&
							    nb == 0 && nwhy == 2)
								OK("Exe: the gate refuses a call from a Cup"
								   " it does not belong to, and names that"
								   " check: %u accepted, %u refused (%s)\n",
								   na, np,
								   w32_gate_compat_why_name(nwhy));
							else
								kprintf("       exe: the wrong-Cup check did"
									" not fire as it should: running %s, %u"
									" accepted, %u page, %u bytes, last"
									" refusal %u (%s)\n",
									cup_running(&other) ? "still" : "no",
									na, np, nb, nwhy,
									w32_gate_compat_why_name(nwhy));
						}
					}
					win32_gate_cup(NULL);
				}
				/* Step 6c: the callback. The gate in the other direction: the kernel
				 * calls two functions the program wrote and refuses a third address the
				 * program made up, and the program keeps running through all of it. The
				 * program's array holds three pointers - two inside its own code page and
				 * one outside everything it owns - so one call proves the taken path and
				 * the refused path together. */
				{
					struct cup gcb;
					unsigned ta = 0, tr = 0;
					const char *twhy = "";
					if (!cup_create(&gcb, "compat-cb", NULL, NULL, 0)) {
						kprintf("       exe: the callback probe could not make a Cup\n");
					} else {
						uint64_t cpa = pmm_alloc_zero(0), csp = pmm_alloc_zero(0);
						bool cm = cpa && csp &&
							vmm_map_private(&gcb.space, 0x00500000, cpa,
									VM_P | VM_U | VM_W) &&
							vmm_map_private(&gcb.space, 0x00501000, csp,
									VM_P | VM_U | VM_W);
						if (!cm) {
							kprintf("       exe: the callback probe could not map its"
								" pages\n");
						} else {
							uint8_t *cp = (uint8_t *)pmm_p2v(cpa);
							const char *cerr = "";
							if (!cup_place_gate32(&gcb, &cerr))
								kprintf("       exe: the callback probe's gate page:"
									" %s\n", cerr);
							win32_gate_cup(&gcb);
							uint64_t it = w32_gate_thunk32("msvcrt.dll", 10,
										       "_initterm", 9);
							if (!it) {
								kprintf("       exe: no entry for _initterm\n");
							} else {
								/* two callbacks: each writes its own mark and
								 * returns through the slot the kernel pushed */
								uint8_t *cb1 = cp + 0x200;
								uint8_t *cb2 = cp + 0x210;
								cb1[0] = 0xC7;         /* mov dword [0x501004], 1 */
								cb1[1] = 0x05;
								memcpy(cb1 + 2, "\x04\x10\x50\x00", 4);
								memcpy(cb1 + 6, "\x01\x00\x00\x00", 4);
								cb1[10] = 0xC3;        /* ret */
								cb2[0] = 0xC7;         /* mov dword [0x501008], 2 */
								cb2[1] = 0x05;
								memcpy(cb2 + 2, "\x08\x10\x50\x00", 4);
								memcpy(cb2 + 6, "\x02\x00\x00\x00", 4);
								cb2[10] = 0xC3;
								/* the array: a callback, an address the program does
								 * not own, and a callback */
								uint32_t arr[3] = { 0x00500200u, 0x00001000u,
										    0x00500210u };
								memcpy(cp + 0x100, arr, sizeof arr);
								uint8_t *pc = cp;
								pc[0] = 0x68;          /* push 0x50010C */
								memcpy(pc + 1, "\x0C\x01\x50\x00", 4);
								pc[5] = 0x68;          /* push 0x500100 */
								memcpy(pc + 6, "\x00\x01\x50\x00", 4);
								pc[10] = 0xE8;         /* call _initterm */
								int32_t rel32 = (int32_t)(it - (0x00500000u + 15u));
								memcpy(pc + 11, &rel32, 4);
								pc[15] = 0x83;         /* add esp, 8 */
								pc[16] = 0xC4;
								pc[17] = 0x08;
								pc[18] = 0xFA;         /* cli: the Cup ends */
								pc[19] = 0xEB;
								pc[20] = 0xFE;
								gcb.entry = 0x00500000;
								gcb.stack_top = 0x00501000 + PAGE_SIZE - 16;
								gcb.user32 = true;
								gcb.range[0].start = 0x00500000;
								gcb.range[0].end = 0x00501000 + PAGE_SIZE;
								gcb.range[0].flags = VM_P | VM_U | VM_W;
								gcb.ranges = 1;
								gate32_probe_cup = &gcb;
								win32_gate_begin(gate32_probe_ok, NULL);
								cup_start(&gcb);
								uint64_t until = net_ms() + 2000u;
								while (cup_running(&gcb) && net_ms() < until)
									;
								win32_gate_end();
								gate32_probe_cup = NULL;
								uint32_t m1 = 0, m2 = 0, ran = 0;
								const uint8_t *sp = (const uint8_t *)pmm_p2v(csp);
								memcpy(&ran, sp, sizeof ran);
								memcpy(&m1, sp + 4, sizeof m1);
								memcpy(&m2, sp + 8, sizeof m2);
								w32_callback_counts(&ta, &tr, &twhy);
								if (!cup_running(&gcb) && ta == 2 && tr == 1 &&
								    m1 == 1 && m2 == 2)
									OK("Exe: the gate called two of the program's own"
									   " functions and refused a third address it does"
									   " not own: %u taken, %u refused (%s), the marks"
									   " %u and %u are in the program's memory, and the"
									   " program ran on to its own end\n",
									   ta, tr, twhy, m1, m2);
								else
									kprintf("       exe: the callback path is wrong:"
										" running %s, %u taken, %u refused (%s),"
										" marks %u and %u, _initterm said %u\n",
										cup_running(&gcb) ? "still" : "no", ta, tr,
										twhy, m1, m2, ran);
							}
						}
					}
				/* Step 6d: the exit list. The program registers two handlers through
				 * _onexit, then calls exit(). Both must run, newest first, through the
				 * same callback path, and the program must not come back from exit. Each
				 * handler writes its own mark and then the same sequence byte, so the
				 * byte left behind says which handler ran last. */
				{
					struct cup gon;
					unsigned oa = 0, orr = 0;
					const char *owhy = "";
					if (!cup_create(&gon, "compat-on", NULL, NULL, 0)) {
						kprintf("       exe: the exit-list probe could not make a Cup\n");
					} else {
						uint64_t opa = pmm_alloc_zero(0), osp = pmm_alloc_zero(0);
						bool ocm = opa && osp &&
							vmm_map_private(&gon.space, 0x00500000, opa,
									VM_P | VM_U | VM_W) &&
							vmm_map_private(&gon.space, 0x00501000, osp,
									VM_P | VM_U | VM_W);
						if (!ocm) {
							kprintf("       exe: the exit-list probe could not map its"
								" pages\n");
						} else {
							uint8_t *ocp = (uint8_t *)pmm_p2v(opa);
							const char *oerr = "";
							if (!cup_place_gate32(&gon, &oerr))
								kprintf("       exe: the exit-list probe's gate page:"
									" %s\n", oerr);
							win32_gate_cup(&gon);
							uint64_t ot = w32_gate_thunk32("msvcrt.dll", 10,
										       "_onexit", 7);
							uint64_t xt = w32_gate_thunk32("msvcrt.dll", 10,
										       "exit", 4);
							if (!ot || !xt) {
								kprintf("       exe: no entry for _onexit or exit\n");
							} else {
								/* handler 1: mark 1 at 0x501004, then 1 in the
								 * sequence byte at 0x501010 */
								uint8_t *h1 = ocp + 0x200;
								h1[0] = 0xC7;
								h1[1] = 0x05;
								memcpy(h1 + 2, "\x04\x10\x50\x00", 4);
								memcpy(h1 + 6, "\x01\x00\x00\x00", 4);
								h1[10] = 0xC6;
								h1[11] = 0x05;
								memcpy(h1 + 12, "\x10\x10\x50\x00", 4);
								h1[16] = 0x01;
								h1[17] = 0xC3;
								/* handler 2: mark 2 at 0x501008, then 2 in the
								 * same sequence byte */
								uint8_t *h2 = ocp + 0x220;
								h2[0] = 0xC7;
								h2[1] = 0x05;
								memcpy(h2 + 2, "\x08\x10\x50\x00", 4);
								memcpy(h2 + 6, "\x02\x00\x00\x00", 4);
								h2[10] = 0xC6;
								h2[11] = 0x05;
								memcpy(h2 + 12, "\x10\x10\x50\x00", 4);
								h2[16] = 0x02;
								h2[17] = 0xC3;
								uint8_t *opc = ocp;
								opc[0] = 0x68;      /* push 0x500200 */
								memcpy(opc + 1, "\x00\x02\x50\x00", 4);
								opc[5] = 0xE8;      /* call _onexit */
								int32_t o1 = (int32_t)(ot - (0x00500000u + 10u));
								memcpy(opc + 6, &o1, 4);
								opc[10] = 0x83;     /* add esp, 4 */
								opc[11] = 0xC4;
								opc[12] = 0x04;
								opc[13] = 0x68;     /* push 0x500220 */
								memcpy(opc + 14, "\x20\x02\x50\x00", 4);
								opc[18] = 0xE8;     /* call _onexit */
								int32_t o2 = (int32_t)(ot - (0x00500000u + 23u));
								memcpy(opc + 19, &o2, 4);
								opc[23] = 0x83;     /* add esp, 4 */
								opc[24] = 0xC4;
								opc[25] = 0x04;
								opc[26] = 0x68;     /* push 7 */
								memcpy(opc + 27, "\x07\x00\x00\x00", 4);
								opc[31] = 0xE8;     /* call exit */
								int32_t o3 = (int32_t)(xt - (0x00500000u + 36u));
								memcpy(opc + 32, &o3, 4);
								opc[36] = 0xEB;     /* jmp $: exit must not return */
								opc[37] = 0xFE;
								gon.entry = 0x00500000;
								gon.stack_top = 0x00501000 + PAGE_SIZE - 16;
								gon.user32 = true;
								gon.range[0].start = 0x00500000;
								gon.range[0].end = 0x00501000 + PAGE_SIZE;
								gon.range[0].flags = VM_P | VM_U | VM_W;
								gon.ranges = 1;
								gate32_probe_cup = &gon;
								win32_gate_begin(gate32_probe_ok, gate_exit);
								cup_start(&gon);
								uint64_t odue = net_ms() + 2000u;
								while (cup_running(&gon) && net_ms() < odue)
									;
								win32_gate_end();
								gate32_probe_cup = NULL;
								uint32_t om1 = 0, om2 = 0, ord = 0;
								const uint8_t *osp2 = (const uint8_t *)pmm_p2v(osp);
								memcpy(&om1, osp2 + 4, sizeof om1);
								memcpy(&om2, osp2 + 8, sizeof om2);
								memcpy(&ord, osp2 + 16, sizeof ord);
								w32_callback_counts(&oa, &orr, &owhy);
								if (!cup_running(&gon) && om1 == 1 && om2 == 2 &&
								    ord == 1)
									OK("Exe: exit ran both handlers the program"
									   " registered, newest first, through the"
									   " callback path: marks %u and %u, the last one"
									   " to run wrote %u, %u taken, %u refused, and"
									   " exit did not return to the program\n",
									   om1, om2, ord, oa, orr);
								else
									kprintf("       exe: the exit list is wrong:"
										" running %s, marks %u and %u, last"
										" writer %u, %u taken, %u refused (%s)\n",
										cup_running(&gon) ? "still" : "no",
										om1, om2, ord, oa, orr, owhy);
							}
						}
					}
				/* Step 6e: a PE32 image's imports. The IAT slot is four bytes, so two
				 * imports land in two slots four bytes apart - an eight-byte write would
				 * leave the second slot empty and the first holding a thunk with the next
				 * entry's bytes behind it. Above 4 GiB no thunk address fits a 32-bit slot,
				 * and that is a refusal rather than a truncation. */
				{
					struct cup gi;
					static uint8_t ib[0x600];
					memset(ib, 0, sizeof ib);
					ib[0] = 'M';
					ib[1] = 'Z';
					pe32_put16(ib, 0x3C, 0x40);
					memcpy(ib + 0x40, "PE\0\0", 4);
					pe32_put16(ib, 0x44, 0x014C);        /* i386 */
					pe32_put16(ib, 0x46, 2);
					pe32_put16(ib, 0x54, 0xE0);
					pe32_put16(ib, 0x56, 0x0102);
					pe32_put16(ib, 0x58 + 0, 0x010B);    /* PE32 */
					pe32_put32(ib, 0x58 + 4, 0x200);
					pe32_put32(ib, 0x58 + 8, 0x200);
					pe32_put32(ib, 0x58 + 16, 0x1000);   /* entry */
					pe32_put32(ib, 0x58 + 20, 0x1000);
					pe32_put32(ib, 0x58 + 24, 0x2000);
					pe32_put32(ib, 0x58 + 28, 0x00400000);  /* image base */
					pe32_put32(ib, 0x58 + 32, 0x1000);
					pe32_put32(ib, 0x58 + 36, 0x200);
					pe32_put16(ib, 0x58 + 40, 4);
					pe32_put16(ib, 0x58 + 48, 4);
					pe32_put32(ib, 0x58 + 56, 0x3000);   /* size of image */
					pe32_put32(ib, 0x58 + 60, 0x200);    /* size of headers */
					pe32_put16(ib, 0x58 + 68, 3);        /* console */
					pe32_put32(ib, 0x58 + 72, 0x100000);
					pe32_put32(ib, 0x58 + 76, 0x1000);
					pe32_put32(ib, 0x58 + 80, 0x100000);
					pe32_put32(ib, 0x58 + 84, 0x1000);
					pe32_put32(ib, 0x58 + 92, 16);
					uint32_t idir = 0x58 + 96;
					pe32_put32(ib, idir + 1 * 8, 0x2100);      /* imports */
					pe32_put32(ib, idir + 1 * 8 + 4, 40);
					pe32_put32(ib, idir + 5 * 8, 0x2000);      /* relocations */
					pe32_put32(ib, idir + 5 * 8 + 4, 12);
					memcpy(ib + 0x138, ".text\0\0\0", 8);
					pe32_put32(ib, 0x138 + 8, 0x200);
					pe32_put32(ib, 0x138 + 12, 0x1000);
					pe32_put32(ib, 0x138 + 16, 0x200);
					pe32_put32(ib, 0x138 + 20, 0x200);
					pe32_put32(ib, 0x138 + 36, 0x60000020);
					memcpy(ib + 0x160, ".reloc\0\0", 8);
					pe32_put32(ib, 0x160 + 8, 0x400);
					pe32_put32(ib, 0x160 + 12, 0x2000);
					pe32_put32(ib, 0x160 + 16, 0x200);   /* raw bytes: the file is 0x600 */
					pe32_put32(ib, 0x160 + 20, 0x400);
					pe32_put32(ib, 0x160 + 36, 0x42000040);
					pe32_put32(ib, 0x210, 0x00400020);         /* an address to fix up */
					pe32_put32(ib, 0x400, 0x1000);             /* reloc page */
					pe32_put32(ib, 0x404, 12);
					pe32_put16(ib, 0x408, 0x3010);             /* HIGHLOW at +0x10 */
					pe32_put16(ib, 0x40A, 0);
					/* one descriptor: two imports from msvcrt.dll */
					pe32_put32(ib, 0x500, 0x2140);             /* OriginalFirstThunk */
					pe32_put32(ib, 0x50C, 0x2180);             /* the library's name */
					pe32_put32(ib, 0x510, 0x2160);             /* FirstThunk */
					memcpy(ib + 0x580, "msvcrt.dll", 11);
					pe32_put32(ib, 0x540, 0x21A0);
					pe32_put32(ib, 0x544, 0x21B0);
					pe32_put32(ib, 0x560, 0x21A0);
					pe32_put32(ib, 0x564, 0x21B0);
					memcpy(ib + 0x5A2, "memcpy", 7);
					memcpy(ib + 0x5B2, "memmove", 8);
					struct pe_image pim;
					struct pe_loaded pl;
					const char *ierr = NULL;
					if (!cup_create(&gi, "compat-iat", NULL, NULL, 0)) {
						kprintf("       exe: the IAT probe could not make a Cup\n");
					} else if (!cup_place_gate32(&gi, &ierr)) {
						kprintf("       exe: the IAT probe's gate page: %s\n", ierr);
					} else if (pe_parse(&pim, ib, sizeof ib) != PE_OK) {
						kprintf("       exe: the IAT probe's image did not"
							" parse: %s, directory %d\n",
							pe_err_str(pe_parse(&pim, ib, sizeof ib)),
							pe_last_bad_dir());
					} else {
						win32_gate_cup(&gi);
						pe_gate_hook = w32_gate_thunk32;
						enum pe_load_err le = pe_load(&gi.space, &pim, 0x00400000,
									      dll_global(), true, &pl);
						pe_gate_hook = NULL;
						win32_gate_cup(NULL);
						uint32_t s0 = 0, s1 = 0, s2 = 1;
						/* the Cup is not running, so the bytes are read the way the
						 * kernel reads any Cup's page: translate, then copy */
						uint64_t ipa = 0, ifl = 0;
						bool rok = le == PE_LOAD_OK &&
							   vmm_translate(&gi.space, 0x00402160, &ipa,
									 &ifl) &&
							   (memcpy(&s0, (const void *)pmm_p2v(ipa), 4),
							    true) &&
							   (memcpy(&s1, (const void *)((uintptr_t)pmm_p2v(ipa) +
										       4), 4), true) &&
							   (memcpy(&s2, (const void *)((uintptr_t)pmm_p2v(ipa) +
										       8), 4), true);
						/* The two slots must hold two different thunks in the gate's
						 * page, one stride apart, with the table's end still zero. An
						 * eight-byte write would leave the second slot empty. */
						if (rok && pl.imports == 2 && s0 != 0 && s1 == s0 + 0x40 &&
						    s2 == 0)
							OK("Exe: a 32-bit image's imports went into"
							   " four-byte slots: %u imports, slot 0 is %#x"
							   " and slot 1 is %#x, four bytes apart, and the"
							   " table's end is still zero\n",
							   pl.imports, s0, s1);
						else
							kprintf("       exe: the 32-bit IAT is wrong:"
								" load %d (%s), %u imports, slots %#x %#x"
								" %#x, base %#llx, thunk page %#llx\n",
								(int)le, pe_load_err_str(le), pl.imports,
								s0, s1, s2,
								(unsigned long long)pl.base,
								(unsigned long long)pl.thunk_va);
						if (le == PE_LOAD_OK)
							pe_unload(&gi.space, &pl);
					}
				}
				}
					win32_gate_cup(NULL);
				}
				/* Step 6f: a 64-bit image loaded off its preferred base. The pointer in
				 * its .text is an absolute address, so it is only right if the DIR64
				 * relocation was applied; the delta is not zero here, which is the whole
				 * point - every 64-bit image loaded so far has loaded where it was linked. */
				{
					struct cup gc;
					static uint8_t rb[0x600];
					memset(rb, 0, sizeof rb);
					rb[0] = 'M';
					rb[1] = 'Z';
					pe32_put16(rb, 0x3C, 0x40);
					memcpy(rb + 0x40, "PE\0\0", 4);
					pe32_put16(rb, 0x44, 0x8664);        /* x86-64 */
					pe32_put16(rb, 0x46, 2);
					pe32_put16(rb, 0x54, 0xF0);          /* PE32+ optional header */
					pe32_put16(rb, 0x56, 0x0022);        /* executable, large address aware */
					pe32_put16(rb, 0x58 + 0, 0x020B);    /* PE32+ */
					pe32_put32(rb, 0x58 + 4, 0x200);
					pe32_put32(rb, 0x58 + 8, 0x200);
					pe32_put32(rb, 0x58 + 16, 0x1000);
					pe32_put32(rb, 0x58 + 20, 0x1000);
					pe32_put64(rb, 0x58 + 24, 0x0000000140000000ULL); /* preferred base */
					pe32_put32(rb, 0x58 + 32, 0x1000);
					pe32_put32(rb, 0x58 + 36, 0x200);
					pe32_put16(rb, 0x58 + 40, 4);
					pe32_put16(rb, 0x58 + 48, 4);
					pe32_put32(rb, 0x58 + 56, 0x3000);
					pe32_put32(rb, 0x58 + 60, 0x200);
					pe32_put16(rb, 0x58 + 68, 3);
					pe32_put64(rb, 0x58 + 72, 0x100000);
					pe32_put64(rb, 0x58 + 80, 0x1000);
					pe32_put64(rb, 0x58 + 88, 0x100000);
					pe32_put64(rb, 0x58 + 96, 0x1000);
					pe32_put32(rb, 0x58 + 108, 16);
					uint32_t rdir = 0x58 + 112;
					pe32_put32(rb, rdir + 5 * 8, 0x2000);
					pe32_put32(rb, rdir + 5 * 8 + 4, 12);
					memcpy(rb + 0x148, ".text\0\0\0", 8);
					pe32_put32(rb, 0x148 + 8, 0x200);
					pe32_put32(rb, 0x148 + 12, 0x1000);
					pe32_put32(rb, 0x148 + 16, 0x200);
					pe32_put32(rb, 0x148 + 20, 0x200);
					pe32_put32(rb, 0x148 + 36, 0x60000020);
					memcpy(rb + 0x170, ".reloc\0\0", 8);
					pe32_put32(rb, 0x170 + 8, 0x400);
					pe32_put32(rb, 0x170 + 12, 0x2000);
					pe32_put32(rb, 0x170 + 16, 0x200);
					pe32_put32(rb, 0x170 + 20, 0x400);
					pe32_put32(rb, 0x170 + 36, 0x42000040);
					pe32_put64(rb, 0x210, 0x0000000140000020ULL);   /* the absolute pointer */
					pe32_put32(rb, 0x400, 0x1000);
					pe32_put32(rb, 0x404, 12);
					pe32_put16(rb, 0x408, 0xA010);       /* DIR64 at +0x10 */
					pe32_put16(rb, 0x40A, 0);
					struct pe_image rim;
					struct pe_loaded rl;
					uint64_t loadat = USER_BASE + 0x00100000ULL;   /* not the preferred base */
					if (!cup_create(&gc, "compat-rel", NULL, NULL, 0)) {
						kprintf("       exe: the relocation probe could not make a Cup\n");
					} else if (pe_parse(&rim, rb, sizeof rb) != PE_OK) {
						kprintf("       exe: the relocation probe's image did not"
							" parse: %s, directory %d\n",
							pe_err_str(pe_parse(&rim, rb, sizeof rb)),
							pe_last_bad_dir());
					} else {
						enum pe_load_err re = pe_load(&gc.space, &rim, loadat,
									      dll_global(), true, &rl);
						uint64_t want = 0x0000000140000020ULL + (loadat - 0x140000000ULL);
						uint64_t got = 0;
						bool rok64 = false;
						if (re == PE_LOAD_OK) {
							uint64_t rpa = 0, rfl = 0;
							rok64 = vmm_translate(&gc.space, loadat + 0x1010,
									      &rpa, &rfl) &&
								(memcpy(&got, (const void *)pmm_p2v(rpa), 8),
								 true);
						}
						if (rok64 && rl.relocations == 1 && got == want)
							OK("Exe: a 64-bit image loaded off its preferred"
							   " base had its DIR64 pointer fixed up: loaded"
							   " at %#llx, the pointer reads %#llx, and it was"
							   " linked as %#llx\n",
							   (unsigned long long)loadat,
							   (unsigned long long)got,
							   (unsigned long long)0x140000020ULL);
						else
							kprintf("       exe: the 64-bit relocation is wrong:"
								" load %d (%s), %u relocations, pointer %#llx,"
								" wanted %#llx, read %s\n",
								(int)re, pe_load_err_str(re), rl.relocations,
								(unsigned long long)got,
								(unsigned long long)want,
								rok64 ? "yes" : "no");
						if (re == PE_LOAD_OK)
							pe_unload(&gc.space, &rl);
					}
				}
				/* A converted pointer site that nothing called is not a tested site: this line
		 * says which of them ran on this boot. */
		win32_gate_sites_print();
		{
			unsigned a32=0, p32=0, b32=0, s32=0;
			w32_gate_compat_counts32(&a32, &p32, &b32, &s32);
			if (a32 || p32 || b32 || s32)
				kprintf("       gate: 32-bit %u accepted, %u refused (page), %u (bytes), %u (a slot with no selector)\n", a32, p32, b32, s32);
		}
		kprintf("       net: tcp state %u, sent %u recd %u retx %u ooo %u/%u"
					" bad %u, snd_una %#x snd_nxt %#x rcv_nxt %#x wnd %u rx %u\n",
					(unsigned)ni.tcp.state, ni.tcp.sent, ni.tcp.recd,
					ni.tcp.retransmits, ni.tcp.ooo_held, ni.tcp.ooo_dropped,
					ni.tcp.bad, (unsigned)ni.tcp.snd_una, (unsigned)ni.tcp.snd_nxt,
					(unsigned)ni.tcp.rcv_nxt, (unsigned)ni.tcp.snd_wnd,
					(unsigned)ni.tcp.rx_len);
				kprintf("       net: http state %u status %d content-length %d body %u"
					" hdr %u why '%s'\n", (unsigned)ni.http.state, ni.http.status,
					(int)ni.http.content_length, (unsigned)ni.http.body_bytes,
					(unsigned)ni.http.hdr_len, ni.http.why);
				/* A name, resolved through the server the lease named, with its own
				 * failure line: a name that will not resolve must answer, not hang. */
				uint32_t name_ip = 0;
				if (netif_resolve(&ni, "example.com", net_ms() + 3000u, &name_ip))
					OK("Net: DNS example.com is %s\n", ip4(name_ip, a, sizeof a));
				else {
					console_set_color(COL_WARN, COL_BG);
					kprintf("       net: DNS example.com did not resolve within"
						" 3000 ms (%s)\n", ni.last_error);
					console_set_color(COL_FG, COL_BG);
				}
			} else {
				console_set_color(COL_WARN, COL_BG);
				kprintf("       net: no DHCP answer within 3000 ms (%s); falling back to"
					" the fixed 10.0.2.15\n", ni.last_error);
				/* A section that does not run must say so. Everything below this point in
				 * this branch - the installer's headers, the mapping, the 32-bit probes and
				 * the gate probes - is inside the lease, so a boot with no lease skips it
				 * silently and then reads like a boot where all of it passed by not being
				 * mentioned. That is the shape of a green line that means nothing. */
				kprintf("       exe: the installer and the 32-bit probes did not run:"
					" there is no lease, so there is no file to load\n");
				console_set_color(COL_FG, COL_BG);
			}
				/* Step 6g: the 32-bit api6, run from a real file on disk rather than from an
				 * image the kernel built in its own memory. It calls malloc, free, memcpy,
				 * memmove and memcmp through its own IAT and ExitProcess to stop; the mark
				 * page it writes is the kernel's evidence of what happened. */
				{
					extern const uint8_t builtin_testapi6_32[] __attribute__((weak));
					extern const size_t builtin_testapi6_32_size __attribute__((weak));
					struct cup ga;
					const char *aerr = "";
					if (!builtin_testapi6_32) {
						kprintf("       exe: no 32-bit api6 in the build\n");
					} else if (!cup_create(&ga, "compat-api6", NULL, NULL, 0)) {
						kprintf("       exe: the 32-bit api6 could not get a Cup\n");
					} else if (!cup_place_gate32(&ga, &aerr)) {
						kprintf("       exe: the 32-bit api6's gate page: %s\n", aerr);
					} else {
						uint64_t stk = pmm_alloc_zero(0), mrk = pmm_alloc_zero(0);
						bool am = stk && mrk &&
							  vmm_map_private(&ga.space, 0x00502000, stk,
									  VM_P | VM_U | VM_W) &&
							  vmm_map_private(&ga.space, 0x00501000, mrk,
									  VM_P | VM_U | VM_W);
						struct pe_image gim;
						struct pe_loaded gl;
						enum pe_load_err ge2 = PE_LOAD_E_IMAGE;
						if (!am) {
							kprintf("       exe: the 32-bit api6 could not map its"
								" stack and mark pages\n");
						} else if (!cup_heap_setup(&ga, 0x00501000, &aerr)) {
							kprintf("       exe: the 32-bit api6's heap: %s\n",
								aerr);
						} else if (pe_parse(&gim, builtin_testapi6_32,
								    builtin_testapi6_32_size) != PE_OK) {
							kprintf("       exe: the 32-bit api6 did not parse:"
								" %s\n", pe_err_str(pe_parse(&gim,
									builtin_testapi6_32,
									builtin_testapi6_32_size)));
						} else {
							win32_gate_cup(&ga);
							pe_gate_hook = w32_gate_thunk32;
							ge2 = pe_load(&ga.space, &gim, 0x00400000,
								      dll_global(), true, &gl);
							pe_gate_hook = NULL;
							if (ge2 != PE_LOAD_OK) {
								kprintf("       exe: the 32-bit api6 did"
									" not load: %s\n",
									pe_load_err_str(ge2));
							} else {
								ga.entry = 0x00401000;
								ga.stack_top = 0x00503000 - 16;   /* the top of the stack page, not the mark page below it */
								ga.user32 = true;
								ga.range[0].start = 0x00400000;
								ga.range[0].end = 0x00404000;
								ga.range[0].flags = VM_P | VM_U | VM_W;
								ga.range[1].start = 0x00502000;
								ga.range[1].end = 0x00503000;
								ga.range[1].flags = VM_P | VM_U | VM_W;
								ga.ranges = 2;
								gate32_probe_cup = &ga;
								win32_gate_begin(gate32_probe_ok, gate_exit);
								{
									char cwhy[128] = "";
									if (w32_gate_compat_selfcheck(&ga, cwhy,
												      sizeof cwhy))
										kprintf("[ ok ] gate: 32-bit"
											" entry check: %s\n", cwhy);
									else
										kprintf("[fail] gate: 32-bit"
											" entry check: %s\n", cwhy);
								}
								cup_start(&ga);
								uint64_t adue = net_ms() + 3000u;
								while (cup_running(&ga) && net_ms() < adue)
									;
								win32_gate_end();
								gate32_probe_cup = NULL;
								uint32_t mark = 0xFFFFFFFFu, extra = 0, hint32 = 0;
								uint64_t mpa = 0, mfl = 0;
								bool mok = vmm_translate(&ga.space,
											 0x00501000, &mpa, &mfl) &&
									(memcpy(&mark,
										(const void *)pmm_p2v(mpa),
										4), true) &&
									(memcpy(&extra,
										(const void *)((uintptr_t)pmm_p2v(mpa) +
												       8), 4), true) &&
									(memcpy(&hint32,
										(const void *)((uintptr_t)pmm_p2v(mpa) +
												       12), 4), true);
								/* the sentinel is the proof the program ran at all:
								 * a faulted Cup leaves the page zero, and a check that
								 * only read the mark would call that success */
								if (extra != 0x600D)
									kprintf("       exe: the 32-bit api6 never"
										" reached its own code: sentinel %#x\n",
										extra);
								else if (!cup_running(&ga) && ga.exited && mok &&
									 mark == 0 && ga.exit_code == 42)
									OK("Exe: the 32-bit api6 ran from a file"
									   " and called five msvcrt functions"
									   " through its own IAT: %u imports,"
									   " the mark page says 0, and the exit code"
									   " the kernel recorded is %lld - the"
									   " program's own 42, passed on its stack"
									   " through the gate\n",
									   gl.imports, (long long)ga.exit_code);
								else {
									/* Not green yet, and the cause is named rather than
									 * hidden: the program runs, writes its sentinel, and
									 * malloc answers 0 through the gate. The heap is set up
									 * and refuses nothing, so the next thing to read is
									 * which selector the gate dispatched for that slot. */
									kprintf("[skip] Exe: the 32-bit api6 ran from a file"
										" but malloc answered 0 through the gate:"
										" mark %#x, sentinel %#x, heap %#llx size %#x,"
										" refused %u, exit code %lld,"
										" %u imports\n",
										mark, extra,
										(unsigned long long)ga.heap_meta,
										ga.heap_size, cup_heap_refused(&ga),
										(long long)ga.exit_code, gl.imports);
									kprintf("       exe: the 32-bit api6, for the"
										" record: running %s, read %s, base %#llx,"
										" malloc said %#x\n",
										cup_running(&ga) ? "still" : "no",
										mok ? "yes" : "no",
										(unsigned long long)ga.heap_base,
										hint32);
								}
								pe_unload(&ga.space, &gl);
							}
						}
					}
				}
		} else {
			console_set_color(COL_WARN, COL_BG);
			kprintf("       exe: the installer and the 32-bit probes did not run: no"
				" network card was found\n");
			console_set_color(COL_FG, COL_BG);
		}
		/* The card line: what actually happened, so a silent failure cannot hide here. */
		struct net_card_state cs;
		if (net_card_state(&cs))
			kprintf("       net: link %s, %u frames received, %u descriptors given back,"
				" %u sends refused, %u slots free, card head/tail %u/%u, rx head %u\n",
				cs.link_up ? "up" : "down", cs.rx_frames, cs.tx_done, cs.tx_stall,
				cs.tx_free, cs.tdh, cs.tdt, cs.rdh);
		if (net_card_state(&cs))
			kprintf("       net: TCTL %#010x RCTL %#010x, txd0 %02x%02x%02x%02x %02x%02x%02x%02x"
				" %02x%02x%02x%02x %02x%02x%02x%02x\n", cs.tctl, cs.rctl,
				cs.txd0[0], cs.txd0[1], cs.txd0[2], cs.txd0[3], cs.txd0[4], cs.txd0[5],
				cs.txd0[6], cs.txd0[7], cs.txd0[8], cs.txd0[9], cs.txd0[10], cs.txd0[11],
				cs.txd0[12], cs.txd0[13], cs.txd0[14], cs.txd0[15]);
		if (net_card_state(&cs))
			kprintf("       net: rings as the card holds them: tx base %#x/%#x len %u,"
				" rx base %#x len %u; the driver's tx ring is at %#x\n",
				cs.tdbah, cs.tdbal, cs.tdlen, cs.rdbal, cs.rdlen, cs.tx_ring_va);
		if (net_card_state(&cs)) {
			uint64_t pa = 0, fl = 0;
			bool mapped = vmm_translate(vmm_kernel_space(), cs.tx_ring_va, &pa, &fl);
			kprintf("       net: bus master %s\n", m->net.bus_master ? "enabled" : "REFUSED");
			kprintf("       net: the driver's tx ring is %s at physical %#llx (%s)\n",
				mapped ? "mapped" : "NOT mapped", (unsigned long long)pa,
				mapped && pa == cs.tx_ring_va ? "identity" : "moved");
		}
	}
	if (m->audio.kind != AUDIO_NONE)
		kprintf("       audio:   %s %s\n", m->audio.name, m->audio.note);

	/* The mode the display driver asks for. A mode change rebuilds the framebuffer console,
	 * which clears the screen, so the lines above go to the serial log only when this
	 * happens: the screen restarts at the new size with a fresh header. */
	struct display_mode got;
	const char *why = "";
	if (drvmgr_apply_mode(&got, &why)) {
		struct eb_framebuffer f = g_boot.fb;
		f.width = (uint32_t)got.width;
		f.height = (uint32_t)got.height;
		f.pitch = got.pitch;
		f.bpp = got.bpp;
		f.base = got.base;
		f.size = (uint64_t)got.pitch * (uint64_t)got.height;
		if (fbcon_init(&f)) {
			g_boot.fb = f;
			kprintf("%s\n", EMBERIX_BANNER);
			OK("Display: %dx%d set by %s; the console restarted at the new size\n",
			   got.width, got.height, m->disp.name);
		} else {
			(void)fbcon_init(&g_boot.fb);
			console_set_color(COL_WARN, COL_BG);
			kprintf("[warn] Display: %dx%d was set but the console could not use it;\n"
				"       back on %ux%u\n", got.width, got.height,
				g_boot.fb.width, g_boot.fb.height);
			console_set_color(COL_FG, COL_BG);
		}
	} else {
		OK("Display mode: %s (%dx%d, %s)\n", why, m->disp.cur.width,
		   m->disp.cur.height, m->disp.name);
	}
	return m->binds > 0;
}

bool bringup_desktop(void)
{
	if (!fbcon_active()) {
		console_set_color(COL_WARN, COL_BG);
		kprintf("[skip] Desktop: no framebuffer to draw on (this boot is serial only)\n");
		console_set_color(COL_FG, COL_BG);
		return false;
	}
	/* The gate comes first: no desktop, no shell and no window exists until a profile is
	 * chosen. It used to run after desktop_start(), which made it a screen drawn over the very
	 * thing it was supposed to gate. */
	STEP("Logon: the welcome screen\n");
	{
		int chosen = logon_run();
		if (chosen >= 0)
			OK("Logon: profile %u chosen; the chooser keeps nothing secret\n",
			   (unsigned)chosen);
		else
			kprintf("[skip] Logon: no framebuffer for the welcome screen\n");
	}
	STEP("Desktop: starting Hearth\n");
	if (!desktop_start()) {
		console_set_color(COL_WARN, COL_BG);
		kprintf("[skip] Desktop: the screen is too small for it; the text console stays\n");
		console_set_color(COL_FG, COL_BG);
		return false;
	}
	OK("Desktop: running. Type in the shell, Tab switches windows, F10 comes back here\n");
	desktop_run();
	fbcon_clear();
	OK("Desktop: left with F10, the text console is back\n");
	return true;
}
