#ifndef VITA_SPRITE_VERTICES_H
#define VITA_SPRITE_VERTICES_H
#include <stdint.h>

typedef struct { float x, y, z; uint32_t color; float u, v; } CvSpriteVertex;

/* No managed object access or allocations. The caller owns the pinned output. */
void vita_sprite_vertices(CvSpriteVertex *vertices,
    float sx, float sy, float sw, float sh,
    float dx, float dy, float dw, float dh, uint32_t color,
    float ox, float oy, float rs, float rc, float depth, uint8_t effects);
#endif
