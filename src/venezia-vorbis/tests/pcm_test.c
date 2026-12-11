#include "pcm_ivc2.h"
#include <stdio.h>

int main(void)
{
    int result = vv_pcm16_selftest();
    printf("PCM clipping, channel order and tails: %s\n", result ? "FAILED" : "PASSED");
    return result != 0;
}
