/* Exercise native cell bounds, layout offsets and queue reuse under sanitizers.
 * Exact path equivalence is covered by the managed oracle using supplied IL. */
#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include "../vita_pathfinder.c"

typedef struct {
    unsigned char padding[3], solid;
    int cost;
    unsigned char has_parent, unused[7];
    Point parent;
} TestCell;

static unsigned random_state = 7231;

static unsigned next_random(void)
{
    random_state = random_state * 1664525u + 1013904223u;
    return random_state;
}

int main(void)
{
    GridLayout layout = {
        sizeof(TestCell), offsetof(TestCell, solid), offsetof(TestCell, cost),
        offsetof(TestCell, has_parent), offsetof(TestCell, parent.x),
        offsetof(TestCell, parent.y), sizeof(Point), offsetof(Point, x), offsetof(Point, y)
    };
    Point moves[] = { { 1, 0 }, { 0, 1 }, { -1, 0 }, { 0, -1 } };
    int trial;
    assert(vita_pathfinder_abi() == 1);
    for (trial = 0; trial < 240; trial++) {
        int width = 1 + next_random() % 200;
        int height = 1 + next_random() % 200;
        int stride = height + next_random() % (201 - height);
        size_t bytes = (size_t) width * stride * sizeof(TestCell);
        TestCell *cells = calloc(1, bytes);
        int x, y, found;
        assert(cells);
        for (x = 0; x < width; x++) {
            for (y = 0; y < stride; y++) {
                TestCell *cell = cells + x * stride + y;
                cell->cost = INT_MAX;
                cell->solid = next_random() % 7 == 0;
                memset(cell->padding, 0xa5, sizeof(cell->padding));
                memset(cell->unused, 0x5a, sizeof(cell->unused));
            }
        }
        cells[0].solid = cells[(width - 1) * stride + height - 1].solid = 0;
        found = vita_pathfinder_search(cells, moves, &layout, stride,
            width, height, 0, 0, width - 1, height - 1, trial & 1);
        assert(found >= 0 && found <= 1);
        for (x = 0; x < width; x++) {
            for (y = 0; y < stride; y++) {
                TestCell *cell = cells + x * stride + y;
                assert(cell->padding[0] == 0xa5 && cell->padding[2] == 0xa5);
                assert(cell->unused[0] == 0x5a && cell->unused[6] == 0x5a);
                if (y >= height) assert(cell->cost == INT_MAX && !cell->has_parent);
            }
        }
        assert(vita_pathfinder_search(cells, moves, &layout, stride,
            width, height, -1, 0, 0, 0, 0) == -1);
        free(cells);
    }
    puts("Native grid bounds, padded layouts and queue reuse passed (240 cases)");
    free(pending);
    return 0;
}
