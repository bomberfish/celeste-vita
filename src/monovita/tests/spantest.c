/* Host test for the live-span set in src/monovita/vita_span.h.
 *
 * NOT built for the Vita and not linked into anything: this runs on the
 * development machine. vita_span.h is deliberately free of psp2 headers so it
 * can be compiled here, because it is the one part of the mmap layer that is
 * pure logic and the one part where a mistake is invisible at runtime. A wrong
 * interval subtraction does not crash: it silently forgets that some pages are
 * live, and the block gets handed back to the kernel while the collector is
 * still using it. That is a use-after-free reached through the GC, on a console,
 * with no debugger -- so it is worth proving here instead.
 *
 * Two kinds of check:
 *
 *   1. Named cases for the shapes that occur and the boundaries between them --
 *      prefix, suffix, interior, exact, abutting, disjoint, double removal, and
 *      running out of span slots.
 *
 *   2. An exhaustive comparison against a byte-map model, over every pair of
 *      removals in a small block, and then over random sequences. The model is
 *      the definition of correct: a byte is live if no removal covered it. The
 *      set under test must agree byte for byte, and must also keep its own
 *      invariants (non-empty, disjoint, dense). Exhaustive beats hand-picked
 *      cases here because the failure mode is an off-by-one in a comparison, and
 *      those hide in exactly the cases nobody thinks to write down.
 *
 * Build and run: src/monovita/tests/run-host-test.sh
 */

#include "../vita_span.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(cond, ...)                                                      \
	do {                                                                      \
		if (!(cond)) {                                                        \
			printf ("  FAIL %s:%d: ", __func__, __LINE__);                    \
			printf (__VA_ARGS__);                                             \
			printf ("\n");                                                    \
			failures += 1;                                                    \
		}                                                                     \
	} while (0)

/* ---- the model ---------------------------------------------------------- */

#define MODEL_MAX 64

typedef struct {
	unsigned char live[MODEL_MAX];   /* 1 = still mapped */
	uint32_t size;
} model_t;

static void
model_reset (model_t *m, uint32_t size)
{
	m->size = size;
	memset (m->live, 1, size);
}

static void
model_remove (model_t *m, uint32_t lo, uint32_t hi)
{
	if (hi > m->size)
		hi = m->size;
	for (uint32_t i = lo; i < hi; i++)
		m->live[i] = 0;
}

/* Does the set agree with the model, byte for byte, and hold its invariants? */
static int
agrees (const vita_span_set_t *s, const model_t *m, const char *what)
{
	unsigned char seen[MODEL_MAX];
	int ok = 1;

	memset (seen, 0, sizeof (seen));

	for (int i = 0; i < s->n; i++) {
		uint32_t lo = s->live[i].lo, hi = s->live[i].hi;

		if (lo >= hi) {
			printf ("  FAIL %s: span %d is empty [%u,%u)\n", what, i, lo, hi);
			return 0;
		}
		if (hi > m->size) {
			printf ("  FAIL %s: span %d [%u,%u) runs past the block (%u)\n",
			        what, i, lo, hi, m->size);
			return 0;
		}
		for (uint32_t b = lo; b < hi; b++) {
			if (seen[b]) {
				printf ("  FAIL %s: byte %u is in two spans\n", what, b);
				return 0;
			}
			seen[b] = 1;
		}
	}

	for (uint32_t b = 0; b < m->size; b++) {
		if (seen[b] != m->live[b]) {
			printf ("  FAIL %s: byte %u is %s in the set but %s in the model\n",
			        what, b, seen[b] ? "live" : "free",
			        m->live[b] ? "live" : "free");
			ok = 0;
			break;
		}
	}

	/* And the byte count the caller will act on must match too: vita_munmap
	 * charges the difference to its held-memory total, so a live_bytes that
	 * disagreed with the spans would corrupt the statistics rather than the
	 * memory. */
	uint32_t model_live = 0;
	for (uint32_t b = 0; b < m->size; b++)
		model_live += m->live[b];
	if (vita_span_live_bytes (s) != model_live) {
		printf ("  FAIL %s: live_bytes says %u, model says %u\n",
		        what, vita_span_live_bytes (s), model_live);
		ok = 0;
	}

	return ok;
}

