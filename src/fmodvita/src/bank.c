/* bank.c -- see bank.h and docs/fmod-abi.md 6.1/6.2/6.4 */

#include <stdlib.h>
#include <string.h>

#include "bank.h"
#include "fmodvita_internal.h"

/* ------------------------------------------------------------------------- */

static unsigned int rd32(const unsigned char *p)
{
    return (unsigned int)p[0] | ((unsigned int)p[1] << 8) |
           ((unsigned int)p[2] << 16) | ((unsigned int)p[3] << 24);
}
static int fold(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }

/* ========================================================================= */
/* STDT: the string table                                                    */
/*                                                                           */
/* u32 unknown; u32 unknown;                                                 */
/* node[nrec] { u32 w0 = fragOffset:24 | tolower(firstChar):8                 */
/*              u32 w1 = (childCount ? firstChild : stringIndex):24           */
/*                       | childCount:8 }                                     */
/* u32 pad; FMOD_GUID guid[nstr]; u16 pad; char blob[];                       */
/*                                                                           */
/* nrec/nstr are derived by traversal and the blob base is then confirmed by  */
/* validating every fragment offset, so no magic offsets are trusted.         */
/* ========================================================================= */

#define STDT_NOFRAG 0xFFFFFFu
#define STDT_HDR    8u

typedef struct { unsigned int frag, ch, val, nchild; } StdtNode;

static void stdt_node(const unsigned char *rec, unsigned int i, StdtNode *n)
{
    unsigned int w0 = rd32(rec + i * 8), w1 = rd32(rec + i * 8 + 4);
    n->frag   = w0 & 0xFFFFFFu;
    n->ch     = w0 >> 24;
    n->val    = w1 & 0xFFFFFFu;
    n->nchild = w1 >> 24;
}

/* Bounded DFS over the trie.  Returns 0 on a malformed table. */
static int stdt_bounds(const unsigned char *rec, unsigned int recMax,
                       unsigned int *nrec, unsigned int *nstr)
{
    /* Explicit stack: the trie is shallow (path depth) but we must not trust it. */
    unsigned int *stack;
    unsigned int sp = 0, cap = 1024, maxRec = 0, maxStr = 0, guard = 0;

    stack = (unsigned int *)malloc(cap * sizeof(unsigned int));
    if (!stack) return 0;
    stack[sp++] = 0;
    while (sp) {
        StdtNode n;
        unsigned int i = stack[--sp], k;
        if (i >= recMax) { free(stack); return 0; }
        if (++guard > 4u * recMax + 64u) { free(stack); return 0; } /* cycle */
        if (i > maxRec) maxRec = i;
        stdt_node(rec, i, &n);
        if (n.nchild == 0) {
            if (n.val > maxStr) maxStr = n.val;
            continue;
        }
        if (n.val + n.nchild > recMax) { free(stack); return 0; }
        if (sp + n.nchild > cap) {
            unsigned int ncap = cap * 2 + n.nchild;
            unsigned int *ns = (unsigned int *)realloc(stack, ncap * sizeof(unsigned int));
            if (!ns) { free(stack); return 0; }
            stack = ns; cap = ncap;
        }
        for (k = 0; k < n.nchild; k++) stack[sp++] = n.val + k;
    }
    free(stack);
    *nrec = maxRec + 1;
    *nstr = maxStr + 1;
    return 1;
}

static int stdt_validate_blob(const unsigned char *rec, unsigned int nrec,
                              const unsigned char *stdt, unsigned int size,
                              unsigned int blobBase)
{
    unsigned int i;
    if (blobBase >= size) return 0;
    for (i = 0; i < nrec; i++) {
        StdtNode n;
        unsigned int a;
        stdt_node(rec, i, &n);
        if (n.frag == STDT_NOFRAG) continue;
        a = blobBase + n.frag;
        if (a >= size) return 0;
        if (n.frag != 0 && stdt[a - 1] != 0) return 0;
        if (n.ch != 0 && (unsigned int)fold(stdt[a]) != n.ch) return 0;
    }
    return 1;
}

