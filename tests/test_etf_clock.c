// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Pau Aliagas <linuxnow@gmail.com>

/* slot_wait() -- the frames keep their cadence when the system clock is set.
 *
 * With --etf a frame carries a launch time in CLOCK_TAI, which follows every set of the
 * system clock, and the deadlines are counted in CLOCK_MONOTONIC, which does not. A router
 * without a battery clock starts with a wrong time and is set forward once its network is
 * up. This file includes tools/reac_repacer.c with main renamed, as test_inject.c does, and
 * replaces the clocks; the queue follows net/sched/sch_etf.c: a frame is refused when its
 * launch time has passed, when it has none, or when it is earlier than the last one
 * released; a socket with PACKET_QDISC_BYPASS goes past it.
 *
 * Arms: A no set. B forward, C back, D back twice, E forward by less than a lead, F slewed,
 * G without --etf, H a reading of the clocks that was interrupted. */

#define _GNU_SOURCE
#include <errno.h>
#include <linux/if_packet.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>

static int fake_gettime(clockid_t c, struct timespec *t);
static int fake_nanosleep(clockid_t c, int flags, const struct timespec *d, struct timespec *r);
static int fake_setsockopt(int fd, int level, int opt, const void *v, socklen_t n);

#define clock_gettime fake_gettime
#define clock_nanosleep fake_nanosleep
#define setsockopt fake_setsockopt
#define main repacer_main
#include "../tools/reac_repacer.c"
#undef main

static int fails;
static const char *arm;
#define CHK(cond, ...) do { \
	if (!(cond)) { fails++; fprintf(stderr, "FAIL [%s] %s:%d: %s: ", arm, __FILE__, __LINE__, #cond); \
	               fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } \
} while (0)

#define MS     1000000LL
#define SEC    1000000000LL
#define PERIOD 250000LL                          /* 4000 frames a second */
#define PORTS  2

static struct {
	long long now, tai;                      /* CLOCK_MONOTONIC, and CLOCK_TAI minus it */
	long long late;                          /* one reading of CLOCK_TAI takes this long */
	int past[PORTS];                         /* the sockets' PACKET_QDISC_BYPASS */
	long long q[256], released;              /* the queue of port 0, in CLOCK_TAI */
	int qn;
	long long wire, gap_max, gap_min;
	int frames, refused, direct;
	int untimely;                            /* past the queue, and not at the deadline */
} M;

static void advance(long long to);

static int fake_gettime(clockid_t c, struct timespec *t)
{
	long long v = c == CLOCK_TAI ? M.now + M.tai : M.now;
	t->tv_sec = v / SEC;
	t->tv_nsec = v % SEC;
	if (c == CLOCK_TAI && M.late) {
		long long late = M.late;
		M.late = 0;
		advance(M.now + late);
	}
	return 0;
}

static void wire(long long t)
{
	if (M.frames++ && t > SEC / 2) {
		if (t - M.wire > M.gap_max) M.gap_max = t - M.wire;
		if (t - M.wire < M.gap_min) M.gap_min = t - M.wire;
	}
	M.wire = t;
}

/* What is due leaves, in the order of its launch time. */
static void queue_run(long long to)
{
	while (M.qn && M.q[0] - M.tai <= to) {
		long long at = M.q[0] - M.tai;
		if (at < M.now) {
			M.refused++;                     /* it expired in the queue */
		} else {
			M.released = M.q[0];
			wire(at);
		}
		memmove(M.q, M.q + 1, (size_t)--M.qn * sizeof M.q[0]);
	}
}

static void advance(long long to)
{
	if (to <= M.now) return;
	queue_run(to);
	M.now = to;
}

static int fake_nanosleep(clockid_t c, int flags, const struct timespec *d, struct timespec *r)
{
	(void)c; (void)flags; (void)r;
	advance(d->tv_sec * SEC + d->tv_nsec);
	return 0;
}

static int fake_setsockopt(int fd, int level, int opt, const void *v, socklen_t n)
{
	(void)n;
	if (level == SOL_PACKET && opt == PACKET_QDISC_BYPASS && fd >= 100 && fd < 100 + PORTS)
		M.past[fd - 100] = *(const int *)v;
	return 0;
}

/* One frame on port 0, as tx() hands it down. */
static void emit(long long txtime, long long deadline)
{
	if (M.past[0] != M.past[1])
		CHK(0, "one port goes past its queue and the other does not");
	if (!g_etf || M.past[0]) {
		M.direct++;
		M.untimely += M.now < deadline || M.now > deadline + 20000;
		wire(M.now);
	} else if (!txtime || txtime < M.now + M.tai || txtime < M.released || M.qn == 256) {
		M.refused++;
	} else {
		int i = M.qn++;
		for (; i && M.q[i - 1] > txtime; i--) M.q[i] = M.q[i - 1];
		M.q[i] = txtime;
	}
}

struct set { long long at, by; };                /* the system clock is set `by` this */

