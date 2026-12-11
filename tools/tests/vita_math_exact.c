/* Bit-exact check of the Vita JIT's Floor/Ceiling/Round against libm and
 * Mono's original ves_icall_System_Math_Round. cc -O2 vita_math_exact.c -lm */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define VITA_TWO52 4503599627370496.0
static double vita_round_even_abs (double ax) { volatile double big = VITA_TWO52; return (ax + big) - big; }
static double vita_math_round (double x) { double ax = fabs (x); if (!(ax < VITA_TWO52)) return x; return copysign (vita_round_even_abs (ax), x); }
static double vita_math_floor (double x) { double ax = fabs (x), r; if (!(ax < VITA_TWO52)) return x; r = copysign (vita_round_even_abs (ax), x); if (r > x) r -= 1.0; return r; }
static double vita_math_ceiling (double x) { return -vita_math_floor (-x); }
static double mono_round (double x) {
	double floor_tmp;
	if (x == (double)(int64_t) x) return x;
	floor_tmp = floor (x + 0.5);
	if ((x == (floor (x) + 0.5)) && (fmod (floor_tmp, 2.0) != 0)) floor_tmp -= 1.0;
	return copysign (floor_tmp, x);
}
static uint64_t bits (double d) { uint64_t b; memcpy (&b, &d, 8); return b; }
static int same (double a, double b) { return bits (a) == bits (b) || (isnan (a) && isnan (b)); }
static long fails;
static void check (double x) {
	if (!same (vita_math_floor (x), floor (x))) { if (fails++ < 10) printf ("floor %a: %a vs %a\n", x, vita_math_floor (x), floor (x)); }
	if (!same (vita_math_ceiling (x), ceil (x))) { if (fails++ < 10) printf ("ceil %a: %a vs %a\n", x, vita_math_ceiling (x), ceil (x)); }
	/* Mono's (int64) cast is undefined beyond 2^63; compare only where defined. */
	if (fabs (x) < 9.2e18 || isnan (x)) if (!same (vita_math_round (x), mono_round (x))) { if (fails++ < 10) printf ("round %a: %a vs %a\n", x, vita_math_round (x), mono_round (x)); }
	if (!same (vita_math_round (x), nearbyint (x))) { if (fails++ < 10) printf ("rint %a: %a vs %a\n", x, vita_math_round (x), nearbyint (x)); }
}
int main (void) {
	long n = 0;
	double edge[] = { 0.0, -0.0, 0.5, -0.5, 1.5, -1.5, 2.5, -2.5, 0.49999999999999994, -0.49999999999999994,
		1e-300, -1e-300, 4.9e-324, -4.9e-324, VITA_TWO52, -VITA_TWO52, VITA_TWO52 - 0.5, -(VITA_TWO52 - 0.5),
		VITA_TWO52 / 2 + 0.5, 1e300, -1e300, INFINITY, -INFINITY, NAN, -NAN, 2147483647.5, -2147483648.5 };
	for (unsigned i = 0; i < sizeof edge / sizeof edge[0]; i++) { check (edge[i]); check (nextafter (edge[i], INFINITY)); check (nextafter (edge[i], -INFINITY)); n += 3; }
	srand (1);
	for (long i = 0; i < 20000000; i++) {
		uint64_t b = ((uint64_t) rand () << 42) ^ ((uint64_t) rand () << 21) ^ (uint64_t) rand ();
		double x; memcpy (&x, &b, 8); check (x);
		double y = ((double) rand () / RAND_MAX - 0.5) * pow (2.0, rand () % 60 - 8); check (y);
		double h = floor (y) + 0.5; check (h);
		n += 3;
	}
	printf ("%ld inputs, %ld mismatches\n", n, fails);
	return fails != 0;
}