FMOD_RESULT fv_strings_parse(const unsigned char *stdt, unsigned int size,
                             FV_StringTable *out)
{
    const unsigned char *rec;
    unsigned int nrec = 0, nstr = 0, guidBase, blobBase = 0, k;
    unsigned int *stackNode, *stackLen, sp = 0, cap;
    char *cursor;
    unsigned int blobLimit;

    memset(out, 0, sizeof(*out));
    if (size < STDT_HDR + 8u) return FMOD_ERR_FILE_BAD;
    rec = stdt + STDT_HDR;

    if (!stdt_bounds(rec, (size - STDT_HDR) / 8u, &nrec, &nstr))
        return FMOD_ERR_FILE_BAD;

    /* The 4 bytes after the node array and the 2 bytes after the GUID array are
     * padding in every bank observed; probe a small window instead of hardcoding
     * it, and require the fragment validation to agree. */
    guidBase = STDT_HDR + nrec * 8u + 4u;
    if ((unsigned long long)guidBase + (unsigned long long)nstr * 16ull > size)
        return FMOD_ERR_FILE_BAD;
    for (k = 0; k <= 8; k++) {
        unsigned int cand = guidBase + nstr * 16u + k;
        if (stdt_validate_blob(rec, nrec, stdt, size, cand)) { blobBase = cand; break; }
    }
    if (blobBase == 0) {
        FV_LOG("strings: STDT fragment validation failed (nrec=%u nstr=%u) -- "
               "refusing to guess at the layout", nrec, nstr);
        return FMOD_ERR_FILE_BAD;
    }
    blobLimit = size;

    out->count = nstr;
    out->guids = (FMOD_GUID *)calloc(nstr, sizeof(FMOD_GUID));
    out->paths = (char **)calloc(nstr, sizeof(char *));
    /* Worst case a path is the sum of its fragments; the blob bounds it. */
    out->pathBlob = (char *)malloc((size_t)(blobLimit - blobBase) + (size_t)nstr * 256u + 1u);
    if (!out->guids || !out->paths || !out->pathBlob) {
        fv_strings_free(out);
        return FMOD_ERR_MEMORY;
    }
    for (k = 0; k < nstr; k++) {
        const unsigned char *g = stdt + guidBase + k * 16u;
        out->guids[k].Data1 = rd32(g);
        out->guids[k].Data2 = (unsigned short)(g[4] | (g[5] << 8));
        out->guids[k].Data3 = (unsigned short)(g[6] | (g[7] << 8));
        memcpy(out->guids[k].Data4, g + 8, 8);
    }

    /* Iterative pre-order walk, carrying the prefix length in a parallel stack. */
    cap = nrec + 16u;
    stackNode = (unsigned int *)malloc(cap * sizeof(unsigned int));
    stackLen  = (unsigned int *)malloc(cap * sizeof(unsigned int));
    if (!stackNode || !stackLen) {
        free(stackNode); free(stackLen); fv_strings_free(out);
        return FMOD_ERR_MEMORY;
    }
    cursor = out->pathBlob;
    {
        /* One scratch buffer holds the current path prefix. */
        char *prefix = (char *)malloc(4096);
        if (!prefix) {
            free(stackNode); free(stackLen); fv_strings_free(out);
            return FMOD_ERR_MEMORY;
        }
        stackNode[sp] = 0; stackLen[sp] = 0; sp++;
        while (sp) {
            StdtNode n;
            unsigned int i, plen, flen = 0, j;
            sp--;
            i = stackNode[sp]; plen = stackLen[sp];
            stdt_node(rec, i, &n);
            if (n.frag != STDT_NOFRAG) {
                const char *frag = (const char *)stdt + blobBase + n.frag;
                while (blobBase + n.frag + flen < blobLimit && frag[flen]) flen++;
                if (plen + flen >= 4095u) { flen = 0; } /* pathological: drop the tail */
                memcpy(prefix + plen, frag, flen);
            }
            plen += flen;
            prefix[plen] = 0;
            if (n.nchild == 0) {
                if (n.val < nstr && out->paths[n.val] == NULL) {
                    memcpy(cursor, prefix, plen + 1u);
                    out->paths[n.val] = cursor;
                    cursor += plen + 1u;
                }
                continue;
            }
            for (j = n.nchild; j > 0; j--) {
                stackNode[sp] = n.val + (j - 1u);
                stackLen[sp] = plen;
                sp++;
            }
        }
        free(prefix);
    }
    free(stackNode);
    free(stackLen);

    for (k = 0; k < nstr; k++) if (!out->paths[k]) out->paths[k] = (char *)"";
    FV_LOG("strings: %u paths (%u trie nodes)", nstr, nrec);
    return FMOD_OK;
}

