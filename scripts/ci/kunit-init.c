// SPDX-License-Identifier: GPL-2.0-only
/*
 * Minimal /init for the KUnit QEMU run (scripts/ci/kunit-qemu.sh).
 *
 * Freestanding arm64 Linux program: no libc, raw system calls. It loads
 * /kdal.ko (built with KDAL_KUNIT=y, so the suites run while the module
 * loads and print KTAP on the kernel log), reports the result, prints
 * KDAL's resource demand (debugfs "demand") between markers, waits for the
 * console to send it all, and powers the machine off so QEMU exits.
 *
 * The report goes to /dev/kmsg, one record per line with the tag
 * "KDAL-DEMAND| ": the kernel prints its own lines later, from the
 * console's printing thread, so lines written to the console directly can
 * land between KUnit's (KDAL docs/open-findings-20261121.md, F3); kernel
 * log records keep their order and are never split.
 *
 * /dev/kmsg keeps only 10 records per 5 s of each open file unless
 * printk.devkmsg=on is on the command line, and drops the rest while the
 * write still returns success (kernel/printk/printk.c, devkmsg_write).
 * HAVEN boots this program as partition A's /init without that parameter,
 * so the program turns the limit off itself (K5-1, KDAL
 * docs/a5-kdal-20261229.md), and says so when it cannot.
 */

#define AT_FDCWD		-100
#define O_RDONLY		0
#define O_WRONLY		1
#define NR_IOCTL		29
#define NR_READ			63
#define NR_WRITE		64
#define NR_CLOSE		57
#define NR_MOUNT		40
#define NR_OPENAT		56
#define NR_REBOOT		142
#define NR_FINIT_MODULE		273
#define NR_NEWFSTATAT		79
#define NR_MKDIRAT		34
#define NR_NANOSLEEP		101
#define NR_DELETE_MODULE	106
#define O_NONBLOCK		04000
#define TCSBRK			0x5409
#define REBOOT_MAGIC1		0xfee1dead
#define REBOOT_MAGIC2		672274793
#define REBOOT_POWER_OFF	0x4321fedc

static long sys3(long nr, long a, long b, long c)
{
	register long x8 __asm__("x8") = nr;
	register long x0 __asm__("x0") = a;
	register long x1 __asm__("x1") = b;
	register long x2 __asm__("x2") = c;

	__asm__ volatile("svc #0"
			 : "+r"(x0)
			 : "r"(x8), "r"(x1), "r"(x2)
			 : "memory");
	return x0;
}

static long sys4(long nr, long a, long b, long c, long d)
{
	register long x8 __asm__("x8") = nr;
	register long x0 __asm__("x0") = a;
	register long x1 __asm__("x1") = b;
	register long x2 __asm__("x2") = c;
	register long x3 __asm__("x3") = d;

	__asm__ volatile("svc #0"
			 : "+r"(x0)
			 : "r"(x8), "r"(x1), "r"(x2), "r"(x3)
			 : "memory");
	return x0;
}

static long sys5(long nr, long a, long b, long c, long d, long e)
{
	register long x8 __asm__("x8") = nr;
	register long x0 __asm__("x0") = a;
	register long x1 __asm__("x1") = b;
	register long x2 __asm__("x2") = c;
	register long x3 __asm__("x3") = d;
	register long x4 __asm__("x4") = e;

	__asm__ volatile("svc #0"
			 : "+r"(x0)
			 : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4)
			 : "memory");
	return x0;
}

static void say(const char *s)
{
	long n = 0;

	while (s[n])
		n++;
	sys3(NR_WRITE, 1, (long)s, n);
}

/* One kernel log record: tag, then n bytes of s (one line). */
static void report_tag(long kmsg, const char *tag, const char *s, long n)
{
	static char rec[1024];
	long k = 0;

	for (long i = 0; tag[i]; i++)
		rec[k++] = tag[i];
	if (k + n + 1 > (long)sizeof(rec))
		say("KDAL-CI: report line too long\n");
	for (long i = 0; i < n && k < (long)sizeof(rec) - 1; i++)
		rec[k++] = s[i];
	rec[k++] = '\n';
	sys3(NR_WRITE, kmsg, (long)rec, k);
}

static void report(long kmsg, const char *s, long n)
{
	report_tag(kmsg, "KDAL-DEMAND| ", s, n);
}

/*
 * Every line of the open file fd as one record "tag line"; says cut when the
 * file fills the buffer (64 KiB), so a cut report is never taken whole.
 */