/* ---- named cases -------------------------------------------------------- */

static void
test_named (void)
{
	vita_span_set_t s;

	/* The whole thing, which is how every block starts. */
	vita_span_reset (&s, 4096);
	CHECK (s.n == 1, "reset should give one span, got %d", s.n);
	CHECK (vita_span_live_bytes (&s) == 4096, "live=%u", vita_span_live_bytes (&s));

	/* Exact: the set empties, which is what tells vita_munmap to free. */
	CHECK (vita_span_remove (&s, 0, 4096) == 0, "exact removal refused");
	CHECK (s.n == 0, "exact removal should empty the set, n=%d", s.n);

	/* Prefix and suffix -- mono_valloc_aligned's over-allocate-and-trim. */
	vita_span_reset (&s, 4096);
	CHECK (vita_span_remove (&s, 0, 1024) == 0, "prefix refused");
	CHECK (s.n == 1 && s.live[0].lo == 1024 && s.live[0].hi == 4096,
	       "prefix left n=%d [%u,%u)", s.n, s.live[0].lo, s.live[0].hi);
	CHECK (vita_span_remove (&s, 3072, 4096) == 0, "suffix refused");
	CHECK (s.n == 1 && s.live[0].lo == 1024 && s.live[0].hi == 3072,
	       "suffix left n=%d [%u,%u)", s.n, s.live[0].lo, s.live[0].hi);

	/* Interior: the case that used to be refused outright. */
	vita_span_reset (&s, 4096);
	CHECK (vita_span_remove (&s, 1024, 2048) == 0, "interior refused");
	CHECK (s.n == 2, "interior should split into two, n=%d", s.n);
	CHECK (vita_span_live_bytes (&s) == 3072, "live=%u", vita_span_live_bytes (&s));

	/* Removing the two remaining pieces empties the set. This is the whole
	 * point: a block freed in pieces still gets returned. */
	CHECK (vita_span_remove (&s, 0, 1024) == 0, "piece 1 refused");
	CHECK (vita_span_remove (&s, 2048, 4096) == 0, "piece 2 refused");
	CHECK (s.n == 0, "piecewise removal should empty the set, n=%d", s.n);

	/* Same range twice: a double unmap is not an error and changes nothing. */
	vita_span_reset (&s, 4096);
	CHECK (vita_span_remove (&s, 1024, 2048) == 0, "first removal refused");
	uint32_t after_first = vita_span_live_bytes (&s);
	CHECK (vita_span_remove (&s, 1024, 2048) == 0, "repeat removal refused");
	CHECK (vita_span_live_bytes (&s) == after_first,
	       "repeat removal changed live from %u to %u",
	       after_first, vita_span_live_bytes (&s));

	/* Disjoint from everything live: also a no-op. */
	vita_span_reset (&s, 4096);
	CHECK (vita_span_remove (&s, 0, 1024) == 0, "prefix refused");
	CHECK (vita_span_remove (&s, 0, 512) == 0, "removal inside the hole refused");
	CHECK (vita_span_live_bytes (&s) == 3072, "live=%u", vita_span_live_bytes (&s));

	/* Abutting spans stay separate -- nothing here merges them -- but the byte
	 * accounting must still be right. */
	vita_span_reset (&s, 4096);
	CHECK (vita_span_remove (&s, 1024, 2048) == 0, "split refused");
	CHECK (vita_span_remove (&s, 1024, 2048) == 0, "no-op refused");
	CHECK (vita_span_live_bytes (&s) == 3072, "live=%u", vita_span_live_bytes (&s));

	/* An empty request is accepted and does nothing. */
	vita_span_reset (&s, 4096);
	CHECK (vita_span_remove (&s, 100, 100) == 0, "empty request refused");
	CHECK (vita_span_live_bytes (&s) == 4096, "empty request changed the set");

	/* Spanning several live spans at once: each loses an end or all of itself. */
	vita_span_reset (&s, 4096);
	CHECK (vita_span_remove (&s, 1000, 1100) == 0, "cut 1 refused");
	CHECK (vita_span_remove (&s, 2000, 2100) == 0, "cut 2 refused");
	CHECK (vita_span_remove (&s, 3000, 3100) == 0, "cut 3 refused");
	CHECK (s.n == 4, "three interior cuts should give four spans, n=%d", s.n);
	CHECK (vita_span_remove (&s, 1050, 3050) == 0, "wide cut refused");
	CHECK (vita_span_live_bytes (&s) == 1000 + (4096 - 3100),
	       "wide cut left live=%u", vita_span_live_bytes (&s));
}

