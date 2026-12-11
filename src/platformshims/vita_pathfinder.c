/* Sorted-frontier search over pinned, reference-free grid cells. The managed
 * bridge supplies field offsets; native code never accesses CLR object headers. */
#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define MAX_PENDING 65536

typedef struct {
    int tile_size, solid, cost, has_parent, parent_x, parent_y;
    int point_size, point_x, point_y;
} GridLayout;

typedef struct { int x, y; } Point;

static pthread_mutex_t queue_lock = PTHREAD_MUTEX_INITIALIZER;
static Point *pending;
static int capacity;

int vita_pathfinder_abi(void) { return 1; }

static int read_int(const unsigned char *cell, int offset)
{
    int value;
    memcpy(&value, cell + offset, sizeof(value));
    return value;
}

static void write_int(unsigned char *cell, int offset, int value)
{
    memcpy(cell + offset, &value, sizeof(value));
}

static int wrapped_add(int a, int b)
{
    uint32_t bits = (uint32_t) a + (uint32_t) b;
    int result;
    memcpy(&result, &bits, sizeof(result));
    return result;
}

static int wrapped_subtract(int a, int b)
{
    uint32_t bits = (uint32_t) a - (uint32_t) b;
    int result;
    memcpy(&result, &bits, sizeof(result));
    return result;
}

static unsigned char *cell_at(unsigned char *grid, const GridLayout *layout,
    int stride, Point point)
{
    return grid + ((size_t) point.x * stride + point.y) * layout->tile_size;
}

static int inside(Point point, int width, int height)
{
    return (unsigned) point.x < (unsigned) width && (unsigned) point.y < (unsigned) height;
}

static int grow(int needed)
{
    int next;
    Point *resized;
    if (needed <= capacity) return 1;
    if (needed > MAX_PENDING) return 0;
    next = capacity ? capacity * 2 : 64;
    if (next < needed) next = needed;
    resized = realloc(pending, (size_t) next * sizeof(*pending));
    if (!resized) return 0;
    pending = resized;
    capacity = next;
    return 1;
}

/* 1 = found, 0 = exhausted, -1 = let the original managed search retry.
 * The caller validates the CLR layout and resets cells before each search. */
int vita_pathfinder_search(void *cells, const void *steps, const GridLayout *layout,
    int stride, int width, int height, int from_x, int from_y, int to_x, int to_y,
    int fewer_turns)
{
    unsigned char *grid = cells;
    const unsigned char *directions = steps;
    Point moves[4], start = { from_x, from_y }, target = { to_x, to_y };
    int count = 0, result = -1, i;
    if (!grid || !directions || !layout || width <= 0 || width > 200 ||
        height <= 0 || height > 200 || stride < height || stride > 200 ||
        !inside(start, width, height) || !inside(target, width, height)) return -1;
    for (i = 0; i < 4; i++) {
        moves[i].x = read_int(directions + i * layout->point_size, layout->point_x);
        moves[i].y = read_int(directions + i * layout->point_size, layout->point_y);
    }
    pthread_mutex_lock(&queue_lock);
    if (!grow(1)) goto done;
    pending[count++] = start;
    write_int(cell_at(grid, layout, stride, start), layout->cost, 0);
    while (count) {
        Point current = pending[--count];
        unsigned char *current_cell = cell_at(grid, layout, stride, current);
        for (i = 0; i < 4; i++) {
            Point next = { wrapped_add(current.x, moves[i].x), wrapped_add(current.y, moves[i].y) };
            unsigned char *next_cell;
            int cost, step_cost = 1, proposed, low, high, at, j;
            if (!inside(next, width, height)) continue;
            next_cell = cell_at(grid, layout, stride, next);
            if (next_cell[layout->solid]) continue;
            for (j = 0; j < 4; j++) {
                Point adjacent = { wrapped_add(next.x, moves[j].x), wrapped_add(next.y, moves[j].y) };
                if (inside(adjacent, width, height) && cell_at(grid, layout, stride, adjacent)[layout->solid]) {
                    step_cost = 7;
                    break;
                }
            }
            if (fewer_turns && current_cell[layout->has_parent] &&
                next.x != read_int(current_cell, layout->parent_x) &&
                next.y != read_int(current_cell, layout->parent_y)) step_cost += 4;
            cost = read_int(current_cell, layout->cost);
            if (moves[i].y) step_cost += (int) ((float) cost * 0.5f);
            proposed = wrapped_add(cost, step_cost);
            if (read_int(next_cell, layout->cost) <= proposed) continue;
            write_int(next_cell, layout->cost, proposed);
            next_cell[layout->has_parent] = 1;
            write_int(next_cell, layout->parent_x, current.x);
            write_int(next_cell, layout->parent_y, current.y);

            /* Preserve the managed queue's midpoint, equal-cost choice and
             * duplicate entries. Replacing it with a heap changes tie ordering. */
            low = 0;
            high = count - 1;
            at = 0;
            while (low <= high) {
                int order;
                at = low + ((high - low) >> 1);
                order = wrapped_subtract(proposed,
                    read_int(cell_at(grid, layout, stride, pending[at]), layout->cost));
                if (!order) break;
                if (order < 0) low = at + 1;
                else high = at - 1;
            }
            if (low > high) at = low;
            if (!grow(count + 1)) goto done;
            memmove(pending + at + 1, pending + at, (size_t) (count - at) * sizeof(*pending));
            pending[at] = next;
            count++;
            if (next.x == target.x && next.y == target.y) {
                result = 1;
                goto done;
            }
        }
    }
    result = 0;
done:
    pthread_mutex_unlock(&queue_lock);
    return result;
}