void fv_strings_free(FV_StringTable *t)
{
    if (!t) return;
    free(t->guids);
    free(t->paths);
    free(t->pathBlob);
    memset(t, 0, sizeof(*t));
}

int fv_strings_find_path(const FV_StringTable *t, const char *path)
{
    unsigned int i;
    if (!t || !path) return -1;
    for (i = 0; i < t->count; i++)
        if (fv_stricmp(t->paths[i], path) == 0) return (int)i;
    return -1;
}

int fv_strings_find_guid(const FV_StringTable *t, const FMOD_GUID *g)
{
    unsigned int i;
    if (!t || !g) return -1;
    for (i = 0; i < t->count; i++)
        if (memcmp(&t->guids[i], g, sizeof(FMOD_GUID)) == 0) return (int)i;
    return -1;
}

/* ========================================================================= */
/* RIFF / FEV walking                                                        */
/* ========================================================================= */

/* `encOff`/`encLen` describe the payload of the LIST that immediately encloses
 * the chunk being reported, both relative to `base`.  Object collection needs it
 * because an object's references live in its siblings, not in its own body. */
typedef void (*ChunkFn)(void *ud, const char *id, const char *form,
                        const unsigned char *body, unsigned int len,
                        unsigned int absOff, int depth,
                        unsigned int encOff, unsigned int encLen);

static void walk(void *ud, ChunkFn fn, const unsigned char *base,
                 unsigned int off, unsigned int end, unsigned int absBase, int depth,
                 unsigned int encOff, unsigned int encLen)
{
    if (depth > 8) return;                       /* FEV nests 3 deep; bound it */
    while (off + 8u <= end) {
        char id[5];
        unsigned int sz, body;
        memcpy(id, base + off, 4); id[4] = 0;
        sz = rd32(base + off + 4);
        body = off + 8u;
        if (sz > end - body) return;              /* truncated */
        if (memcmp(id, "RIFF", 4) == 0 || memcmp(id, "LIST", 4) == 0) {
            char form[5];
            if (sz < 4u) return;
            memcpy(form, base + body, 4); form[4] = 0;
            fn(ud, id, form, base + body + 4u, sz - 4u, absBase + body + 4u, depth,
               encOff, encLen);
            walk(ud, fn, base, body + 4u, body + sz, absBase, depth + 1,
                 body + 4u, sz - 4u);
        } else {
            fn(ud, id, NULL, base + body, sz, absBase + body, depth, encOff, encLen);
        }
        off = body + sz + (sz & 1u);
    }
}

/* ========================================================================= */
/* object collection + GUID reference graph                                  */
/* ========================================================================= */

/* Chunks whose first 16 bytes are the object's own GUID.  Anything not listed
 * is skipped so that fixed tables (INST, PLST, CTRO, ...) cannot be mistaken for
 * objects and poison the GUID index. */