/* Running out of slots must be refused cleanly, leaving the set untouched. */
static void
test_exhaustion (void)
{
	vita_span_set_t s, saved;
	int refusals = 0;

	vita_span_reset (&s, 4096);

	/* Each interior cut adds a span. Keep cutting until one is refused. */
	for (uint32_t i = 1; i < 40; i++) {
		uint32_t lo = i * 64, hi = lo + 16;
		saved = s;
		if (vita_span_remove (&s, lo, hi) != 0) {
			refusals += 1;
			CHECK (memcmp (&saved, &s, sizeof (s)) == 0,
			       "a refused removal modified the set");
			CHECK (s.n == VITA_MMAP_MAX_SPANS,
			       "refused with only %d spans in use", s.n);
		}
	}
	CHECK (refusals > 0, "expected at least one refusal, got none");

	/* A full set must still accept cuts that do not need a new slot, so the
	 * block can still be released. */
	CHECK (vita_span_remove (&s, 0, 4096) == 0,
	       "a full set refused a removal that needs no split");
	CHECK (s.n == 0, "removing everything should empty the set, n=%d", s.n);
}

/* ---- exhaustive and random against the model ---------------------------- */

static void
test_exhaustive_pairs (void)
{
	const uint32_t size = 12;
	int checked = 0;

	for (uint32_t a_lo = 0; a_lo <= size; a_lo++)
	for (uint32_t a_hi = a_lo; a_hi <= size; a_hi++)
	for (uint32_t b_lo = 0; b_lo <= size; b_lo++)
	for (uint32_t b_hi = b_lo; b_hi <= size; b_hi++) {
		vita_span_set_t s;
		model_t m;

		vita_span_reset (&s, size);
		model_reset (&m, size);

		if (vita_span_remove (&s, a_lo, a_hi) == 0)
			model_remove (&m, a_lo, a_hi);
		if (vita_span_remove (&s, b_lo, b_hi) == 0)
			model_remove (&m, b_lo, b_hi);

		if (!agrees (&s, &m, "pairs")) {
			printf ("    (removals were [%u,%u) then [%u,%u))\n",
			        a_lo, a_hi, b_lo, b_hi);
			failures += 1;
			return;               /* one report is enough to debug from */
		}
		checked += 1;
	}
	printf ("  %d removal pairs agree with the model\n", checked);
}

static void
test_random (void)
{
	const uint32_t size = 48;
	unsigned seed = 12345;         /* fixed: a failing run must be repeatable */
	int runs = 20000;

	for (int run = 0; run < runs; run++) {
		vita_span_set_t s;
		model_t m;

		vita_span_reset (&s, size);
		model_reset (&m, size);

		for (int step = 0; step < 12; step++) {
			seed = seed * 1103515245u + 12345u;
			uint32_t lo = (seed >> 16) % (size + 1);
			seed = seed * 1103515245u + 12345u;
			uint32_t hi = (seed >> 16) % (size + 1);
			if (hi < lo) { uint32_t t = lo; lo = hi; hi = t; }

			/* A refusal means the set did not change, so the model must not
			 * change either -- that equivalence is part of what is under test. */
			if (vita_span_remove (&s, lo, hi) == 0)
				model_remove (&m, lo, hi);

			if (!agrees (&s, &m, "random")) {
				printf ("    (run %d, step %d, removal [%u,%u))\n",
				        run, step, lo, hi);
				failures += 1;
				return;
			}
		}
	}
	printf ("  %d random removal sequences agree with the model\n", runs);
}

int
main (void)
{
	printf ("vita_span host test\n");
	test_named ();
	test_exhaustion ();
	test_exhaustive_pairs ();
	test_random ();

	if (failures != 0) {
		printf ("FAILED: %d check(s)\n", failures);
		return 1;
	}
	printf ("all checks passed\n");
	return 0;
}