static void report_fd(long kmsg, long fd, const char *tag, const char *cut)
{
	static char buf[65536];
	long n, len = 0, start = 0;

	while (len < (long)sizeof(buf) &&
	       (n = sys3(NR_READ, fd, (long)(buf + len), sizeof(buf) - len)) > 0)
		len += n;
	if (len == (long)sizeof(buf))
		say(cut);
	for (long i = 0; i < len; i++) {
		if (buf[i] == '\n') {
			report_tag(kmsg, tag, buf + start, i - start);
			start = i + 1;
		}
	}
	if (start < len)
		report_tag(kmsg, tag, buf + start, len - start);
}

/* 1 when /dev/kmsg takes every record: set by devkmsg_on() */
static int kmsg_all;

/*
 * Turn /dev/kmsg's rate limit off: "on\n" into
 * /proc/sys/kernel/printk_devkmsg (the newline counts: the kernel takes a
 * write only when its length is the word's plus one). printk.devkmsg= on
 * the command line locks the setting and the write fails with EINVAL; it
 * is then read back. 1 when the limit is off.
 */
static int devkmsg_on(void)
{
	static const char knob[] = "/proc/sys/kernel/printk_devkmsg";
	static char cur[16];
	long fd, n;

	sys3(NR_MKDIRAT, AT_FDCWD, (long)"/proc", 0555);
	sys5(NR_MOUNT, (long)"proc", (long)"/proc", (long)"proc", 0, 0);
	fd = sys4(NR_OPENAT, AT_FDCWD, (long)knob, O_WRONLY, 0);
	if (fd >= 0) {
		n = sys3(NR_WRITE, fd, (long)"on\n", 3);
		sys3(NR_CLOSE, fd, 0, 0);
		if (n == 3)
			return 1;
	}
	fd = sys4(NR_OPENAT, AT_FDCWD, (long)knob, O_RDONLY, 0);
	if (fd < 0)
		return 0;
	n = sys3(NR_READ, fd, (long)cur, sizeof(cur));
	sys3(NR_CLOSE, fd, 0, 0);
	return n == 3 && cur[0] == 'o' && cur[1] == 'n' && cur[2] == '\n';
}

/*
 * /dev/kdal's mode (docs/open-findings-20261219.md, A1): devtmpfs mounted
 * over /d, which held debugfs for the demand, then the node's st_mode
 * (offset 16 of arm64's struct stat) printed in octal.
 */
static void print_devnode_mode(void)
{
	static char st[128];
	static char line[] = "KDAL-CI: /dev/kdal mode 000000\n";
	unsigned int mode;
	long i;

	if (sys5(NR_MOUNT, (long)"devtmpfs", (long)"/d", (long)"devtmpfs", 0, 0) != 0) {
		say("KDAL-CI: cannot mount devtmpfs\n");
		return;
	}
	if (sys4(NR_NEWFSTATAT, AT_FDCWD, (long)"/d/kdal", (long)st, 0) != 0) {
		say("KDAL-CI: no /dev/kdal\n");
		return;
	}
	mode = *(unsigned int *)(st + 16);
	for (i = 29; i >= 24; i--, mode >>= 3)
		line[i] = (char)('0' + (mode & 7U));
	say(line);
}

/*
 * The demand report between its markers, then KDAL's device list (debugfs
 * "devices") as "KDAL-DEV| " records (K5-5, K5-10). The report is sized by
 * debugfs; this program reads up to 64 KiB.
 */
static void print_demand(void)
{
	long fd, kmsg;

	if (!kmsg_all)
		return; /* said in _start: the checks fail on it */
	if (sys5(NR_MOUNT, (long)"debugfs", (long)"/d", (long)"debugfs", 0, 0) != 0) {
		say("KDAL-CI: cannot mount debugfs\n");
		return;
	}
	fd = sys4(NR_OPENAT, AT_FDCWD, (long)"/d/kdal/demand", O_RDONLY, 0);
	if (fd < 0) {
		say("KDAL-CI: no /d/kdal/demand\n");
		return;
	}
	kmsg = sys4(NR_OPENAT, AT_FDCWD, (long)"/dev/kmsg", O_WRONLY, 0);
	if (kmsg < 0) {
		say("KDAL-CI: no /dev/kmsg\n");
		sys3(NR_CLOSE, fd, 0, 0);
		return;
	}
	report(kmsg, "KDAL-DEMAND-BEGIN", 17);
	report_fd(kmsg, fd, "KDAL-DEMAND| ", "KDAL-CI: demand truncated\n");
	report(kmsg, "KDAL-DEMAND-END", 15);
	sys3(NR_CLOSE, fd, 0, 0);
	fd = sys4(NR_OPENAT, AT_FDCWD, (long)"/d/kdal/devices", O_RDONLY, 0);
	if (fd < 0) {
		say("KDAL-CI: no /d/kdal/devices\n");
	} else {
		report_fd(kmsg, fd, "KDAL-DEV| ", "KDAL-CI: device list truncated\n");
		sys3(NR_CLOSE, fd, 0, 0);
	}
	sys3(NR_CLOSE, kmsg, 0, 0);
}