static int obj_kind(const char *id, unsigned char *kind)
{
    static const struct { const char *id; unsigned char k; } t[] = {
        { "EVTB", FV_OBJ_EVENT },  { "SNAB", FV_OBJ_SNAPSHOT },
        { "WAV ", FV_OBJ_WAVE },
        { "IBSB", FV_OBJ_BUS },    { "GBSB", FV_OBJ_BUS },
        { "MBSB", FV_OBJ_BUS },
        /* VCA control group.  LIST VCAS { LCNT, LIST VCA { VCAB } x N }; the
         * body carries the vca:/ path GUID at +0 followed by the GUIDs of the
         * buses it controls, so the whole mixer-control mapping is decodable.
         * Kept a distinct kind rather than FV_OBJ_BUS so it cannot win an
         * event's output-bus race in resolve_event(). */
        { "VCAB", FV_OBJ_VCA },
        { "TLNB", FV_OBJ_OTHER },  { "MODB", FV_OBJ_OTHER },
        { "WAIB", FV_OBJ_OTHER },  { "MUIB", FV_OBJ_OTHER },
        { "EVIB", FV_OBJ_OTHER },  { "PRIB", FV_OBJ_OTHER },
        { "TRNB", FV_OBJ_OTHER },  { "PMLB", FV_OBJ_OTHER },
        { "PRMB", FV_OBJ_OTHER },  { "BEFB", FV_OBJ_OTHER },
        { "SNDB", FV_OBJ_OTHER },  { "MPGB", FV_OBJ_OTHER },
        /* Scatterer instrument: LIST SPIT { SPIB, PLST, INST }, i.e. the same
         * shape as a multi-instrument, so it owns waves through its PLST. */
        { "SPIB", FV_OBJ_OTHER },
        /* Return bus.  Deliberately OTHER, not BUS: a return is an effect
         * return, not one of the bus:/ paths in the string table, and admitting
         * it as a bus candidate would let it win the output-bus race. */
        { "RBSB", FV_OBJ_OTHER },
        /* Send effect.  Traversable so a track's chain is not cut in half. */
        { "SEFB", FV_OBJ_OTHER },
    };
    unsigned int i;
    for (i = 0; i < sizeof(t) / sizeof(t[0]); i++)
        if (memcmp(id, t[i].id, 4) == 0) { *kind = t[i].k; return 1; }
    return 0;
}

typedef struct {
    FV_Bank     *b;
    unsigned int cap;
    unsigned int fsbOff, fsbLen;
} Collect;

static void collect_fn(void *ud, const char *id, const char *form,
                       const unsigned char *body, unsigned int len,
                       unsigned int absOff, int depth,
                       unsigned int encOff, unsigned int encLen)
{
    Collect *c = (Collect *)ud;
    unsigned char kind;
    (void)form; (void)absOff;

    if (memcmp(id, "BNKI", 4) == 0) {
        /* bank GUID (16), 3 x u32, u32 count */
        if (len >= 16u && !c->b->haveGuid) {
            c->b->guid.Data1 = rd32(body);
            c->b->guid.Data2 = (unsigned short)(body[4] | (body[5] << 8));
            c->b->guid.Data3 = (unsigned short)(body[6] | (body[7] << 8));
            memcpy(c->b->guid.Data4, body + 8, 8);
            c->b->haveGuid = 1;
        }
        return;
    }
    if (memcmp(id, "SNDH", 4) == 0) {
        /* u16, u16, u32 absolute FSB5 file offset, u32 FSB5 size */
        if (len >= 12u) { c->fsbOff = rd32(body + 4); c->fsbLen = rd32(body + 8); }
        return;
    }
    if (len < 16u) return;
    if (!obj_kind(id, &kind)) return;

    if (c->b->objectCount == c->cap) {
        unsigned int ncap = c->cap ? c->cap * 2u : 256u;
        FV_Object *n = (FV_Object *)realloc(c->b->objects, ncap * sizeof(FV_Object));
        if (!n) return;                 /* out of memory: stop growing, keep what we have */
        c->b->objects = n;
        c->cap = ncap;
    }
    {
        FV_Object *o = &c->b->objects[c->b->objectCount++];
        memset(o, 0, sizeof(*o));
        o->guid.Data1 = rd32(body);
        o->guid.Data2 = (unsigned short)(body[4] | (body[5] << 8));
        o->guid.Data3 = (unsigned short)(body[6] | (body[7] << 8));
        memcpy(o->guid.Data4, body + 8, 8);
        o->bodyOff = (unsigned int)(body - c->b->meta);
        o->bodyLen = len;
        /* Provisionally the enclosing LIST; restrict_scan_ranges() demotes any
         * object that shares its LIST with another one.
         *
         * depth > 0 is required: at depth 0 the "enclosing LIST" is the whole
         * PROJ payload (2 MB in sfx.bank), so a top-level object would scan the
         * entire bank and link to everything in it.  No recognised object kind
         * appears at top level in any of the six banks -- ROOT holds only BNKI,
         * SNDH, STDT, STBL, HASH, DEL, MUTE, REFI and the LIST wrappers -- but
         * this must not depend on that. */
        if (depth > 0 && encLen >= len && encOff <= o->bodyOff &&
            encOff + encLen >= o->bodyOff + len) {
            o->scanOff = encOff;
            o->scanLen = encLen;
        } else {
            o->scanOff = o->bodyOff;
            o->scanLen = len;
        }
        o->kind = kind;
        /* WAV : GUID(16), u32, u16, u32 subsoundIndex, u32 */
        if (kind == FV_OBJ_WAVE && len >= 26u) o->subsound = rd32(body + 22);
    }
}

