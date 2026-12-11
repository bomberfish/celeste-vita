#include "vita_sprite_vertices.h"

/* Keep the original operation order, including normalized origins and negative
 * source sizes. The native compiler can reuse corner expressions and register
 * values across all four vertices without the ARM JIT's struct/pointer overhead.
 * No fast-math: this also handles rotated text, flipped sprites and subpixels. */
void vita_sprite_vertices(CvSpriteVertex *v,
    float sx, float sy, float sw, float sh,
    float dx, float dy, float dw, float dh, uint32_t color,
    float ox, float oy, float rs, float rc, float depth, uint8_t effects)
{
    float x0 = -ox * dw, x1 = (1.0f - ox) * dw;
    float y0 = -oy * dh, y1 = (1.0f - oy) * dh;
    float u0 = (effects & 1 ? 1.0f : 0.0f) * sw + sx;
    float u1 = (effects & 1 ? 0.0f : 1.0f) * sw + sx;
    float v0 = (effects & 2 ? 1.0f : 0.0f) * sh + sy;
    float v1 = (effects & 2 ? 0.0f : 1.0f) * sh + sy;

    v[0].x = (-rs * y0) + (rc * x0) + dx;
    v[0].y = (rc * y0) + (rs * x0) + dy;
    v[1].x = (-rs * y0) + (rc * x1) + dx;
    v[1].y = (rc * y0) + (rs * x1) + dy;
    v[2].x = (-rs * y1) + (rc * x0) + dx;
    v[2].y = (rc * y1) + (rs * x0) + dy;
    v[3].x = (-rs * y1) + (rc * x1) + dx;
    v[3].y = (rc * y1) + (rs * x1) + dy;
    v[0].z = v[1].z = v[2].z = v[3].z = depth;
    v[0].color = v[1].color = v[2].color = v[3].color = color;
    v[0].u = v[2].u = u0; v[1].u = v[3].u = u1;
    v[0].v = v[1].v = v0; v[2].v = v[3].v = v1;
}
