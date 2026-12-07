/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The first Emberix program: a static ELF that runs in ring 3, in its own Cup, with no
 * libc and no dynamic linking. Everything it does with the outside world is a Spark call
 * or a foreign call name that the Cup's API map routes to one.
 *
 * It prints through Spark sys.write, asks for a route decision on a real path, calls
 * Win32's CreateFileW (routed to Spark file.open) and OpenProcess (denied), reads the
 * clock, and exits.
 */
#include <emberix/spark.h>

#define API_SELECTOR (1ULL << 63)
#define ACCESS_WRITE 2u

static long spark4(uint64_t sel, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3)
{
	register uint64_t rax __asm__("rax") = sel;
	register uint64_t rdi __asm__("rdi") = a0;
	register uint64_t rsi __asm__("rsi") = a1;
	register uint64_t rdx __asm__("rdx") = a2;
	register uint64_t r10 __asm__("r10") = a3;
	/* The kernel returns rax and rdx and preserves every other register, so rdx is the only
	 * input that comes back changed: declare it in-out and this stays true however the
	 * compiler schedules the call. rcx and r11 are the CPU's own syscall scratch. */
	__asm__ volatile("syscall"
			 : "+r"(rax), "+r"(rdx)
			 : "r"(rdi), "r"(rsi), "r"(r10)
			 : "rcx", "r11", "memory");
	return (long)rax;
}

/* Same call, but keeps the second result (rdx): time.now returns seconds and nanoseconds. */
static long spark4_2(uint64_t sel, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t *out1)
{
	register uint64_t rax __asm__("rax") = sel;
	register uint64_t rdi __asm__("rdi") = a0;
	register uint64_t rsi __asm__("rsi") = a1;
	register uint64_t rdx __asm__("rdx") = a2;
	register uint64_t r10 __asm__("r10") = a3;
	__asm__ volatile("syscall"
			 : "+r"(rax), "+r"(rdx)
			 : "r"(rdi), "r"(rsi), "r"(r10)
			 : "rcx", "r11", "memory");
	*out1 = rdx;
	return (long)rax;
}

static uint64_t slen(const char *s)
{
	uint64_t n = 0;
	while (s[n])
		n++;
	return n;
}

static void put(const char *s) { spark4(SPARK_SYS_WRITE, (uint64_t)(uintptr_t)s, slen(s), 0, 0); }

static void put_dec(long v)
{
	char buf[24];
	int i = 0;
	unsigned long long u = v < 0 ? (unsigned long long)(-v) : (unsigned long long)v;
	do {
		buf[i++] = (char)('0' + u % 10);
		u /= 10;
	} while (u);
	if (v < 0)
		buf[i++] = '-';
	while (i--)
		spark4(SPARK_SYS_WRITE, (uint64_t)(uintptr_t)&buf[i], 1, 0, 0);
}

static void put_hex(uint64_t v)
{
	static const char digits[] = "0123456789abcdef";
	char buf[18];
	buf[0] = '0';
	buf[1] = 'x';
	for (int i = 0; i < 16; i++)
		buf[2 + i] = digits[(v >> (60 - 4 * i)) & 0xF];
	spark4(SPARK_SYS_WRITE, (uint64_t)(uintptr_t)buf, sizeof(buf), 0, 0);
}

/* A foreign call: the name goes to the Cup's API map, which answers deny, route or synthesize. */
static long foreign(const char *name, uint64_t a2, uint64_t a3)
{
	return spark4(API_SELECTOR, (uint64_t)(uintptr_t)name, slen(name), a2, a3);
}

static void report(const char *what, long result)
{
	put("  ");
	put(what);
	put(" -> ");
	if (result < 0) {
		put("error ");
		put_dec(-result);
	} else {
		put_dec(result);
	}
	put("\n");
}

void _start(void)
{
	put("Cup: hello from ring 3. Every line below is a Spark call.\n");

	/* 1. The Shape's answer for a real path (Deny, Route or Synthesize). */
	static char path[] = "C:\\Users\\Sam\\Documents\\Letter.txt";
	static char target[128];
	long action = spark4(SPARK_ROUTE_DECIDE, (uint64_t)(uintptr_t)path, sizeof(path) - 1,
			     ACCESS_WRITE, (uint64_t)(uintptr_t)target);
	put("route.decide ");
	put(path);
	put(" -> ");
	if (action == 0) {
		put("DENY\n");
	} else if (action == 1) {
		put("ROUTE to ");
		put(target);
		put("\n");
	} else {
		put("SYNTHESIZE\n");
	}

	/* 2. A Win32 name, routed by the API map to Spark file.open. */
	report("CreateFileW", foreign("CreateFileW", (uint64_t)(uintptr_t)path, sizeof(path) - 1));

	/* 3. A Win32 name the map denies. */
	report("OpenProcess", foreign("OpenProcess", 0, 0));

	/* 4. A Win32 name the map answers with a stand-in: the cup's own clock. */
	report("GetTickCount64", foreign("GetTickCount64", 0, 0));

	/* 5. A name nobody mapped: denied, not guessed. */
	report("NtQueryTimerResolution", foreign("NtQueryTimerResolution", 0, 0));

	/* 6. Ember Time: seconds since 2000-01-01 UTC, and nanoseconds. */
	uint64_t nsec = 0;
	long sec = spark4_2(SPARK_TIME_NOW, 0, 0, 0, 0, &nsec);
	put("  time.now -> ");
	put_hex((uint64_t)sec);
	put(" s, ");
	put_hex(nsec);
	put(" ns\n");

	/* 7. The syscall rate. One cheap call, two hundred thousand times, timed with the same
	 * call: the number only means something compared with itself on another build, which is
	 * exactly what it is for - the entry path is about to change. */
	{
		uint64_t t0 = 0, t1 = 0;
		(void)spark4_2(SPARK_TIME_NOW, 0, 0, 0, 0, &t0);
		for (unsigned i = 0; i < 200000; i++)
			(void)spark4(SPARK_TIME_NOW, 0, 0, 0, 0);
		(void)spark4_2(SPARK_TIME_NOW, 0, 0, 0, 0, &t1);
		uint64_t ns = t1 > t0 ? t1 - t0 : 0;
		/* The number is reported as the exit code, in milliseconds, because a line written
		 * to the console is interleaved with the screen's own escape codes in the log and
		 * cannot be read back. The kernel's exit line prints the code and the call count. */
		put("  calls: 200000 time.now, ms in the exit code\n");
		spark4(SPARK_CUP_EXIT, ns / 1000000u, 0, 0, 0);
		for (;;)
			;
	}

	put("Cup: done, exiting through Spark.\n");
	spark4(SPARK_CUP_EXIT, 0, 0, 0, 0);
	for (;;)
		;
}