/* --- GUID -> object index hash ------------------------------------------- */

typedef struct { unsigned int *slot; unsigned int mask; } GuidMap;

static unsigned int guid_hash(const FMOD_GUID *g)
{
    const unsigned char *p = (const unsigned char *)g;
    unsigned int h = 2166136261u, i;
    for (i = 0; i < 16u; i++) { h ^= p[i]; h *= 16777619u; }
    return h;
}

static int gmap_init(GuidMap *m, const FV_Bank *b)
{
    unsigned int n = 16, i;
    while (n < b->objectCount * 2u + 8u) n <<= 1;
    m->slot = (unsigned int *)malloc(n * sizeof(unsigned int));
    if (!m->slot) return 0;
    m->mask = n - 1u;
    for (i = 0; i < n; i++) m->slot[i] = 0xFFFFFFFFu;
    for (i = 0; i < b->objectCount; i++) {
        unsigned int h = guid_hash(&b->objects[i].guid) & m->mask;
        while (m->slot[h] != 0xFFFFFFFFu) h = (h + 1u) & m->mask;
        m->slot[h] = i;
    }
    return 1;
}

static int gmap_find(const GuidMap *m, const FV_Bank *b, const unsigned char *raw)
{
    FMOD_GUID g;
    unsigned int h;
    g.Data1 = rd32(raw);
    g.Data2 = (unsigned short)(raw[4] | (raw[5] << 8));
    g.Data3 = (unsigned short)(raw[6] | (raw[7] << 8));
    memcpy(g.Data4, raw + 8, 8);
    h = guid_hash(&g) & m->mask;
    while (m->slot[h] != 0xFFFFFFFFu) {
        unsigned int i = m->slot[h];
        if (memcmp(&b->objects[i].guid, &g, sizeof(FMOD_GUID)) == 0) return (int)i;
        h = (h + 1u) & m->mask;
    }
    return -1;
}

/* Every object shares its enclosing LIST with nobody -- except LIST WAVS, which
 * holds all N WAV chunks flat.  Scanning that whole list for each WAV would make
 * every wave reference every other wave (N^2 edges), so any LIST holding more
 * than one object is demoted: its objects fall back to scanning their own body.
 * Counted with a hash rather than by adjacency so the result does not depend on
 * collection order. */
static void restrict_scan_ranges(FV_Bank *b)
{
    unsigned int n = 16u, i, mask;
    unsigned int *key, *cnt;

    while (n < b->objectCount * 2u + 8u) n <<= 1;
    key = (unsigned int *)malloc(n * sizeof(unsigned int));
    cnt = (unsigned int *)calloc(n, sizeof(unsigned int));
    if (!key || !cnt) {
        /* Cannot prove uniqueness -> take the safe route for every object. */
        free(key); free(cnt);
        FV_LOG("bank: no memory to group objects by enclosing LIST; falling back "
               "to body-only reference scanning (some events will not resolve)");
        for (i = 0; i < b->objectCount; i++) {
            b->objects[i].scanOff = b->objects[i].bodyOff;
            b->objects[i].scanLen = b->objects[i].bodyLen;
        }
        return;
    }
    mask = n - 1u;
    for (i = 0; i < n; i++) key[i] = 0xFFFFFFFFu;
    for (i = 0; i < b->objectCount; i++) {
        unsigned int h = (b->objects[i].scanOff * 2654435761u) & mask;
        while (key[h] != 0xFFFFFFFFu && key[h] != b->objects[i].scanOff)
            h = (h + 1u) & mask;
        key[h] = b->objects[i].scanOff;
        cnt[h]++;
    }
    for (i = 0; i < b->objectCount; i++) {
        unsigned int h = (b->objects[i].scanOff * 2654435761u) & mask;
        while (key[h] != b->objects[i].scanOff) h = (h + 1u) & mask;
        if (cnt[h] > 1u) {
            b->objects[i].scanOff = b->objects[i].bodyOff;
            b->objects[i].scanLen = b->objects[i].bodyLen;
        }
    }
    free(key); free(cnt);
}

