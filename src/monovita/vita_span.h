/* The live-span set of one Vita memblock, and the one operation on it.
 *
 * Split out of vita_mmap.c so it can be tested on the development machine. The
 * rest of that file cannot: it needs psp2 headers, a kernel mutex and a real
 * allocator. This part needs none of those -- it is integer interval algebra --
 * and it is the part that is easy to get wrong in a way no run would report.
 *
 * WHY THIS EXISTS AT ALL. A Vita memblock is allocated and freed as a unit; the
 * kernel has no partial free. Mono expects munmap to work on any sub-range, so
 * each tracked block carries the set of sub-ranges still considered mapped and
 * munmap subtracts from that set. The block goes back to the kernel when the set
 * becomes empty. That last part is the reason this is not merely bookkeeping:
 * SGen releases a major heap section in pieces, and only a set -- not a single
 * low/high window -- can represent the intermediate states, so only a set ever
 * reaches empty and returns the memory.
 *
 * INVARIANTS, maintained by span_remove and relied on by it:
 *   - spans are non-empty: lo < hi
 *   - spans are disjoint (they may abut; nothing here merges them)
 *   - spans are dense in live[0 .. n-1], in no particular order
 * Order is deliberately not maintained. Nothing needs it, and keeping it would
 * turn every removal into a shift.
 */

#ifndef VITA_SPAN_H
#define VITA_SPAN_H

#include <stdint.h>

/* Live sub-ranges tracked per block.
 *
 * Each unmap of the middle of a live span splits it in two, so this bounds how
 * finely one block can be taken apart. Eight is chosen from what the collector
 * actually does: the refusals measured were 64 KiB and 128 KiB cuts out of
 * blocks of about half a megabyte, so a handful per block, and SGen frees a
 * section's pieces in short order rather than accumulating holes indefinitely.
 * Raising it costs 8 bytes per span per range of fixed BSS and nothing else.
 *
 * Running out is not a correctness problem -- span_remove declines the split and
 * leaves the set alone rather than losing track of anything -- so the cap is a
 * memory/retention trade, not a limit on what the caller may ask for. */
#define VITA_MMAP_MAX_SPANS 8

/* Offsets into the block, not addresses: 32 bits is ample for a memblock and
 * halves the size of the table. */
typedef struct {
	uint32_t lo;              /* offset of first still-mapped byte         */
	uint32_t hi;              /* offset one past last still-mapped byte    */
} vita_span_t;

typedef struct {
	vita_span_t live[VITA_MMAP_MAX_SPANS];
	int         n;            /* 0 means nothing of the block is mapped    */
} vita_span_set_t;

/* Bytes still inside a live span. */
static inline uint32_t
vita_span_live_bytes (const vita_span_set_t *s)
{
	uint32_t total = 0;
	for (int i = 0; i < s->n; i++)
		total += s->live[i].hi - s->live[i].lo;
	return total;
}

/* The whole block, mapped. */
static inline void
vita_span_reset (vita_span_set_t *s, uint32_t size)
{
	s->n = 0;
	if (size > 0) {
		s->live[0].lo = 0;
		s->live[0].hi = size;
		s->n = 1;
	}
}

/* How many bytes in [lo,hi) are currently live? Read-only.
 *
 * Exists to answer one question at the munmap call site: did rounding the request
 * up to a page erase bytes the caller never asked to release? See vita_munmap. */
static inline uint32_t
vita_span_live_in (const vita_span_set_t *s, uint32_t lo, uint32_t hi)
{
	uint32_t total = 0;
	int i;

	if (hi <= lo)
		return 0;
	for (i = 0; i < s->n; i++) {
		uint32_t a = s->live[i].lo > lo ? s->live[i].lo : lo;
		uint32_t b = s->live[i].hi < hi ? s->live[i].hi : hi;
		if (b > a)
			total += b - a;
	}
	return total;
}

/* Subtract [lo, hi) from the set.
 *
 * Returns 0 if the set now excludes that range -- including when it already did,
 * which is what a double unmap looks like from here -- and -1 without touching
 * anything if the cut would have to split a span and every slot is taken.
 *
 * The request is one contiguous range and the spans are disjoint, so at most one
 * span can be split by it: the one that contains the cut with room left on both
 * sides. Every other overlapped span loses one of its ends or all of itself. That
 * bounds the extra space needed at a single slot and lets the only failure be
 * decided before anything is modified, so a refusal leaves the set exactly as it
 * was rather than half-applied.
 */
static inline int
vita_span_remove (vita_span_set_t *s, uint32_t lo, uint32_t hi)
{
	int i;

	if (hi <= lo)
		return 0;

	for (i = 0; i < s->n; i++) {
		if (lo > s->live[i].lo && hi < s->live[i].hi) {
			if (s->n >= VITA_MMAP_MAX_SPANS)
				return -1;
			/* [slo,lo) stays where it is, [hi,shi) becomes a new span. */
			s->live[s->n].lo = hi;
			s->live[s->n].hi = s->live[i].hi;
			s->n += 1;
			s->live[i].hi = lo;
			return 0;
		}
	}

	for (i = 0; i < s->n; ) {
		uint32_t slo = s->live[i].lo, shi = s->live[i].hi;

		if (hi <= slo || lo >= shi) {
			i++;                                  /* disjoint */
		} else if (lo <= slo && hi >= shi) {
			/* Wholly covered. Fill the gap from the end so the array stays
			 * dense, and re-examine this slot, which now holds a span that
			 * has not been considered yet. */
			s->live[i] = s->live[s->n - 1];
			s->n -= 1;
		} else if (lo <= slo) {
			s->live[i].lo = hi;                   /* trim the front */
			i++;
		} else {
			s->live[i].hi = lo;                   /* trim the back */
			i++;
		}
	}
	return 0;
}

#endif /* VITA_SPAN_H */