static void run(const char *name, int etf, const struct set *set, int n, long long length)
{
	static struct stream st[PORTS];
	arm = name;
	memset(&M, 0, sizeof M);
	M.now = MS;
	M.tai = 1700000000 * SEC;
	M.gap_min = SEC;
	for (int i = 0; i < PORTS; i++) st[i].OUT.fd = 100 + i;
	g_etf = etf;
	slot_clock_start();
	int k = 0;
	for (long long deadline = M.now + PERIOD; deadline < length; deadline += PERIOD) {
		for (; k < n && set[k].at <= M.now; k++) M.tai += set[k].by;
		long long t = slot_wait(deadline, st, PORTS);
		advance(M.now + 10000);              /* the work of one slot */
		emit(t, deadline);
	}
	queue_run(length + SEC);
	printf("  %-28s %5d frames, gap %7lld..%-10lld ns, %d refused, %d past the queue\n", name,
	       M.frames, M.gap_min, M.gap_max, M.refused, M.direct);
}

#define LEAD_SLOTS ((int)(g_etf_lead_ns / PERIOD))

int main(void)
{
	printf("test_etf_clock: the cadence on the wire when the system clock is set\n");
	run("A no set", 1, NULL, 0, 6 * SEC);
	CHK(M.frames > 23990 && M.gap_max == PERIOD && M.gap_min == PERIOD && !M.refused && !M.direct,
	    "every frame has its launch time");

	const int all = M.frames;
	{
		static const struct set s[] = { { 1 * SEC, 40000000 * SEC } };
		run("B forward, over a year", 1, s, 1, 6 * SEC);
		CHK(M.refused <= LEAD_SLOTS + 2 && M.frames >= all - LEAD_SLOTS - 2,
		    "%d refused, %d frames: only what was queued is lost", M.refused, M.frames);
		CHK(M.gap_max <= g_etf_lead_ns + 2 * PERIOD, "the longest gap is %lld ns", M.gap_max);
		CHK(M.direct == 0, "%d past the queue", M.direct);
	}
	{
		/* What is queued leaves when the clock has caught up, 3 s later. */
		static const struct set s[] = { { 1 * SEC, -3 * SEC } };
		run("C back 3 s", 1, s, 1, 6 * SEC);
		CHK(M.gap_max <= g_etf_lead_ns + 2 * PERIOD, "the longest gap is %lld ns", M.gap_max);
		CHK(M.refused <= 1 && M.frames >= all - 1, "%d refused, %d frames", M.refused, M.frames);
		CHK(M.direct > 11990 && M.direct < 12030, "%d past the queue: for 3 s", M.direct);
		CHK(M.untimely == 0, "%d of them not at their deadline", M.untimely);
		CHK(!M.past[0], "launch times are used again");
	}
	{
		static const struct set s[] = { { 1 * SEC, -2 * SEC }, { 2 * SEC, -1 * SEC } };
		run("D back 2 s, then 1 s", 1, s, 2, 6 * SEC);
		CHK(M.gap_max <= g_etf_lead_ns + 2 * PERIOD, "the longest gap is %lld ns", M.gap_max);
		CHK(M.direct > 11990 && M.direct < 12030, "%d past the queue: for 3 s", M.direct);
		CHK(!M.past[0], "launch times are used again");
	}
	{
		static const struct set s[] = { { 1 * SEC, 1 * MS } };
		run("E forward 1 ms", 1, s, 1, 6 * SEC);
		CHK(M.gap_max <= 2 * MS && M.refused <= 5, "gap %lld ns, %d refused", M.gap_max, M.refused);
	}
	{
		/* A slew moves both clocks: the readings differ by nothing but their noise. */
		static const struct set s[] = { { 1 * SEC, 900 }, { 2 * SEC, -1500 }, { 3 * SEC, 700 } };
		run("F the noise of a reading", 1, s, 3, 6 * SEC);
		CHK(M.gap_max < PERIOD + 2000 && M.gap_min > PERIOD - 2000 && !M.refused && !M.direct,
		    "%lld..%lld ns: it is not taken for a set", M.gap_min, M.gap_max);
		CHK(g_tai_off == 1700000000 * SEC, "and the launch times do not follow it");
	}
	{
		static const struct set s[] = { { 1 * SEC, -3 * SEC } };
		run("G without --etf", 0, s, 1, 6 * SEC);
		CHK(M.frames > 23990 && M.gap_max == PERIOD && M.direct == M.frames, "no launch times");
	}
	{
		arm = "H an interrupted reading";
		long long before = g_tai_off;
		static struct stream st[PORTS] = { { .OUT = { .fd = 100 } }, { .OUT = { .fd = 101 } } };
		g_etf = 1;
		M.late = 3 * MS;
		(void)slot_wait(M.now + PERIOD, st, PORTS);
		CHK(g_tai_off == before, "it moved the launch times by %lld ns", g_tai_off - before);
	}
	if (fails) {
		printf("test_etf_clock: %d FAILED\n", fails);
		return 1;
	}
	printf("OK: the wire keeps its cadence through every set of the system clock\n");
	return 0;
}