/* Cross-references are raw 16-byte GUIDs at layout-dependent offsets we do not
 * know, so scan every byte position of the object's whole enclosing LIST.  A
 * false hit needs a random 128-bit collision.  See docs/fmod-abi.md 6.4.
 *
 * The scan starts at 0, not 16: the object's own GUID is at the start of its
 * body, but the enclosing LIST also begins with a chunk header, so the object's
 * GUID no longer sits at a fixed offset.  Self-edges are dropped explicitly. */
static FMOD_RESULT build_edges(FV_Bank *b)
{
    GuidMap m;
    unsigned int i, cap = 0;
    restrict_scan_ranges(b);
    if (!gmap_init(&m, b)) return FMOD_ERR_MEMORY;
    for (i = 0; i < b->objectCount; i++) {
        FV_Object *o = &b->objects[i];
        unsigned int k;
        o->edgeFirst = b->edgeCount;
        if (o->scanLen < 16u) { o->edgeCount = 0; continue; }
        for (k = 0u; k + 16u <= o->scanLen; k++) {
            int t = gmap_find(&m, b, b->meta + o->scanOff + k);
            if (t < 0 || (unsigned int)t == i) continue;
            if (b->edgeCount == cap) {
                unsigned int ncap = cap ? cap * 2u : 512u;
                unsigned int *ne = (unsigned int *)realloc(b->edges, ncap * sizeof(unsigned int));
                if (!ne) { free(m.slot); return FMOD_ERR_MEMORY; }
                b->edges = ne; cap = ncap;
            }
            b->edges[b->edgeCount++] = (unsigned int)t;
            k += 15u;                    /* a matched GUID cannot overlap another */
        }
        o->edgeCount = b->edgeCount - o->edgeFirst;
    }
    free(m.slot);
    return FMOD_OK;
}

/* BFS from an event, collecting every FV_OBJ_WAVE reached and the first bus. */
static void resolve_event(FV_Bank *b, const FV_StringTable *strings,
                          FV_EventInfo *ev, unsigned char *visited)
{
    unsigned int *q;
    unsigned int qh = 0, qt = 0, wcap = 0;
    memset(visited, 0, b->objectCount);
    q = (unsigned int *)malloc(b->objectCount * sizeof(unsigned int));
    if (!q) return;
    q[qt++] = ev->objIndex;
    visited[ev->objIndex] = 1;
    while (qh < qt) {
        unsigned int i = q[qh++], e;
        FV_Object *o = &b->objects[i];
        for (e = 0; e < o->edgeCount; e++) {
            unsigned int t = b->edges[o->edgeFirst + e];
            if (t >= b->objectCount || visited[t]) continue;
            visited[t] = 1;
            if (b->objects[t].kind == FV_OBJ_WAVE) {
                if (ev->waveCount == wcap) {
                    unsigned int ncap = wcap ? wcap * 2u : 8u;
                    unsigned int *nw = (unsigned int *)realloc(ev->waves, ncap * sizeof(unsigned int));
                    if (!nw) break;
                    ev->waves = nw; wcap = ncap;
                }
                ev->waves[ev->waveCount++] = b->objects[t].subsound;
                continue;               /* waves are leaves */
            }
            if (b->objects[t].kind == FV_OBJ_BUS && ev->busStringIndex < 0 && strings) {
                /* A bus object body carries the GUID of its path entry in the
                 * string table; find whichever embedded GUID resolves there. */
                FV_Object *bo = &b->objects[t];
                unsigned int k;
                for (k = 0; k + 16u <= bo->scanLen; k += 1u) {
                    FMOD_GUID g;
                    const unsigned char *raw = b->meta + bo->scanOff + k;
                    int si;
                    g.Data1 = rd32(raw);
                    g.Data2 = (unsigned short)(raw[4] | (raw[5] << 8));
                    g.Data3 = (unsigned short)(raw[6] | (raw[7] << 8));
                    memcpy(g.Data4, raw + 8, 8);
                    si = fv_strings_find_guid(strings, &g);
                    if (si >= 0 && strncmp(strings->paths[si], "bus:", 4) == 0) {
                        ev->busStringIndex = si;
                        break;
                    }
                }
            }
            q[qt++] = t;
        }
    }
    free(q);
}