static void pause_s(long s)
{
	long ts[2] = { s, 0 };

	sys3(NR_NANOSLEEP, (long)ts, 0, 0);
}

/*
 * kmemleak, on a kernel that has it (the debug run, docs/kunit-debug-
 * 20261225.md): a scan once the objects are old enough to count (5 s),
 * every line of the result as a "KDAL-LEAK| " record; kunit-qemu.sh keeps
 * the objects whose trace names KDAL. debugfs goes on /d/k, as /d holds
 * devtmpfs by now.
 */
static int kmemleak_scan(const char *when)
{
	long fd, kmsg, n;

	sys3(NR_MKDIRAT, AT_FDCWD, (long)"/d/k", 0700);
	sys5(NR_MOUNT, (long)"debugfs", (long)"/d/k", (long)"debugfs", 0, 0);
	fd = sys4(NR_OPENAT, AT_FDCWD, (long)"/d/k/kmemleak", O_WRONLY, 0);
	if (fd < 0) {
		/* no kmemleak in this kernel: said, so the debug job fails (R4-8) */
		say("KDAL-CI: no kmemleak\n");
		return 0;
	}
	pause_s(6);
	/* two scans: kmemleak reports an object only when its contents did not
	 * change since the scan before (the first scan records them). A
	 * kmemleak that turned itself off refuses: say so, or the empty
	 * result would read as no leak */
	for (int i = 0; i < 2; i++) {
		say(sys3(NR_WRITE, fd, (long)"scan", 4) == 4 ?
			    "KDAL-CI: kmemleak scan ok\n" :
			    "KDAL-CI: kmemleak scan refused\n");
		pause_s(1);
	}
	sys3(NR_CLOSE, fd, 0, 0);
	fd = sys4(NR_OPENAT, AT_FDCWD, (long)"/d/k/kmemleak", O_RDONLY, 0);
	kmsg = sys4(NR_OPENAT, AT_FDCWD, (long)"/dev/kmsg", O_WRONLY, 0);
	if (fd < 0 || kmsg < 0 || !kmsg_all) {
		say("KDAL-CI: cannot read kmemleak\n");
		return 1;
	}
	for (n = 0; when[n]; n++)
		;
	report_tag(kmsg, "KDAL-LEAK| ", when, n);
	report_fd(kmsg, fd, "KDAL-LEAK| ", "KDAL-CI: kmemleak report truncated\n"); /* R4-8 */
	report_tag(kmsg, "KDAL-LEAK| ", "end", 3);
	sys3(NR_CLOSE, kmsg, 0, 0);
	sys3(NR_CLOSE, fd, 0, 0);
	return 1;
}

/* Unload the module, so its exit path runs under the same checks, with a
 * kmemleak scan before and after where the kernel has kmemleak. */
static void unload(void)
{
	int leaks = kmemleak_scan("scan-loaded");

	say(sys3(NR_DELETE_MODULE, (long)"kdal", O_NONBLOCK, 0) == 0 ?
		    "KDAL-CI: rmmod ok\n" :
		    "KDAL-CI: rmmod failed\n");
	if (leaks)
		(void)kmemleak_scan("scan-unloaded");
}

void _start(void)
{
	long fd, ret;

	/* The kernel opens /dev/console (in the initramfs) as fds 0 to 2. */
	kmsg_all = devkmsg_on();
	if (!kmsg_all)
		say("KDAL-CI: devkmsg ratelimited\n");
	fd = sys4(NR_OPENAT, AT_FDCWD, (long)"/kdal.ko", O_RDONLY, 0);
	if (fd < 0) {
		say("KDAL-CI: cannot open /kdal.ko\n");
	} else {
		ret = sys3(NR_FINIT_MODULE, fd, (long)"", 0);
		say(ret == 0 ? "KDAL-CI: insmod ok\n" : "KDAL-CI: insmod failed\n");
		if (ret == 0) {
			print_demand();
			print_devnode_mode();
			unload();
		}
	}
	/*
	 * write() returns once the bytes are queued in the console tty, and
	 * the kernel's power-off message is written synchronously, so it can
	 * overtake them: wait until the tty and the UART are empty (tcdrain(),
	 * which is TCSBRK with a non-zero argument: no break is sent). HAVEN's
	 * docs/methodology/stage2/20261114-console-drain.
	 */
	sys3(NR_IOCTL, 1, TCSBRK, 1);
	sys4(NR_REBOOT, REBOOT_MAGIC1, REBOOT_MAGIC2, REBOOT_POWER_OFF, 0);
	for (;;)
		;
}
