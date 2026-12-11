/* Compare the complete optimized transform with a separately built scalar copy. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void mdct_backward(int size, int *input, int *output);
void vv_mdct_reference(int size, int *input, int *output);
int vv_mdct32_selftest(void);

int main(void)
{
    if (vv_mdct32_selftest())
        return 1;
    int *reference = malloc(8192 * sizeof(int));
    int *candidate = malloc(8192 * sizeof(int));
    if (!reference || !candidate)
        return 1;
    uint32_t random = 0x193be741;
    for (int size = 64; size <= 8192; size *= 2) {
        for (unsigned trial = 0; trial < 64; ++trial) {
            for (int i = 0; i < size; ++i) {
                random ^= random << 13;
                random ^= random >> 17;
                random ^= random << 5;
                // Alternate arbitrary wrapping values and typical small input.
                reference[i] = trial & 1 ? (int) random : (int) random >> 12;
            }
            memcpy(candidate, reference, size * sizeof(int));
            vv_mdct_reference(size, reference, reference);
            mdct_backward(size, candidate, candidate);
            for (int i = 0; i < size; ++i) {
                if (reference[i] != candidate[i]) {
                    fprintf(stderr, "MDCT mismatch size=%d trial=%u sample=%d: %d != %d\n",
                            size, trial, i, candidate[i], reference[i]);
                    free(reference);
                    free(candidate);
                    return 1;
                }
            }
        }
    }
    free(reference);
    free(candidate);
    puts("MDCT32 full-transform comparison passed: sizes 64..8192, 512 trials");
    return 0;
}