/* ========================================================================= */

FMOD_RESULT fv_bank_open(const char *path, const FV_StringTable *strings,
                         FV_Bank **out)
{
    FV_Bank *b;
    unsigned char hdr[12];
    unsigned int off, projOff = 0, projLen = 0;
    Collect c;
    FMOD_RESULT r;
    long fsize;

    *out = NULL;
    b = (FV_Bank *)calloc(1, sizeof(*b));
    if (!b) return FMOD_ERR_MEMORY;
    b->fd = -1;
    b->path = (char *)malloc(strlen(path) + 1u);
    if (!b->path) { free(b); return FMOD_ERR_MEMORY; }
    strcpy(b->path, path);

    b->fd = fv_open_ro(path);
    if (b->fd < 0) { fv_bank_close(b); return FMOD_ERR_FILE_NOTFOUND; }
    fsize = fv_size(b->fd);
    if (fsize < 12) { fv_bank_close(b); return FMOD_ERR_FILE_BAD; }

    if (fv_pread(b->fd, hdr, 12, 0) != 12) { fv_bank_close(b); return FMOD_ERR_FILE_BAD; }
    if (memcmp(hdr, "RIFF", 4) != 0 || memcmp(hdr + 8, "FEV ", 4) != 0) {
        fv_bank_close(b); return FMOD_ERR_FORMAT;
    }

    /* Find LIST 'PROJ' at the top level without reading the whole (up to 393 MB)
     * file: walk only the chunk headers. */
    off = 12u;
    while (off + 12u <= (unsigned int)fsize) {
        unsigned char ch[12];
        unsigned int sz;
        if (fv_pread(b->fd, ch, 12, off) != 12) break;
        sz = rd32(ch + 4);
        if (memcmp(ch, "LIST", 4) == 0 && memcmp(ch + 8, "PROJ", 4) == 0) {
            projOff = off + 12u;        /* payload after the 'PROJ' form id */
            projLen = (sz >= 4u) ? sz - 4u : 0u;
            break;
        }
        if (sz > (unsigned int)fsize - (off + 8u)) break;
        off = off + 8u + sz + (sz & 1u);
    }
    if (projLen == 0u) { fv_bank_close(b); return FMOD_ERR_FORMAT; }
    if (projLen > 64u * 1024u * 1024u) { fv_bank_close(b); return FMOD_ERR_FILE_BAD; }

    b->meta = (unsigned char *)malloc(projLen);
    if (!b->meta) { fv_bank_close(b); return FMOD_ERR_MEMORY; }
    if (fv_pread(b->fd, b->meta, projLen, projOff) != (int)projLen) {
        fv_bank_close(b); return FMOD_ERR_FILE_BAD;
    }
    b->metaLen = projLen;

    memset(&c, 0, sizeof(c));
    c.b = b;
    walk(&c, collect_fn, b->meta, 0u, projLen, projOff, 0, 0u, projLen);

    if (c.fsbOff && c.fsbLen) {
        if (fsb5_open(&b->fsb, b->fd, b->path, c.fsbOff, c.fsbLen) == FMOD_OK)
            b->haveFsb = 1;
        else
            FV_LOG("bank %s: FSB5 at 0x%x rejected", path, c.fsbOff);
    }

    r = build_edges(b);
    if (r != FMOD_OK) { fv_bank_close(b); return r; }

    /* Event/snapshot table */
    {
        unsigned int i, n = 0;
        unsigned char *visited;
        for (i = 0; i < b->objectCount; i++)
            if (b->objects[i].kind == FV_OBJ_EVENT || b->objects[i].kind == FV_OBJ_SNAPSHOT) n++;
        b->events = (FV_EventInfo *)calloc(n ? n : 1u, sizeof(FV_EventInfo));
        visited = (unsigned char *)malloc(b->objectCount ? b->objectCount : 1u);
        if (!b->events || !visited) {
            free(visited); fv_bank_close(b); return FMOD_ERR_MEMORY;
        }
        for (i = 0; i < b->objectCount; i++) {
            FV_Object *o = &b->objects[i];
            FV_EventInfo *ev;
            if (o->kind != FV_OBJ_EVENT && o->kind != FV_OBJ_SNAPSHOT) continue;
            ev = &b->events[b->eventCount++];
            ev->objIndex = i;
            ev->busStringIndex = -1;
            ev->isSnapshot = (o->kind == FV_OBJ_SNAPSHOT);
            ev->stringIndex = strings ? fv_strings_find_guid(strings, &o->guid) : -1;
            if (ev->stringIndex >= 0 &&
                strncmp(strings->paths[ev->stringIndex], "snapshot:", 9) == 0)
                ev->isSnapshot = 1;
            resolve_event(b, strings, ev, visited);
        }
        free(visited);
    }

    FV_LOG("bank %s: %u objects, %u refs, %u events, fsb=%s (%u samples)",
           path, b->objectCount, b->edgeCount, b->eventCount,
           b->haveFsb ? "yes" : "no", b->haveFsb ? b->fsb.numSamples : 0u);
    *out = b;
    return FMOD_OK;
}

