// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Pau Aliagas <linuxnow@gmail.com>

/* The driver of a harness in the ordinary test run: every seed of its corpus once,
 * then <count> inputs made from the seeds by a generator with a fixed state, so each
 * run makes the same ones. No clang and no sanitizer. A property that does not hold
 * is the harness's abort(), and the input that broke it is left beside the program,
 * in <program>.input, for the same harness under `make fuzz`.
 *
 * Usage: <program> <corpus directory> <count> */
#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

enum { MOST_SEEDS = 256, LONGEST_SEED = 1 << 20, MOST_CHANGES = 6 };

static struct { uint8_t *p; size_t n; } seed[MOST_SEEDS];
static const int ends[] = { SIGABRT, SIGSEGV, SIGBUS, SIGFPE, SIGTERM };	/* SIGTERM: too long */
static const uint8_t *now;	/* the input that runs, and where it goes if it breaks a property */
static size_t now_n;
static char left[1024], said[1080];

static size_t below(size_t top)
{
	static uint64_t s = 0x9e3779b97f4a7c15u;

	s ^= s << 13;
	s ^= s >> 7;
	s ^= s << 17;
	return top ? (size_t)(s >> 16) % top : 0;
}

static void leave_input(int sig)
{
	int f = open(left, O_CREAT | O_TRUNC | O_WRONLY, 0644);
	ssize_t r = f < 0 ? -1 : write(f, now, now_n);

	if (r == (ssize_t)now_n)
		r = write(2, said, strlen(said));
	(void)r;
	signal(sig, SIG_DFL);
	raise(sig);
}

static void run(const uint8_t *p, size_t n)
{
	uint8_t *b = malloc(n ? n : 1);	/* exactly n, as libFuzzer hands its input */

	if (!b)
		exit(2);
	memcpy(b, p, n);
	now = b;
	now_n = n;
	LLVMFuzzerTestOneInput(b, n);
	free(b);
}

/* one change of one byte: a bit, a value, one up or down, an edge, gone, or one more */
static size_t change(uint8_t *w, size_t n)
{
	static const uint8_t edge[] = { 0, 1, 2, 7, 8, 16, 32, 40, 41, 0x7f, 0x80, 0xfe, 0xff };
	size_t at = below(4) || n < 64 ? below(n) : below(64);	/* a quarter in the head */

	switch (below(6)) {
	case 0: w[at] ^= (uint8_t)(1u << below(8)); return n;
	case 1: w[at] = (uint8_t)below(256); return n;
	case 2: w[at] = (uint8_t)(w[at] + (below(2) ? 1 : -1)); return n;
	case 3: w[at] = edge[below(sizeof edge)]; return n;
	case 4: memmove(w + at, w + at + 1, n - at - 1); return n - 1;
	default:
		memmove(w + at + 1, w + at, n - at);
		w[at] = (uint8_t)below(256);
		return n + 1;
	}
}

int main(int argc, char **argv)
{
	uint8_t *w = malloc(2 * LONGEST_SEED + MOST_CHANGES);
	struct dirent **e;
	int seeds = 0, names;
	long count;

	if (argc != 3 || !w || (count = atol(argv[2])) < 1) {
		fprintf(stderr, "usage: %s <corpus directory> <count>\n", argv[0]);
		return 2;
	}
	snprintf(left, sizeof left, "%s.input", argv[0]);
	snprintf(said, sizeof said, "the input that broke it is in %s\n", left);
	unlink(left);
	if ((names = scandir(argv[1], &e, NULL, alphasort)) < 0) {
		perror(argv[1]);
		return 2;
	}
	for (int i = 0; i < names; i++) {
		char path[1024];
		FILE *f;

		if (e[i]->d_name[0] == '.')
			continue;
		snprintf(path, sizeof path, "%s/%s", argv[1], e[i]->d_name);
		if (seeds == MOST_SEEDS || !(f = fopen(path, "rb")) ||
		    !(seed[seeds].p = malloc(LONGEST_SEED))) {
			fprintf(stderr, "%s: not a seed this driver can hold\n", path);
			return 2;
		}
		seed[seeds].n = fread(seed[seeds].p, 1, LONGEST_SEED, f);
		if (ferror(f) || fgetc(f) != EOF) {
			fprintf(stderr, "%s: cannot be read whole\n", path);
			return 2;
		}
		fclose(f);
		seeds++;
	}
	if (!seeds) {
		fprintf(stderr, "%s: no seed\n", argv[1]);
		return 2;
	}

	for (size_t i = 0; i < sizeof ends / sizeof *ends; i++)
		signal(ends[i], leave_input);
	for (int i = 0; i < seeds; i++)
		run(seed[i].p, seed[i].n);
	for (long c = 0; c < count; c++) {
		size_t s = below((size_t)seeds), n = seed[s].n;

		memcpy(w, seed[s].p, n);
		if (!below(8)) {	/* the head of one seed and the tail of another */
			size_t o = below((size_t)seeds), at = below(n + 1), from = below(seed[o].n + 1);

			memcpy(w + at, seed[o].p + from, seed[o].n - from);
			n = at + seed[o].n - from;
		}
		for (size_t m = 1 + below(MOST_CHANGES); m && n; m--)
			n = change(w, n);
		run(w, n);
	}
	printf("%s: %d seeds and %ld inputs made from them\n", argv[1], seeds, count);
	return 0;
}