void fv_bank_relink(FV_Bank *b, const FV_StringTable *strings)
{
    unsigned char *visited;
    unsigned int i;
    if (!b || !strings) return;
    visited = (unsigned char *)malloc(b->objectCount ? b->objectCount : 1u);
    if (!visited) return;
    for (i = 0; i < b->eventCount; i++) {
        FV_EventInfo *ev = &b->events[i];
        free(ev->waves);
        ev->waves = NULL;
        ev->waveCount = 0;
        ev->busStringIndex = -1;
        ev->stringIndex = fv_strings_find_guid(strings, &b->objects[ev->objIndex].guid);
        if (ev->stringIndex >= 0 &&
            strncmp(strings->paths[ev->stringIndex], "snapshot:", 9) == 0)
            ev->isSnapshot = 1;
        resolve_event(b, strings, ev, visited);
    }
    free(visited);
}

const unsigned char *fv_bank_stdt(const FV_Bank *b, unsigned int *size)
{
    /* Re-walk for STDT rather than caching a second pointer; called once. */
    const unsigned char *found = NULL;
    unsigned int off = 0, len = 0;
    if (!b || !b->meta) { *size = 0; return NULL; }
    while (off + 8u <= b->metaLen) {
        char id[4];
        unsigned int sz;
        memcpy(id, b->meta + off, 4);
        sz = rd32(b->meta + off + 4);
        if (sz > b->metaLen - (off + 8u)) break;
        if (memcmp(id, "STDT", 4) == 0 && sz > 0u) {
            found = b->meta + off + 8u; len = sz; break;
        }
        off = off + 8u + sz + (sz & 1u);
    }
    *size = len;
    return found;
}

int fv_bank_find_event(const FV_Bank *b, int stringIndex)
{
    unsigned int i;
    if (!b || stringIndex < 0) return -1;
    for (i = 0; i < b->eventCount; i++)
        if (b->events[i].stringIndex == stringIndex) return (int)i;
    return -1;
}

void fv_bank_close(FV_Bank *b)
{
    unsigned int i;
    if (!b) return;
    if (b->events) {
        for (i = 0; i < b->eventCount; i++) free(b->events[i].waves);
        free(b->events);
    }
    if (b->haveFsb) fsb5_close(&b->fsb);
    free(b->edges);
    free(b->objects);
    free(b->meta);
    if (b->fd >= 0) fv_close(b->fd);
    free(b->path);
    free(b);
}
