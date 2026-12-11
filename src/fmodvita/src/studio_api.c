/* studio_api.c -- the `fmodstudio` exported ABI.
 *
 * This is the only FMOD module Celeste actually calls into: all 35 reachable
 * entry points are here (docs/fmod-abi.md section 4).  Everything below
 * translates the Studio object model onto three layers that know nothing about
 * the ABI:
 *
 *      bank.c    .bank container, string table, event -> wave sets
 *      fsb5.c    FSB5 container + headerless-Vorbis streaming decode
 *      mixer.c   sceAudioOut voice mixer
 *
 * What is real, what is degraded and what is refused is enumerated in
 * docs/fmod-abi.md section 5.  Every degraded site carries a DEGRADED comment;
 * anything that cannot be honestly approximated returns FMOD_ERR_UNIMPLEMENTED
 * rather than a fake FMOD_OK.
 *
 * Threading.  Celeste drives the whole Studio API from its main thread, and the
 * mixer thread never touches a Studio object -- it only reads the scalar voice
 * parameters that mixer.c owns.  So there is no lock here.  A caller driving
 * this from two threads would corrupt the object lists; that is a caller bug,
 * not a race being papered over.
 *
 * Handle lifetime.  FMOD handles are raw pointers that the C# HandleBase
 * compares and hashes (docs/fmod-abi.md 2.2).  Celeste caches event
 * descriptions forever and releases event instances the instant it starts them,
 * so:
 *   - systems, banks, descriptions, buses and VCAs are allocated once and their
 *     structs are NEVER freed, only marked dead.  All are bounded (7 banks,
 *     <= 810 descriptions, a handful of buses/VCAs), so a stale pointer from the
 *     game reliably reports FMOD_ERR_INVALID_HANDLE instead of touching freed
 *     memory.
 *   - event instances are unbounded over a session, so each is split into an
 *     8-byte handle cell that is never freed or reused, plus a body that is
 *     freed when the instance dies.  A stale instance pointer therefore stays
 *     safe to dereference for the life of the process.
 */

#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "fmod.h"
#include "fmod_studio.h"
#include "bank.h"
#include "fsb5.h"
#include "mixer.h"
#include "fmodvita_internal.h"

/* ------------------------------------------------------------------------- */
/* handle tags                                                                */
/* ------------------------------------------------------------------------- */

#define FV_M_SYSTEM 0x53545359u   /* 'STSY' */
#define FV_M_BANK   0x42414E4Bu   /* 'BANK' */
#define FV_M_DESC   0x44455343u   /* 'DESC' */
#define FV_M_INST   0x494E5354u   /* 'INST' */
#define FV_M_BUS    0x42555320u   /* 'BUS ' */
#define FV_M_VCA    0x56434120u   /* 'VCA ' */
#define FV_M_DEAD   0xDEADF00Du

/* ------------------------------------------------------------------------- */
/* object model                                                              */
/* ------------------------------------------------------------------------- */

typedef struct FV_System FV_System;
typedef struct FV_Inst   FV_Inst;

typedef struct FV_BankObj {
    unsigned int magic;
    FV_System   *sys;
    FV_Bank     *bank;            /* NULL once unloaded                      */
    char        *filename;        /* owned copy of the path the game passed   */
    int          providedStrings; /* this bank supplied the string table      */
    void        *userdata;
} FV_BankObj;

typedef struct FV_Desc {
    unsigned int  magic;
    FV_System    *sys;
    FV_BankObj   *bankObj;
    char         *path;           /* owned; "event:/..." or "snapshot:/..."  */
    FMOD_GUID     guid;
    int           isSnapshot;
    int           loops;          /* DEGRADED, see path_loops()               */
    const char   *busPath;        /* into the string table; NULL if unknown   */
    unsigned int *waves;          /* owned copy of the FSB5 subsound indices  */
    unsigned int  waveCount;
    FV_Inst     **inst;           /* live instances                           */
    unsigned int  instCount, instCap;
    void         *userdata;
} FV_Desc;

typedef struct FV_Param {
    char  name[64];
    float value;
} FV_Param;

typedef struct FV_InstBody {
    FV_Desc     *desc;
    FV_Voice     voice;
    int          started;
    int          paused;          /* the game's own setPaused state           */
    int          sustaining;      /* snapshot: "playing" with no voice        */
    float        volume, pitch;
    int          has3d;
    FMOD_3D_ATTRIBUTES attr;
    unsigned int listenerMask;
    unsigned int cueCount;
    FV_Param    *params;
    unsigned int paramCount, paramCap;
    void        *userdata;
    int          wantRelease;
    /* Which of the event's waves the game's parameters imply, or -1 for "any".
     *
     * MEASURED. With dialogue talkers looping, a player heard the noise but said it
     * "isn't varying the pitch". Celeste selects a character's voice with
     * dialogue_portrait = Portrait.SfxExpression, an index into the <sfxs> block of
     * Portraits.xml (normal=1, distracted=2, sad=3 ...), and the event carries one wave
     * per expression. Wave choice here was `fv_rand() % waveCount`, so every line drew
     * a voice at random instead of the authored one -- audible as a talker that does
     * not change with the speaker or the mood. */
    int          wantWave;
} FV_InstBody;

/* The handle cell.  Never freed, never reused; see the file header. */
struct FV_Inst {
    unsigned int  magic;
    FV_InstBody  *b;
};

typedef struct FV_BusObj {
    unsigned int magic;
    FV_System   *sys;
    char        *path;            /* owned, "bus:/..."                        */
    FMOD_GUID    guid;
    int          haveGuid;
    float        volume;
    int          mute, paused;
} FV_BusObj;

/* A VCA controls one or more buses.  Master Bank's vca:/gameplay_sfx controls
 * both bus:/gameplay_sfx and bus:/Reverb_Dash_Assist, so this is a list. */
#define FV_VCA_MAX_BUSES 8

typedef struct FV_VcaObj {
    unsigned int magic;
    FV_System   *sys;
    char        *path;            /* owned, "vca:/..."                        */
    char        *busPath[FV_VCA_MAX_BUSES];  /* owned */
    unsigned int busPathCount;
    int          busesDecoded;    /* 1 = read from a VCAB chunk, 0 = name guess */
    FMOD_GUID    guid;
    int          haveGuid;
    float        volume;
} FV_VcaObj;

struct FV_System {
    unsigned int    magic;
    int             initialized;
    FV_StringTable  strings;
    int             haveStrings;
    FV_BankObj    **banks;  unsigned int bankCount, bankCap;
    FV_Desc       **descs;  unsigned int descCount, descCap;
    FV_BusObj     **buses;  unsigned int busCount,  busCap;
    FV_VcaObj     **vcas;   unsigned int vcaCount,  vcaCap;
    FMOD_3D_ATTRIBUTES listener[FMOD_MAX_LISTENERS];
    float           listenerWeight[FMOD_MAX_LISTENERS];
    int             numListeners;
    void           *userdata;
    FMOD_STUDIO_ADVANCEDSETTINGS adv;
    int             haveAdv;
    unsigned int    instCells;    /* diagnostics: cells ever allocated        */
};

static FV_System g_system;
static int       g_systemTaken;
/* GetLowLevelSystem must hand back something non-NULL so Audio.Init carries on;
 * every FMOD_System_* entry point refuses it (see core_api.c). */
static int       g_lowLevelToken;

/* ------------------------------------------------------------------------- */
/* handle validation                                                         */
/* ------------------------------------------------------------------------- */

static FMOD_RESULT sys_of(FMOD_STUDIO_SYSTEM *h, FV_System **out)
{
    FV_System *s = (FV_System *)h;
    if (!s || s->magic != FV_M_SYSTEM) return FMOD_ERR_INVALID_HANDLE;
    *out = s;
    return FMOD_OK;
}
static FMOD_RESULT bank_of(FMOD_STUDIO_BANK *h, FV_BankObj **out)
{
    FV_BankObj *b = (FV_BankObj *)h;
    if (!b || b->magic != FV_M_BANK || !b->bank) return FMOD_ERR_INVALID_HANDLE;
    *out = b;
    return FMOD_OK;
}
static FMOD_RESULT desc_of(FMOD_STUDIO_EVENTDESCRIPTION *h, FV_Desc **out)
{
    FV_Desc *d = (FV_Desc *)h;
    if (!d || d->magic != FV_M_DESC) return FMOD_ERR_INVALID_HANDLE;
    *out = d;
    return FMOD_OK;
}
static FMOD_RESULT inst_of(FMOD_STUDIO_EVENTINSTANCE *h, FV_InstBody **out)
{
    FV_Inst *i = (FV_Inst *)h;
    if (!i || i->magic != FV_M_INST || !i->b) return FMOD_ERR_INVALID_HANDLE;
    *out = i->b;
    return FMOD_OK;
}
static FMOD_RESULT bus_of(FMOD_STUDIO_BUS *h, FV_BusObj **out)
{
    FV_BusObj *b = (FV_BusObj *)h;
    if (!b || b->magic != FV_M_BUS) return FMOD_ERR_INVALID_HANDLE;
    *out = b;
    return FMOD_OK;
}
static FMOD_RESULT vca_of(FMOD_STUDIO_VCA *h, FV_VcaObj **out)
{
    FV_VcaObj *v = (FV_VcaObj *)h;
    if (!v || v->magic != FV_M_VCA) return FMOD_ERR_INVALID_HANDLE;
    *out = v;
    return FMOD_OK;
}

/* ------------------------------------------------------------------------- */
/* small helpers                                                             */
/* ------------------------------------------------------------------------- */

static char *dup_str(const char *s)
{
    size_t n;
    char *p;
    if (!s) return NULL;
    n = strlen(s) + 1u;
    p = (char *)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

static int fold(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }

static int ci_ncmp(const char *a, const char *b, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) {
        int ca = fold((unsigned char)a[i]), cb = fold((unsigned char)b[i]);
        if (ca != cb) return ca - cb;
        if (ca == 0) return 0;
    }
    return 0;
}

/* Does bus path `parent` contain `child` (itself included)?  "bus:/" is the
 * master bus and contains everything. */
static int bus_covers(const char *parent, const char *child)
{
    size_t n;
    if (!parent || !child) return 0;
    n = strlen(parent);
    if (n == 5u && ci_ncmp(parent, "bus:/", 5u) == 0) return 1;   /* master */
    if (n == 0u) return 0;
    if (ci_ncmp(child, parent, n) != 0) return 0;
    return child[n] == '\0' || child[n] == '/';
}

/* Is the 16-byte window at `off` in this object's body a string-table GUID whose
 * path starts with `prefix`?  Returns its string index, or -1.
 *
 * Cross-references in the FEV container are raw GUIDs at offsets that are not
 * documented, so both callers here scan byte positions rather than trust a
 * stride -- the same technique bank.c uses for the reference graph (docs 6.4). */
static int obj_string_index_at(FV_System *s, const FV_Bank *b, const FV_Object *o,
                               unsigned int off, const char *prefix, size_t prefixLen)
{
    FMOD_GUID g;
    const unsigned char *raw;
    int si;
    if (!s->haveStrings || off + 16u > o->bodyLen) return -1;
    raw = b->meta + o->bodyOff + off;
    g.Data1 = (unsigned int)raw[0] | ((unsigned int)raw[1] << 8) |
              ((unsigned int)raw[2] << 16) | ((unsigned int)raw[3] << 24);
    g.Data2 = (unsigned short)(raw[4] | (raw[5] << 8));
    g.Data3 = (unsigned short)(raw[6] | (raw[7] << 8));
    memcpy(g.Data4, raw + 8, 8);
    si = fv_strings_find_guid(&s->strings, &g);
    if (si >= 0 && ci_ncmp(s->strings.paths[si], prefix, prefixLen) == 0) return si;
    return -1;
}

/* First such window anywhere in the body. */
static int obj_string_index(FV_System *s, const FV_Bank *b, const FV_Object *o,
                            const char *prefix, size_t prefixLen)
{
    unsigned int k;
    for (k = 0; k + 16u <= o->bodyLen; k++) {
        int si = obj_string_index_at(s, b, o, k, prefix, prefixLen);
        if (si >= 0) return si;
    }
    return -1;
}

/* The `[Out] byte[] path, int size, out int retrieved` idiom, docs 2.1:
 * `retrieved` counts the NUL, and a short buffer must report the FULL size so
 * the wrapper's one retry succeeds. */
static FMOD_RESULT out_string(const char *s, char *buf, int size, int *retrieved)
{
    int need;
    if (!s) return FMOD_ERR_INVALID_PARAM;
    need = (int)strlen(s) + 1;
    if (retrieved) *retrieved = need;
    if (!buf || size <= 0) return FMOD_ERR_TRUNCATED;
    if (need > size) {
        memcpy(buf, s, (size_t)size - 1u);
        buf[size - 1] = '\0';
        return FMOD_ERR_TRUNCATED;
    }
    memcpy(buf, s, (size_t)need);
    return FMOD_OK;
}

/* DEGRADED: whether an event loops is authored in the timeline's loop regions,
 * which bank.c does not decode (docs 6.4).  Celeste's own naming is a reliable
 * proxy for the events that matter: everything under event:/music/ and the
 * ambience beds loop, plus anything explicitly named _loop / _idle.  A wrong
 * answer here is audible (a one-shot that repeats, or music that stops), so it
 * is a heuristic on the path and nothing else -- never a guess dressed up as
 * decoded data. */
static int path_loops(const char *p)
{
    if (!p) return 0;
    if (ci_ncmp(p, "event:/music/", 13u) == 0) return 1;
    if (ci_ncmp(p, "event:/env/amb/", 15u) == 0) return 1;
    if (strstr(p, "_loop") != NULL) return 1;
    if (strstr(p, "_idle") != NULL) return 1;
    if (strstr(p, "/amb")  != NULL) return 1;
    /* Dialogue talkers.
     *
     * MEASURED. A player reported the speaking noise playing "only once, on one piece
     * of dialog" and then never again. Textbox.cs drives these entirely by parameter:
     *
     *     activeTalker.Param ("dialogue_portrait", portrait.SfxExpression);
     *     activeTalker.Param ("dialogue_end", 0f);      // keep blipping
     *     ...
     *     activeTalker.Param ("dialogue_end", 1f);      // stop
     *
     * so a single SoundSource is created once per character and left running for the
     * whole conversation. Matching none of the patterns above, it was treated as a
     * one-shot: one randomly chosen wave, once, then silence for the rest of the game.
     *
     * These are as much a sustained bed as ambience is, so they belong here. The
     * counterpart is honouring dialogue_end in param_set -- a looping talker that
     * nothing ever stops would blip forever. */
    if (ci_ncmp(p, "event:/char/dialogue/", 21u) == 0) return 1;
    return 0;
}

/* "{xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx}", braces optional. */
static int hexval(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
static int parse_guid(const char *s, FMOD_GUID *g)
{
    unsigned char raw[16];
    int i = 0, n = 0;
    if (!s || !g) return 0;
    if (*s == '{') s++;
    while (n < 16) {
        int hi, lo;
        while (s[i] == '-') i++;
        hi = hexval((unsigned char)s[i]);
        lo = (hi >= 0) ? hexval((unsigned char)s[i + 1]) : -1;
        if (hi < 0 || lo < 0) return 0;
        raw[n++] = (unsigned char)((hi << 4) | lo);
        i += 2;
    }
    /* Data1..Data3 are little-endian integers; Data4 is a byte array (docs 2). */
    g->Data1 = ((unsigned int)raw[0] << 24) | ((unsigned int)raw[1] << 16) |
               ((unsigned int)raw[2] << 8)  | (unsigned int)raw[3];
    g->Data2 = (unsigned short)((raw[4] << 8) | raw[5]);
    g->Data3 = (unsigned short)((raw[6] << 8) | raw[7]);
    memcpy(g->Data4, raw + 8, 8);
    return 1;
}

/* Grows a pointer array so it can hold one more element.  Returns the (possibly
 * moved) array, or NULL on failure with the original left intact.
 *
 * Deliberately does NOT write the element: the caller casts the result back to
 * its own element type first, so no array element is ever accessed through a
 * `void *` lvalue.  All object pointers share a representation, so passing the
 * array in as `void **` and realloc'ing it is fine, but storing through the
 * mismatched lvalue type would be an aliasing violation. */
static void **vec_reserve(void **arr, unsigned int count, unsigned int *cap)
{
    unsigned int ncap;
    void **n;
    if (count < *cap) return arr;
    ncap = *cap ? *cap * 2u : 16u;
    n = (void **)realloc(arr, (size_t)ncap * sizeof(void *));
    if (!n) return NULL;
    *cap = ncap;
    return n;
}

/* ------------------------------------------------------------------------- */
/* routing: bus chain + VCA gain                                             */
/* ------------------------------------------------------------------------- */

/* Product of every instantiated bus that contains `busPath`, and of every
 * instantiated VCA whose mapped bus contains it.  Buses the game never asked
 * for are at their authored default, which we cannot read, so unity is assumed;
 * that is exact for Celeste, which only ever touches bus:/music,
 * bus:/music/stings, bus:/gameplay_sfx and bus:/ui_sfx. */
static float route_gain(FV_System *s, const char *busPath, int *muted, int *paused)
{
    float g = 1.0f;
    unsigned int i;
    *muted = 0;
    *paused = 0;
    if (!busPath) return 1.0f;
    for (i = 0; i < s->busCount; i++) {
        FV_BusObj *b = s->buses[i];
        if (b->magic != FV_M_BUS) continue;
        if (!bus_covers(b->path, busPath)) continue;
        if (b->mute)   *muted = 1;
        if (b->paused) *paused = 1;
        g *= b->volume;
    }
    /* Which buses a VCA controls is decoded from the bank's VCAB chunks (see
     * vca_decode_buses): the body carries the vca:/ GUID at +0 followed by the
     * GUIDs of every bus it drives.  Only if no VCAB is found does this fall
     * back to the leaf-name guess -- vca_create() records which happened in
     * busesDecoded, and Bank_GetVCAList's callers can see it in the log. */
    for (i = 0; i < s->vcaCount; i++) {
        FV_VcaObj *v = s->vcas[i];
        unsigned int k;
        int hit = 0;
        if (v->magic != FV_M_VCA) continue;
        for (k = 0; k < v->busPathCount && !hit; k++)
            if (bus_covers(v->busPath[k], busPath)) hit = 1;
        if (hit) g *= v->volume;
    }
    return g;
}

/* DEGRADED: no distance attenuation.  Celeste puts the listener at z = -345 and
 * its events at z = 0, so every event is at least 345 units away; applying any
 * authored min/max distance pair (they live in parameter-automation chunks
 * bank.c does not decode) to those numbers would silence the whole game.  So
 * distance is ignored and only the horizontal offset is used, as a pan over one
 * screen width -- which is the part of Celeste's 3-D use that is actually
 * audible.  Gains are clamped to unity so a panned event is never louder than
 * the same event played 2-D. */
#define FV_PAN_HALFWIDTH 320.0f

static void inst_pan(const FV_InstBody *ib, float *pl, float *pr)
{
    float dx, t, l, r;
    *pl = 1.0f;
    *pr = 1.0f;
    if (!ib->has3d || !ib->desc || !ib->desc->sys) return;
    dx = ib->attr.position.x - ib->desc->sys->listener[0].position.x;
    t = dx / FV_PAN_HALFWIDTH;
    if (t < -1.0f) t = -1.0f;
    else if (t > 1.0f) t = 1.0f;
    l = sqrtf(1.0f - t);
    r = sqrtf(1.0f + t);
    *pl = (l > 1.0f) ? 1.0f : l;
    *pr = (r > 1.0f) ? 1.0f : r;
}

static void inst_compute(FV_InstBody *ib, float *g, float *pl, float *pr, int *paused)
{
    int muted = 0, busPaused = 0;
    float rg = ib->desc ? route_gain(ib->desc->sys, ib->desc->busPath, &muted, &busPaused)
                        : 1.0f;
    *g = muted ? 0.0f : ib->volume * rg;
    inst_pan(ib, pl, pr);
    *paused = ib->paused || busPaused;
}

static void inst_apply(FV_InstBody *ib)
{
    float g, pl, pr;
    int paused;
    if (!ib->voice) return;
    inst_compute(ib, &g, &pl, &pr, &paused);
    fv_mixer_set_gain(ib->voice, g, pl, pr);
    fv_mixer_set_pitch(ib->voice, ib->pitch);
    fv_mixer_set_paused(ib->voice, paused);
}

/* Re-push routing onto every live voice.  Called whenever a bus or VCA changes;
 * bounded by FV_MAX_VOICES worth of audible instances in practice. */
static void sys_reapply(FV_System *s)
{
    unsigned int di, i;
    for (di = 0; di < s->descCount; di++) {
        FV_Desc *d = s->descs[di];
        for (i = 0; i < d->instCount; i++)
            if (d->inst[i]->b) inst_apply(d->inst[i]->b);
    }
}

/* ------------------------------------------------------------------------- */
/* event instance lifecycle                                                  */
/* ------------------------------------------------------------------------- */

static FV_Inst *inst_new(FV_Desc *d)
{
    FV_Inst *cell = (FV_Inst *)calloc(1, sizeof(FV_Inst));
    FV_InstBody *ib = (FV_InstBody *)calloc(1, sizeof(FV_InstBody));
    if (ib) {
        /* MUST be -1, not the calloc default of 0.
         *
         * 0 is a valid wave index, so leaving it zeroed would make every multi-wave
         * event in the game play its FIRST wave every time -- footsteps, impacts, all
         * of it -- silently removing the random variation that the code below relies
         * on. -1 means "the game has not asked for a particular wave". */
        ib->wantWave = -1;
    }
    if (!cell || !ib) { free(cell); free(ib); return NULL; }
    ib->desc         = d;
    ib->volume       = 1.0f;
    ib->pitch        = 1.0f;
    ib->listenerMask = 0xFFFFFFFFu;
    cell->magic      = FV_M_INST;
    cell->b          = ib;
    {
        void **grown = vec_reserve((void **)d->inst, d->instCount, &d->instCap);
        if (!grown) { free(cell); free(ib); return NULL; }
        d->inst = (FV_Inst **)grown;
        d->inst[d->instCount++] = cell;
    }
    if (++d->sys->instCells == 100000u)
        FV_LOG("note: 100000 event instances created; handle cells are never "
               "reused by design (8 bytes each, see studio_api.c header)");
    return cell;
}

static void inst_destroy(FV_Inst *cell)
{
    FV_InstBody *ib = cell->b;
    FV_Desc *d;
    unsigned int i;
    if (!ib) return;
    if (ib->voice) {
        fv_mixer_stop(ib->voice, 0);
        fv_mixer_release(ib->voice);
        ib->voice = 0;
    }
    d = ib->desc;
    if (d) {
        for (i = 0; i < d->instCount; i++) {
            if (d->inst[i] == cell) {
                d->inst[i] = d->inst[--d->instCount];
                break;
            }
        }
    }
    free(ib->params);
    free(ib);
    cell->b     = NULL;
    cell->magic = FV_M_DEAD;
}

static FMOD_RESULT inst_start(FV_InstBody *ib)
{
    FV_Desc *d = ib->desc;
    FSB5_Decoder *dec = NULL;
    FMOD_RESULT r;
    unsigned int sub;
    float g, pl, pr;
    int paused;

    if (!d || d->magic != FV_M_DESC) return FMOD_ERR_INVALID_HANDLE;

    /* FMOD restarts an instance that is already playing. */
    if (ib->voice) {
        fv_mixer_stop(ib->voice, 0);
        fv_mixer_release(ib->voice);
        ib->voice = 0;
    }
    ib->sustaining = 0;
    ib->started    = 0;

    if (d->isSnapshot) {
        /* DEGRADED: a snapshot carries no audio of its own -- it is a set of
         * mixer overrides, and those overrides are not applied (docs 5).  It
         * still has to behave like a running instance, or Audio.MusicUnderwater
         * and snapshot:/music_mains_mute desync from the game's own state. */
        ib->started    = 1;
        ib->sustaining = 1;
        return FMOD_OK;
    }
    if (d->waveCount == 0u) {
        /* Events whose only instrument is a nested event or a programmer sound
         * resolve to no wave (docs 6.4).  Report STOPPED rather than a phantom
         * playing instance, so callers release it instead of leaking it. */
        FV_LOG("event '%s' resolves to no sample; it will be silent", d->path);
        return FMOD_OK;
    }
    if (!d->bankObj || d->bankObj->magic != FV_M_BANK || !d->bankObj->bank ||
        !d->bankObj->bank->haveFsb)
        return FMOD_ERR_STUDIO_NOT_LOADED;

    /* DEGRADED: playlist ordering, layering and parameter-driven selection are
     * not decoded (docs 6.4), so one entry is picked uniformly at random.  For
     * the single-wave events that are most of Celeste's SFX this is exact; a
     * layered music event plays one stem. */
    if (ib->wantWave >= 0 && (unsigned int) ib->wantWave < d->waveCount) {
        /* An index the game actually asked for beats a coin flip. Still a heuristic:
         * the mapping from parameter value to wave order is not decoded from the bank
         * (docs 6.4), it is the obvious correspondence between the <sfxs> indices and
         * the event's wave list, and it is labelled as such rather than presented as
         * authored data. */
        sub = d->waves[ib->wantWave];
    } else {
        sub = d->waves[(d->waveCount > 1u) ? (fv_rand() % d->waveCount) : 0u];
    }

    r = fsb5_decoder_open(&d->bankObj->bank->fsb, sub, &dec);
    if (r != FMOD_OK) return r;

    inst_compute(ib, &g, &pl, &pr, &paused);

    /* What gain each voice actually starts at, for the first few voices of a run.
     *
     * Added to explain why the mix clips (48 of 81 active seconds of a Prologue
     * run, at only two or three voices). The answer is that every event starts at
     * exactly 1.0 -- a music bed and a menu click alike.
     *
     * Note the comparison that used to be here -- "where FMOD's own mix does not"
     * -- has been removed: desktop Celeste was never measured, so that was an
     * assumption. Source material peaks above full scale on its own (a music stem
     * decodes to peak 1.0080), so some clamping is expected of any player.
     *
     * That reads like proof that the authored per-instrument level is being
     * dropped, and it is not: measuring the banks afterwards showed the one
     * dB-shaped field in INST is 0.0 for 10201 of 10232 instruments, so for
     * nearly every sound unity IS what was authored (tools/bankfields.py, and
     * docs/fmod-abi.md for what else was ruled out). Unity here is correct
     * behaviour, and the clipping has another cause.
     *
     * Kept, for two reasons. It is the measurement that closed off the whole
     * per-voice-gain family of explanations, and it is the check that the
     * remaining candidates -- all about summing -- have not quietly become a
     * per-voice problem again. Bounded, because SFX start constantly. */
    {
        static unsigned int shown;
        if (shown < 12u) {
            shown += 1u;
            FV_LOG("voice gain %.3f (instance %.3f, route %.3f) pan %.2f/%.2f  %s",
                   (double) g, (double) ib->volume,
                   (double) (ib->volume > 0.0f ? g / ib->volume : 0.0f),
                   (double) pl, (double) pr,
                   (d->path && d->path[0]) ? d->path : "<unnamed event>");
        }
    }

    ib->voice = fv_mixer_start(dec, d->loops, g, ib->pitch, pl, pr);
    if (!ib->voice) return FMOD_ERR_CHANNEL_ALLOC;   /* the mixer closed dec */
    ib->started = 1;
    if (paused) fv_mixer_set_paused(ib->voice, 1);
    return FMOD_OK;
}

static void inst_stop(FV_InstBody *ib, int immediate)
{
    if (ib->voice) {
        fv_mixer_stop(ib->voice, immediate ? 0 : 1);
        if (immediate) {
            fv_mixer_release(ib->voice);
            ib->voice   = 0;
            ib->started = 0;
        }
    } else {
        ib->started = 0;
    }
    ib->sustaining = 0;
}

static FMOD_STUDIO_PLAYBACK_STATE inst_state(FV_InstBody *ib)
{
    if (ib->sustaining) return FMOD_STUDIO_PLAYBACK_STATE_PLAYING;
    if (!ib->started)   return FMOD_STUDIO_PLAYBACK_STATE_STOPPED;
    if (ib->voice) {
        switch (fv_mixer_state(ib->voice)) {
        case FV_VOICE_PLAYING:
        case FV_VOICE_PAUSED:      /* FMOD keeps paused orthogonal to state */
            return FMOD_STUDIO_PLAYBACK_STATE_PLAYING;
        case FV_VOICE_STOPPING:
            return FMOD_STUDIO_PLAYBACK_STATE_STOPPING;
        default:
            return FMOD_STUDIO_PLAYBACK_STATE_STOPPED;
        }
    }
    return FMOD_STUDIO_PLAYBACK_STATE_STOPPED;
}

/* Retires voices that ran out and destroys instances the game has released. */
static void sys_reap(FV_System *s)
{
    unsigned int di;
    for (di = 0; di < s->descCount; di++) {
        FV_Desc *d = s->descs[di];
        unsigned int i = 0;
        while (i < d->instCount) {
            FV_Inst *cell = d->inst[i];
            FV_InstBody *ib = cell->b;
            if (!ib) { i++; continue; }
            if (ib->voice) {
                FV_VoiceState vs = fv_mixer_state(ib->voice);
                if (vs == FV_VOICE_FINISHED || vs == FV_VOICE_FREE) {
                    fv_mixer_release(ib->voice);
                    ib->voice   = 0;
                    ib->started = 0;
                }
            }
            if (ib->wantRelease && !ib->voice && !ib->sustaining) {
                inst_destroy(cell);      /* swaps the tail into slot i */
                continue;
            }
            i++;
        }
    }
}

/* ------------------------------------------------------------------------- */
/* per-instance parameters                                                   */
/* ------------------------------------------------------------------------- */

static FV_Param *param_find(FV_InstBody *ib, const char *name)
{
    unsigned int i;
    if (!name) return NULL;
    for (i = 0; i < ib->paramCount; i++)
        if (fv_stricmp(ib->params[i].name, name) == 0) return &ib->params[i];
    return NULL;
}

/* DEGRADED: the event's authored parameter list lives in the PRMB/CURV chunks
 * bank.c leaves opaque, so an unknown name cannot be distinguished from a real
 * one.  Values are stored and readable back, and nothing is automated from them
 * (docs 5).  Celeste ignores this call's result. */
static FMOD_RESULT param_set(FV_InstBody *ib, const char *name, float value)
{
    FV_Param *p;

    /* dialogue_end is not decoration: it is how Celeste stops a talker.
     *
     * Parameter-driven behaviour is not decoded from the bank (docs 6.4), so a
     * parameter would normally just be recorded and ignored. That is fine for a
     * parameter that only shapes a sound, and wrong for one that means "stop": the
     * dialogue talker is a looping event held open for the whole conversation, and
     * without this it would blip forever after the first line.
     *
     * Handled by name rather than by decoding the event, which is the same trade as
     * path_loops() above -- and named here so it is obviously a heuristic and not
     * mistaken for authored data. */
    if (name && fv_stricmp (name, "dialogue_portrait") == 0) {
        /* 1-based in Portraits.xml (<normal index="1"/>), 0-based here. A value of 0
         * means "no portrait", which Textbox.cs sends when talking stops; leave the
         * selection alone then rather than snapping to wave 0. */
        int idx = (int) (value + 0.5f) - 1;
        if (idx >= 0 && idx != ib->wantWave) {
            ib->wantWave = idx;
            /* Re-trigger so the new voice is heard on this line rather than the next
             * time the instance happens to start: the game sets this parameter right
             * after Play, once per speaker change. */
            if (ib->voice) {
                fv_mixer_stop (ib->voice, 0);
                ib->voice = 0;
                ib->started = 0;
            }
        }
    }
    if (name && fv_stricmp (name, "dialogue_end") == 0 && ib->voice) {
        if (value >= 0.5f) {
            fv_mixer_set_paused (ib->voice, 1);
        } else {
            fv_mixer_set_paused (ib->voice, 0);
        }
    }

    p = param_find(ib, name);
    if (p) { p->value = value; return FMOD_OK; }
    if (!name || !*name) return FMOD_ERR_INVALID_PARAM;
    if (strlen(name) >= sizeof(ib->params[0].name)) return FMOD_ERR_INVALID_STRING;
    if (ib->paramCount == ib->paramCap) {
        unsigned int ncap = ib->paramCap ? ib->paramCap * 2u : 4u;
        FV_Param *n = (FV_Param *)realloc(ib->params, (size_t)ncap * sizeof(FV_Param));
        if (!n) return FMOD_ERR_MEMORY;
        ib->params   = n;
        ib->paramCap = ncap;
    }
    p = &ib->params[ib->paramCount++];
    memset(p, 0, sizeof(*p));
    strcpy(p->name, name);
    p->value = value;
    return FMOD_OK;
}

/* ------------------------------------------------------------------------- */
/* object construction and teardown                                          */
/* ------------------------------------------------------------------------- */

static unsigned int g_noBusCount;   /* events with no resolvable output bus */

static FV_Desc *desc_find_path(FV_System *s, const char *path)
{
    unsigned int i;
    for (i = 0; i < s->descCount; i++)
        if (s->descs[i]->magic == FV_M_DESC && fv_stricmp(s->descs[i]->path, path) == 0)
            return s->descs[i];
    return NULL;
}

static FV_Desc *desc_create(FV_System *s, FV_BankObj *bo, unsigned int eventIndex)
{
    FV_Bank *b = bo->bank;
    FV_EventInfo *ei;
    FV_Desc *d;
    const char *path;

    if (!b || eventIndex >= b->eventCount) return NULL;
    ei = &b->events[eventIndex];
    if (ei->stringIndex < 0 || !s->haveStrings) return NULL;
    path = s->strings.paths[ei->stringIndex];
    if (!path || !*path) return NULL;

    d = desc_find_path(s, path);
    if (d) return d;

    d = (FV_Desc *)calloc(1, sizeof(*d));
    if (!d) return NULL;
    d->magic      = FV_M_DESC;
    d->sys        = s;
    d->bankObj    = bo;
    d->path       = dup_str(path);
    d->guid       = b->objects[ei->objIndex].guid;
    d->isSnapshot = ei->isSnapshot ? 1 : 0;
    d->loops      = d->isSnapshot ? 0 : path_loops(path);
    d->busPath    = (ei->busStringIndex >= 0) ? s->strings.paths[ei->busStringIndex] : NULL;
    if (!d->path) { free(d); return NULL; }
    if (ei->waveCount) {
        /* Own a copy: fv_bank_relink() rebuilds the bank's own wave arrays. */
        d->waves = (unsigned int *)malloc((size_t)ei->waveCount * sizeof(unsigned int));
        if (d->waves) {
            memcpy(d->waves, ei->waves, (size_t)ei->waveCount * sizeof(unsigned int));
            d->waveCount = ei->waveCount;
        }
    }
    if (!d->busPath && !d->isSnapshot) {
        if (g_noBusCount++ == 0u)
            FV_LOG("note: event '%s' has no resolvable output bus; bus mute/pause "
                   "and VCA volume will not reach it (docs/fmod-abi.md 6.4)", path);
    }
    {
        void **grown = vec_reserve((void **)s->descs, s->descCount, &s->descCap);
        if (!grown) { free(d->waves); free(d->path); free(d); return NULL; }
        s->descs = (FV_Desc **)grown;
        s->descs[s->descCount++] = d;
    }
    return d;
}

/* Frees a description's payload but keeps the struct so a stale pointer from the
 * game reports FMOD_ERR_INVALID_HANDLE (see the file header). */
static void desc_kill(FV_Desc *d)
{
    while (d->instCount) inst_destroy(d->inst[d->instCount - 1u]);
    free(d->inst);
    free(d->waves);
    free(d->path);
    d->inst      = NULL;
    d->instCap   = 0;
    d->waves     = NULL;
    d->waveCount = 0;
    d->path      = NULL;
    d->busPath   = NULL;
    d->bankObj   = NULL;
    d->magic     = FV_M_DEAD;
}

static FV_BusObj *bus_create(FV_System *s, const char *path, int si)
{
    FV_BusObj *b = (FV_BusObj *)calloc(1, sizeof(*b));
    if (!b) return NULL;
    b->magic  = FV_M_BUS;
    b->sys    = s;
    b->path   = dup_str(path);
    b->volume = 1.0f;
    if (si >= 0 && (unsigned int)si < s->strings.count) {
        b->guid     = s->strings.guids[si];
        b->haveGuid = 1;
    }
    if (!b->path) { free(b); return NULL; }
    {
        void **grown = vec_reserve((void **)s->buses, s->busCount, &s->busCap);
        if (!grown) { free(b->path); free(b); return NULL; }
        s->buses = (FV_BusObj **)grown;
        s->buses[s->busCount++] = b;
    }
    return b;
}

static void vca_free(FV_VcaObj *v)
{
    unsigned int k;
    for (k = 0; k < FV_VCA_MAX_BUSES; k++) { free(v->busPath[k]); v->busPath[k] = NULL; }
    v->busPathCount = 0;
    free(v->path); v->path = NULL;
}

/* Reads the buses a VCA controls out of the VCAB chunk that defines it.
 *
 * Layout, confirmed against all three of Master Bank's VCAs: the body is a
 * sequence of 16-byte GUIDs at +0, +20, +36, ... -- the first is the vca:/ path
 * entry, the rest are the bus:/ entries it drives.  Rather than trust those
 * strides, this scans every byte offset for windows that resolve in the string
 * table, exactly as bank.c does for the reference graph (docs 6.4).
 *
 * Returns the number of buses found, or 0 if no VCAB names this VCA. */
static unsigned int vca_decode_buses(FV_System *s, FV_VcaObj *v)
{
    unsigned int bi, found = 0;
    if (!s->haveStrings || !v->haveGuid) return 0;
    for (bi = 0; bi < s->bankCount; bi++) {
        FV_BankObj *bo = s->banks[bi];
        unsigned int oi;
        if (bo->magic != FV_M_BANK || !bo->bank) continue;
        for (oi = 0; oi < bo->bank->objectCount; oi++) {
            FV_Object *o = &bo->bank->objects[oi];
            unsigned int k;
            int isThisVca = 0;
            if (o->kind != FV_OBJ_VCA) continue;
            /* Does this VCAB body name our vca:/ path anywhere? */
            for (k = 0; k + 16u <= o->bodyLen && !isThisVca; k++)
                if (memcmp(bo->bank->meta + o->bodyOff + k, &v->guid,
                           sizeof(FMOD_GUID)) == 0)
                    isThisVca = 1;
            if (!isThisVca) continue;
            for (k = 0; k + 16u <= o->bodyLen && found < FV_VCA_MAX_BUSES; k++) {
                int sidx = obj_string_index_at(s, bo->bank, o, k, "bus:", 4u);
                if (sidx < 0) continue;
                v->busPath[found] = dup_str(s->strings.paths[sidx]);
                if (!v->busPath[found]) break;
                found++;
                k += 15u;
            }
            if (found) {
                v->busPathCount  = found;
                v->busesDecoded  = 1;
                return found;
            }
        }
    }
    return 0;
}

static FV_VcaObj *vca_create(FV_System *s, const char *path, int si)
{
    FV_VcaObj *v = (FV_VcaObj *)calloc(1, sizeof(*v));
    size_t leaf;
    if (!v) return NULL;
    v->magic  = FV_M_VCA;
    v->sys    = s;
    v->path   = dup_str(path);
    v->volume = 1.0f;
    if (!v->path) { free(v); return NULL; }
    if (si >= 0 && (unsigned int)si < s->strings.count) {
        v->guid     = s->strings.guids[si];
        v->haveGuid = 1;
    }

    if (!vca_decode_buses(s, v)) {
        /* DEGRADED fallback, only when no VCAB names this VCA (a bank loaded
         * without its strings bank, or a project whose VCAs live elsewhere):
         * guess "vca:/x" -> "bus:/x".  True of all three of Celeste's VCAs, but
         * it is a guess, so say so once. */
        leaf = strlen(path) > 5u ? strlen(path) - 5u : 0u;
        v->busPath[0] = (char *)malloc(5u + leaf + 1u);
        if (!v->busPath[0]) { vca_free(v); free(v); return NULL; }
        memcpy(v->busPath[0], "bus:/", 5u);
        memcpy(v->busPath[0] + 5u, path + 5, leaf);
        v->busPath[0][5u + leaf] = '\0';
        v->busPathCount = 1;
        v->busesDecoded = 0;
        FV_LOG("vca '%s': no VCAB chunk found, guessing it controls '%s' from "
               "the leaf name", path, v->busPath[0]);
    }
    else
    {
        /* Say what was decoded, not just when it fails.
         *
         * Only the fallback spoke, so a working VCA chain was indistinguishable
         * from a broken one that happened not to warn -- and the gain measurement
         * cannot separate them either, because Celeste's sliders default to
         * maximum and a VCA at 1.0 looks exactly like a VCA that was never found
         * (see docs/fmod-abi.md, "Untested: whether the volume sliders do
         * anything"). Reasoning from the absence of a warning is what this port
         * has been caught doing three times; one positive line costs nothing. */
        FV_LOG("vca '%s': controls %u bus(es) from its VCAB chunk, first '%s'",
               path, v->busPathCount,
               v->busPath[0] ? v->busPath[0] : "?");
    }
    {
        void **grown = vec_reserve((void **)s->vcas, s->vcaCount, &s->vcaCap);
        if (!grown) { vca_free(v); free(v); return NULL; }
        s->vcas = (FV_VcaObj **)grown;
        s->vcas[s->vcaCount++] = v;
    }
    return v;
}

/* Unloads one bank: kills every description that came from it, then closes it.
 * The FV_BankObj struct itself survives with bank == NULL. */
static void bank_kill(FV_BankObj *bo)
{
    FV_System *s = bo->sys;
    unsigned int i;
    for (i = 0; i < s->descCount; i++)
        if (s->descs[i]->magic == FV_M_DESC && s->descs[i]->bankObj == bo)
            desc_kill(s->descs[i]);
    if (bo->providedStrings && s->haveStrings) {
        /* Every desc busPath pointed into this table; they are all dead now, but
         * be explicit rather than rely on that. */
        for (i = 0; i < s->descCount; i++) s->descs[i]->busPath = NULL;
        fv_strings_free(&s->strings);
        s->haveStrings     = 0;
        bo->providedStrings = 0;
    }
    if (bo->bank) { fv_bank_close(bo->bank); bo->bank = NULL; }
    free(bo->filename);
    bo->filename = NULL;
}

/* ------------------------------------------------------------------------- */
/* FMOD_Studio_System                                                        */
/* ------------------------------------------------------------------------- */

FMOD_RESULT FMOD_Studio_System_Create(void **studiosystem, unsigned int headerversion)
{
    if (!studiosystem) return FMOD_ERR_INVALID_PARAM;
    *studiosystem = NULL;
    /* Real FMOD refuses a header it was not built against, and so must we: a
     * mismatched build would marshal different struct layouts. */
    if (headerversion != (unsigned int)FMOD_VERSION) {
        FV_LOG("System_Create: headerversion 0x%08x, this build implements "
               "0x%08x (FMOD 1.10.20)", headerversion, (unsigned int)FMOD_VERSION);
        return FMOD_ERR_HEADER_MISMATCH;
    }
    if (g_systemTaken) return FMOD_ERR_INITIALIZED;

    memset(&g_system, 0, sizeof(g_system));
    g_system.magic        = FV_M_SYSTEM;
    g_system.numListeners = 1;
    g_system.listener[0].forward.z = 1.0f;
    g_system.listener[0].up.y      = 1.0f;
    g_system.listenerWeight[0]     = 1.0f;
    g_systemTaken = 1;
    g_noBusCount  = 0;

    *studiosystem = &g_system;
    FV_LOG("Studio system created (fmodvita, FMOD 1.10.20 ABI)");
    return FMOD_OK;
}

FMOD_BOOL FMOD_Studio_System_IsValid(FMOD_STUDIO_SYSTEM *studiosystem)
{
    FV_System *s;
    return sys_of(studiosystem, &s) == FMOD_OK;
}

FMOD_RESULT FMOD_Studio_System_Initialize(FMOD_STUDIO_SYSTEM *studiosystem,
                                         int maxchannels,
                                         FMOD_STUDIO_INITFLAGS studioFlags,
                                         FMOD_INITFLAGS flags,
                                         void *extradriverdata)
{
    FV_System *s;
    FMOD_RESULT r = sys_of(studiosystem, &s);
    if (r != FMOD_OK) return r;
    (void)maxchannels;      /* the mixer's voice count is fixed, see mixer.h */
    (void)flags;
    (void)extradriverdata;
    if (s->initialized) return FMOD_ERR_INITIALIZED;
    if (studioFlags & FMOD_STUDIO_INITFLAGS_LIVEUPDATE)
        FV_LOG("Initialize: LIVEUPDATE requested and ignored (no network profiler)");
    r = fv_mixer_init();
    if (r != FMOD_OK) return r;
    s->initialized = 1;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_System_Release(FMOD_STUDIO_SYSTEM *studiosystem)
{
    FV_System *s;
    unsigned int i;
    FMOD_RESULT r = sys_of(studiosystem, &s);
    if (r != FMOD_OK) return r;

    for (i = 0; i < s->bankCount; i++)
        if (s->banks[i]->magic == FV_M_BANK && s->banks[i]->bank) bank_kill(s->banks[i]);
    for (i = 0; i < s->descCount; i++)
        if (s->descs[i]->magic == FV_M_DESC) desc_kill(s->descs[i]);

    fv_mixer_shutdown();
    /* Dropping the registry means the next Initialize+LoadBankFile MUST reload
     * the Vorbis setup sidecar, or every decoder open after that returns
     * FMOD_ERR_FORMAT and the process is mute for good.  fv_vorbis_setup_forget()
     * clears the "already failed" memo; the reload itself is driven by
     * fv_load_vorbis_setup_sidecar() seeing an empty registry. */
    fsb5_registry_free();
    fv_vorbis_setup_forget();
    if (s->haveStrings) { fv_strings_free(&s->strings); s->haveStrings = 0; }

    /* Bank/bus/VCA structs are deliberately not freed: a stale handle must stay
     * safe to dereference.  Their payloads are gone and their tag is dead. */
    for (i = 0; i < s->bankCount; i++) s->banks[i]->magic = FV_M_DEAD;
    for (i = 0; i < s->busCount;  i++) { free(s->buses[i]->path); s->buses[i]->path = NULL; s->buses[i]->magic = FV_M_DEAD; }
    for (i = 0; i < s->vcaCount;  i++) { vca_free(s->vcas[i]); s->vcas[i]->magic = FV_M_DEAD; }
    free(s->banks); free(s->descs); free(s->buses); free(s->vcas);
    s->banks = NULL; s->descs = NULL; s->buses = NULL; s->vcas = NULL;
    s->bankCount = s->bankCap = 0;
    s->descCount = s->descCap = 0;
    s->busCount  = s->busCap  = 0;
    s->vcaCount  = s->vcaCap  = 0;
    s->initialized = 0;
    s->magic       = FV_M_DEAD;
    g_systemTaken  = 0;
    FV_LOG("Studio system released");
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_System_Update(FMOD_STUDIO_SYSTEM *studiosystem)
{
    FV_System *s;
    FMOD_RESULT r = sys_of(studiosystem, &s);
    if (r != FMOD_OK) return r;
    if (!s->initialized) return FMOD_ERR_STUDIO_UNINITIALIZED;
    sys_reap(s);
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_System_GetLowLevelSystem(FMOD_STUDIO_SYSTEM *studiosystem,
                                                void **system)
{
    FV_System *s;
    FMOD_RESULT r = sys_of(studiosystem, &s);
    if (r != FMOD_OK) return r;
    if (!system) return FMOD_ERR_INVALID_PARAM;
    /* Non-NULL so Audio.Init can carry on; every FMOD_System_* entry point
     * refuses it with FMOD_ERR_UNIMPLEMENTED (core_api.c). */
    *system = &g_lowLevelToken;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_System_SetAdvancedSettings(FMOD_STUDIO_SYSTEM *studiosystem,
                                                  FMOD_STUDIO_ADVANCEDSETTINGS *settings)
{
    FV_System *s;
    FMOD_RESULT r = sys_of(studiosystem, &s);
    if (r != FMOD_OK) return r;
    if (!settings) return FMOD_ERR_INVALID_PARAM;
    if (settings->cbsize != (int)sizeof(FMOD_STUDIO_ADVANCEDSETTINGS))
        return FMOD_ERR_INVALID_PARAM;
    /* DEGRADED: stored and reported back, but nothing here is tunable -- there
     * is no command queue, no handle pool and no sample-data pool to size. */
    s->adv     = *settings;
    s->haveAdv = 1;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_System_GetAdvancedSettings(FMOD_STUDIO_SYSTEM *studiosystem,
                                                  FMOD_STUDIO_ADVANCEDSETTINGS *settings)
{
    FV_System *s;
    FMOD_RESULT r = sys_of(studiosystem, &s);
    if (r != FMOD_OK) return r;
    if (!settings) return FMOD_ERR_INVALID_PARAM;
    if (settings->cbsize != (int)sizeof(FMOD_STUDIO_ADVANCEDSETTINGS))
        return FMOD_ERR_INVALID_PARAM;
    if (s->haveAdv) {
        int cb = settings->cbsize;
        *settings = s->adv;
        settings->cbsize = cb;
    } else {
        settings->commandqueuesize      = 0;
        settings->handleinitialsize     = 0;
        settings->studioupdateperiod    = 0;
        settings->idlesampledatapoolsize = 0;
        settings->streamingscheduledelay = 0;
    }
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_System_LoadBankFile(FMOD_STUDIO_SYSTEM *studiosystem,
                                           const char *filename,
                                           FMOD_STUDIO_LOAD_BANK_FLAGS flags,
                                           void **bank)
{
    FV_System *s;
    FV_BankObj *bo;
    FV_Bank *b = NULL;
    const unsigned char *stdt;
    unsigned int stdtSize = 0, i;
    FMOD_RESULT r = sys_of(studiosystem, &s);

    if (r != FMOD_OK) return r;
    if (!filename || !bank) return FMOD_ERR_INVALID_PARAM;
    *bank = NULL;
    if (!s->initialized) return FMOD_ERR_STUDIO_UNINITIALIZED;
    /* NONBLOCKING: we load synchronously, which is a strictly stronger
     * guarantee, so the flag is honoured by ignoring it.  DECOMPRESS_SAMPLES
     * cannot be honoured at all -- music.bank is 393 MB against ~340 MB of RAM
     * (docs 4.2) -- and is refused rather than silently dropped. */
    if (flags & FMOD_STUDIO_LOAD_BANK_FLAGS_DECOMPRESS_SAMPLES) {
        FV_LOG("LoadBankFile('%s'): DECOMPRESS_SAMPLES cannot be honoured on this "
               "hardware; samples are streamed and decoded on demand", filename);
        return FMOD_ERR_UNIMPLEMENTED;
    }

    /* First bank load is where the Vorbis setup sidecar has to come from: it is
     * staged next to the banks (docs 6.5). */
    fv_load_vorbis_setup_sidecar(filename);

    r = fv_bank_open(filename, s->haveStrings ? &s->strings : NULL, &b);
    if (r != FMOD_OK) return r;

    bo = (FV_BankObj *)calloc(1, sizeof(*bo));
    if (!bo) { fv_bank_close(b); return FMOD_ERR_MEMORY; }
    bo->magic    = FV_M_BANK;
    bo->sys      = s;
    bo->bank     = b;
    bo->filename = dup_str(filename);
    if (!bo->filename) { free(bo); fv_bank_close(b); return FMOD_ERR_MEMORY; }

    /* Celeste loads "Master Bank.bank" before "Master Bank.strings.bank", so the
     * first bank is parsed with no string table.  When the table finally arrives,
     * adopt it and re-resolve every bank's event links. */
    stdt = fv_bank_stdt(b, &stdtSize);
    if (stdt && stdtSize && !s->haveStrings) {
        if (fv_strings_parse(stdt, stdtSize, &s->strings) == FMOD_OK) {
            s->haveStrings      = 1;
            bo->providedStrings = 1;
            for (i = 0; i < s->bankCount; i++)
                if (s->banks[i]->magic == FV_M_BANK && s->banks[i]->bank)
                    fv_bank_relink(s->banks[i]->bank, &s->strings);
            fv_bank_relink(b, &s->strings);
        } else {
            FV_LOG("LoadBankFile('%s'): the bank carries a string table but it "
                   "could not be parsed; object paths will not resolve", filename);
        }
    }

    {
        void **grown = vec_reserve((void **)s->banks, s->bankCount, &s->bankCap);
        if (!grown) {
            free(bo->filename); free(bo); fv_bank_close(b);
            return FMOD_ERR_MEMORY;
        }
        s->banks = (FV_BankObj **)grown;
        s->banks[s->bankCount++] = bo;
    }
    *bank = bo;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_System_LoadBankMemory(FMOD_STUDIO_SYSTEM *studiosystem,
                                             const char *buffer, int length,
                                             FMOD_STUDIO_LOAD_MEMORY_MODE mode,
                                             FMOD_STUDIO_LOAD_BANK_FLAGS flags,
                                             void **bank)
{
    FV_System *s;
    FMOD_RESULT r = sys_of(studiosystem, &s);
    if (r != FMOD_OK) return r;
    (void)buffer; (void)length; (void)mode; (void)flags;
    if (bank) *bank = NULL;
    /* bank.c and fsb5.c stream from a file descriptor precisely so a 393 MB bank
     * never has to be resident; there is no in-memory path, and pretending
     * otherwise would mean copying the bank into RAM we do not have. */
    return FMOD_ERR_UNIMPLEMENTED;
}

FMOD_RESULT FMOD_Studio_System_LoadBankCustom(FMOD_STUDIO_SYSTEM *studiosystem,
                                             FMOD_STUDIO_BANK_INFO *info,
                                             FMOD_STUDIO_LOAD_BANK_FLAGS flags,
                                             void **bank)
{
    FV_System *s;
    FMOD_RESULT r = sys_of(studiosystem, &s);
    if (r != FMOD_OK) return r;
    (void)info; (void)flags;
    if (bank) *bank = NULL;
    return FMOD_ERR_UNIMPLEMENTED;   /* no user file-callback plumbing */
}

FMOD_RESULT FMOD_Studio_System_UnloadAll(FMOD_STUDIO_SYSTEM *studiosystem)
{
    FV_System *s;
    unsigned int i;
    FMOD_RESULT r = sys_of(studiosystem, &s);
    if (r != FMOD_OK) return r;
    for (i = 0; i < s->bankCount; i++)
        if (s->banks[i]->magic == FV_M_BANK && s->banks[i]->bank) bank_kill(s->banks[i]);
    for (i = 0; i < s->descCount; i++)
        if (s->descs[i]->magic == FV_M_DESC) desc_kill(s->descs[i]);
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_System_FlushCommands(FMOD_STUDIO_SYSTEM *studiosystem)
{
    FV_System *s;
    FMOD_RESULT r = sys_of(studiosystem, &s);
    if (r != FMOD_OK) return r;
    /* NO-OP: nothing to flush.  Every entry point here executes synchronously,
     * so no command queue exists.  FMOD_OK is the truthful answer, not a fake
     * one -- the named work is genuinely empty. */
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_System_FlushSampleLoading(FMOD_STUDIO_SYSTEM *studiosystem)
{
    FV_System *s;
    FMOD_RESULT r = sys_of(studiosystem, &s);
    if (r != FMOD_OK) return r;
    /* NO-OP: nothing to flush.  Sample loading is never asynchronous here --
     * nothing is preloaded at all, samples are decoded from disk while they
     * play (docs 4.2). */
    return FMOD_OK;
}

/* ---- object lookup ------------------------------------------------------ */

/* Report an event path the banks do not contain, once per distinct path.
 *
 * WHY. FMOD_ERR_EVENT_NOTFOUND was returned silently, so an event the game asks for and
 * this layer cannot find produced no evidence anywhere -- it looked identical to the game
 * never asking. A player reported missing character dialogue noises, and the log showed no
 * `event:/char/dialogue/...` at all, which was read as "the code path never runs". It may
 * equally mean "asked for, not found, said nothing".
 *
 * A bounded table, because a miss inside a per-frame sound would otherwise flood the log at
 * 18-45 ms per line. */
#define FV_MISS_SLOTS 24

static void note_event_missing (const char *path)
{
    static char misses[FV_MISS_SLOTS][96];
    static int  missCount;
    int i;

    /* A NULL or empty path is not "nothing to report" -- it is the most informative
     * case. Celeste assigns Portrait.SfxEvent only inside `if (SfxEvent == null)`, so a
     * dialogue whose portrait metadata was never walked calls Play(NULL). Skipping that
     * silently is how the first version of this diagnostic managed to say nothing at all
     * while a player heard no dialogue noises. */
    if (!path || path[0] == '\0') {
        static int notedNull;
        if (!notedNull) {
            notedNull = 1;
            FV_LOG ("event lookup with a %s path -- the caller never resolved an event "
                    "name (reported once)", path ? "EMPTY" : "NULL");
        }
        return;
    }
    for (i = 0; i < missCount; i++) {
        if (strncmp (misses[i], path, sizeof (misses[0]) - 1) == 0)
            return;                     /* already reported */
    }
    if (missCount < FV_MISS_SLOTS) {
        size_t n = strlen (path);
        if (n >= sizeof (misses[0])) n = sizeof (misses[0]) - 1;
        memcpy (misses[missCount], path, n);
        misses[missCount][n] = '\0';
        missCount += 1;
        FV_LOG ("event NOT FOUND in any loaded bank: %s", path);
        if (missCount == FV_MISS_SLOTS)
            FV_LOG ("event-miss table full; further misses go unreported");
    }
}

FMOD_RESULT FMOD_Studio_System_GetEvent(FMOD_STUDIO_SYSTEM *studiosystem,
                                       const char *path, void **description)
{
    FV_System *s;
    FV_Desc *d;
    int si;
    unsigned int i;
    FMOD_RESULT r = sys_of(studiosystem, &s);

    if (r != FMOD_OK) return r;
    if (!path || !description) return FMOD_ERR_INVALID_PARAM;
    *description = NULL;

    d = desc_find_path(s, path);
    if (d) { *description = d; return FMOD_OK; }

    if (!s->haveStrings) { note_event_missing (path); return FMOD_ERR_EVENT_NOTFOUND; }
    if (path[0] == '{') {
        FMOD_GUID g;
        if (!parse_guid(path, &g)) return FMOD_ERR_INVALID_STRING;
        si = fv_strings_find_guid(&s->strings, &g);
    } else {
        si = fv_strings_find_path(&s->strings, path);
    }
    if (si < 0) { note_event_missing (path); return FMOD_ERR_EVENT_NOTFOUND; }

    for (i = 0; i < s->bankCount; i++) {
        FV_BankObj *bo = s->banks[i];
        int ei;
        if (bo->magic != FV_M_BANK || !bo->bank) continue;
        ei = fv_bank_find_event(bo->bank, si);
        if (ei < 0) continue;
        d = desc_create(s, bo, (unsigned int)ei);
        if (!d) return FMOD_ERR_MEMORY;
        *description = d;
        return FMOD_OK;
    }
    /* The path exists in the string table but no loaded bank defines it -- which
     * is exactly what FMOD reports when the owning bank is not loaded. */
    return FMOD_ERR_EVENT_NOTFOUND;
}

FMOD_RESULT FMOD_Studio_System_GetEventByID(FMOD_STUDIO_SYSTEM *studiosystem,
                                           FMOD_GUID *guid, void **description)
{
    FV_System *s;
    int si;
    FMOD_RESULT r = sys_of(studiosystem, &s);
    if (r != FMOD_OK) return r;
    if (!guid || !description) return FMOD_ERR_INVALID_PARAM;
    *description = NULL;
    if (!s->haveStrings) return FMOD_ERR_EVENT_NOTFOUND;
    si = fv_strings_find_guid(&s->strings, guid);
    if (si < 0) return FMOD_ERR_EVENT_NOTFOUND;
    return FMOD_Studio_System_GetEvent(studiosystem, s->strings.paths[si], description);
}

FMOD_RESULT FMOD_Studio_System_GetBus(FMOD_STUDIO_SYSTEM *studiosystem,
                                     const char *path, void **bus)
{
    FV_System *s;
    unsigned int i;
    int si;
    FV_BusObj *b;
    FMOD_RESULT r = sys_of(studiosystem, &s);

    if (r != FMOD_OK) return r;
    if (!path || !bus) return FMOD_ERR_INVALID_PARAM;
    *bus = NULL;
    for (i = 0; i < s->busCount; i++)
        if (s->buses[i]->magic == FV_M_BUS && fv_stricmp(s->buses[i]->path, path) == 0) {
            *bus = s->buses[i];
            return FMOD_OK;
        }
    if (!s->haveStrings) return FMOD_ERR_EVENT_NOTFOUND;
    if (path[0] == '{') {
        FMOD_GUID g;
        if (!parse_guid(path, &g)) return FMOD_ERR_INVALID_STRING;
        si = fv_strings_find_guid(&s->strings, &g);
        if (si >= 0) path = s->strings.paths[si];
    } else {
        si = fv_strings_find_path(&s->strings, path);
    }
    if (si < 0 || ci_ncmp(path, "bus:", 4u) != 0) return FMOD_ERR_EVENT_NOTFOUND;
    b = bus_create(s, path, si);
    if (!b) return FMOD_ERR_MEMORY;
    *bus = b;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_System_GetBusByID(FMOD_STUDIO_SYSTEM *studiosystem,
                                         FMOD_GUID *guid, void **bus)
{
    FV_System *s;
    int si;
    FMOD_RESULT r = sys_of(studiosystem, &s);
    if (r != FMOD_OK) return r;
    if (!guid || !bus) return FMOD_ERR_INVALID_PARAM;
    *bus = NULL;
    if (!s->haveStrings) return FMOD_ERR_EVENT_NOTFOUND;
    si = fv_strings_find_guid(&s->strings, guid);
    if (si < 0) return FMOD_ERR_EVENT_NOTFOUND;
    return FMOD_Studio_System_GetBus(studiosystem, s->strings.paths[si], bus);
}

FMOD_RESULT FMOD_Studio_System_GetVCA(FMOD_STUDIO_SYSTEM *studiosystem,
                                     const char *path, void **vca)
{
    FV_System *s;
    unsigned int i;
    int si;
    FV_VcaObj *v;
    FMOD_RESULT r = sys_of(studiosystem, &s);

    if (r != FMOD_OK) return r;
    if (!path || !vca) return FMOD_ERR_INVALID_PARAM;
    *vca = NULL;
    for (i = 0; i < s->vcaCount; i++)
        if (s->vcas[i]->magic == FV_M_VCA && fv_stricmp(s->vcas[i]->path, path) == 0) {
            *vca = s->vcas[i];
            return FMOD_OK;
        }
    if (!s->haveStrings) return FMOD_ERR_EVENT_NOTFOUND;
    if (path[0] == '{') {
        FMOD_GUID g;
        if (!parse_guid(path, &g)) return FMOD_ERR_INVALID_STRING;
        si = fv_strings_find_guid(&s->strings, &g);
        if (si >= 0) path = s->strings.paths[si];
    } else {
        si = fv_strings_find_path(&s->strings, path);
    }
    if (si < 0 || ci_ncmp(path, "vca:", 4u) != 0) return FMOD_ERR_EVENT_NOTFOUND;
    v = vca_create(s, path, si);
    if (!v) return FMOD_ERR_MEMORY;
    *vca = v;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_System_GetVCAByID(FMOD_STUDIO_SYSTEM *studiosystem,
                                         FMOD_GUID *guid, void **vca)
{
    FV_System *s;
    int si;
    FMOD_RESULT r = sys_of(studiosystem, &s);
    if (r != FMOD_OK) return r;
    if (!guid || !vca) return FMOD_ERR_INVALID_PARAM;
    *vca = NULL;
    if (!s->haveStrings) return FMOD_ERR_EVENT_NOTFOUND;
    si = fv_strings_find_guid(&s->strings, guid);
    if (si < 0) return FMOD_ERR_EVENT_NOTFOUND;
    return FMOD_Studio_System_GetVCA(studiosystem, s->strings.paths[si], vca);
}

/* Leaf of a bank file path with the directory and ".bank" removed, for the
 * "bank:/Name" fallback below. */
static int bank_name_matches(const char *filename, const char *leaf)
{
    const char *base, *slash, *dot;
    size_t n;
    if (!filename || !leaf) return 0;
    slash = strrchr(filename, '/');
    base = slash ? slash + 1 : filename;
    dot = strrchr(base, '.');
    n = dot ? (size_t)(dot - base) : strlen(base);
    if (strlen(leaf) != n) return 0;
    return ci_ncmp(base, leaf, n) == 0;
}

FMOD_RESULT FMOD_Studio_System_GetBank(FMOD_STUDIO_SYSTEM *studiosystem,
                                      const char *path, void **bank)
{
    FV_System *s;
    unsigned int i;
    int si = -1;
    FMOD_RESULT r = sys_of(studiosystem, &s);

    if (r != FMOD_OK) return r;
    if (!path || !bank) return FMOD_ERR_INVALID_PARAM;
    *bank = NULL;
    if (s->haveStrings) {
        if (path[0] == '{') {
            FMOD_GUID g;
            if (!parse_guid(path, &g)) return FMOD_ERR_INVALID_STRING;
            si = fv_strings_find_guid(&s->strings, &g);
        } else {
            si = fv_strings_find_path(&s->strings, path);
        }
    }
    /* Preferred: match the bank's own BNKI GUID against the string table entry. */
    if (si >= 0) {
        for (i = 0; i < s->bankCount; i++) {
            FV_BankObj *bo = s->banks[i];
            if (bo->magic != FV_M_BANK || !bo->bank || !bo->bank->haveGuid) continue;
            if (memcmp(&bo->bank->guid, &s->strings.guids[si], sizeof(FMOD_GUID)) == 0) {
                *bank = bo;
                return FMOD_OK;
            }
        }
    }
    /* Fallback for a bank with no BNKI GUID: compare "bank:/Name" against the
     * file's own base name.  Recorded as a fallback rather than dressed up as a
     * decoded lookup. */
    if (ci_ncmp(path, "bank:/", 6u) == 0) {
        for (i = 0; i < s->bankCount; i++) {
            FV_BankObj *bo = s->banks[i];
            if (bo->magic != FV_M_BANK || !bo->bank) continue;
            if (bank_name_matches(bo->filename, path + 6)) {
                *bank = bo;
                return FMOD_OK;
            }
        }
    }
    return FMOD_ERR_EVENT_NOTFOUND;
}

FMOD_RESULT FMOD_Studio_System_GetBankByID(FMOD_STUDIO_SYSTEM *studiosystem,
                                          FMOD_GUID *guid, void **bank)
{
    FV_System *s;
    unsigned int i;
    FMOD_RESULT r = sys_of(studiosystem, &s);
    if (r != FMOD_OK) return r;
    if (!guid || !bank) return FMOD_ERR_INVALID_PARAM;
    *bank = NULL;
    for (i = 0; i < s->bankCount; i++) {
        FV_BankObj *bo = s->banks[i];
        if (bo->magic != FV_M_BANK || !bo->bank || !bo->bank->haveGuid) continue;
        if (memcmp(&bo->bank->guid, guid, sizeof(FMOD_GUID)) == 0) {
            *bank = bo;
            return FMOD_OK;
        }
    }
    return FMOD_ERR_EVENT_NOTFOUND;
}

FMOD_RESULT FMOD_Studio_System_GetBankCount(FMOD_STUDIO_SYSTEM *studiosystem, int *count)
{
    FV_System *s;
    unsigned int i, n = 0;
    FMOD_RESULT r = sys_of(studiosystem, &s);
    if (r != FMOD_OK) return r;
    if (!count) return FMOD_ERR_INVALID_PARAM;
    for (i = 0; i < s->bankCount; i++)
        if (s->banks[i]->magic == FV_M_BANK && s->banks[i]->bank) n++;
    *count = (int)n;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_System_GetBankList(FMOD_STUDIO_SYSTEM *studiosystem,
                                          void **array, int capacity, int *count)
{
    FV_System *s;
    unsigned int i;
    int n = 0;
    FMOD_RESULT r = sys_of(studiosystem, &s);
    if (r != FMOD_OK) return r;
    if (!array || !count || capacity < 0) return FMOD_ERR_INVALID_PARAM;
    for (i = 0; i < s->bankCount; i++) {
        if (s->banks[i]->magic != FV_M_BANK || !s->banks[i]->bank) continue;
        if (n >= capacity) { *count = n; return FMOD_ERR_TRUNCATED; }
        array[n++] = s->banks[i];
    }
    *count = n;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_System_LookupID(FMOD_STUDIO_SYSTEM *studiosystem,
                                       const char *path, FMOD_GUID *guid)
{
    FV_System *s;
    int si;
    FMOD_RESULT r = sys_of(studiosystem, &s);
    if (r != FMOD_OK) return r;
    if (!path || !guid) return FMOD_ERR_INVALID_PARAM;
    if (!s->haveStrings) return FMOD_ERR_EVENT_NOTFOUND;
    si = fv_strings_find_path(&s->strings, path);
    if (si < 0) return FMOD_ERR_EVENT_NOTFOUND;
    *guid = s->strings.guids[si];
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_System_LookupPath(FMOD_STUDIO_SYSTEM *studiosystem,
                                         FMOD_GUID *guid, char *path, int size,
                                         int *retrieved)
{
    FV_System *s;
    int si;
    FMOD_RESULT r = sys_of(studiosystem, &s);
    if (r != FMOD_OK) return r;
    if (!guid) return FMOD_ERR_INVALID_PARAM;
    if (!s->haveStrings) return FMOD_ERR_EVENT_NOTFOUND;
    si = fv_strings_find_guid(&s->strings, guid);
    if (si < 0) return FMOD_ERR_EVENT_NOTFOUND;
    return out_string(s->strings.paths[si], path, size, retrieved);
}

/* ---- listeners ---------------------------------------------------------- */

FMOD_RESULT FMOD_Studio_System_GetNumListeners(FMOD_STUDIO_SYSTEM *studiosystem,
                                              int *numlisteners)
{
    FV_System *s;
    FMOD_RESULT r = sys_of(studiosystem, &s);
    if (r != FMOD_OK) return r;
    if (!numlisteners) return FMOD_ERR_INVALID_PARAM;
    *numlisteners = s->numListeners;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_System_SetNumListeners(FMOD_STUDIO_SYSTEM *studiosystem,
                                              int numlisteners)
{
    FV_System *s;
    FMOD_RESULT r = sys_of(studiosystem, &s);
    if (r != FMOD_OK) return r;
    if (numlisteners < 1 || numlisteners > FMOD_MAX_LISTENERS)
        return FMOD_ERR_INVALID_PARAM;
    /* DEGRADED: stored, but only listener 0 is used for panning (inst_pan). */
    s->numListeners = numlisteners;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_System_GetListenerAttributes(FMOD_STUDIO_SYSTEM *studiosystem,
                                                    int listener,
                                                    FMOD_STUDIO_3D_ATTRIBUTES *attributes)
{
    FV_System *s;
    FMOD_RESULT r = sys_of(studiosystem, &s);
    if (r != FMOD_OK) return r;
    if (!attributes || listener < 0 || listener >= FMOD_MAX_LISTENERS)
        return FMOD_ERR_INVALID_PARAM;
    *attributes = s->listener[listener];
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_System_SetListenerAttributes(FMOD_STUDIO_SYSTEM *studiosystem,
                                                    int listener,
                                                    FMOD_STUDIO_3D_ATTRIBUTES *attributes)
{
    FV_System *s;
    FMOD_RESULT r = sys_of(studiosystem, &s);
    if (r != FMOD_OK) return r;
    if (!attributes || listener < 0 || listener >= FMOD_MAX_LISTENERS)
        return FMOD_ERR_INVALID_PARAM;
    s->listener[listener] = *attributes;
    if (listener == 0) sys_reapply(s);   /* panning follows the camera */
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_System_GetListenerWeight(FMOD_STUDIO_SYSTEM *studiosystem,
                                                int listener, float *weight)
{
    FV_System *s;
    FMOD_RESULT r = sys_of(studiosystem, &s);
    if (r != FMOD_OK) return r;
    if (!weight || listener < 0 || listener >= FMOD_MAX_LISTENERS)
        return FMOD_ERR_INVALID_PARAM;
    *weight = s->listenerWeight[listener];
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_System_SetListenerWeight(FMOD_STUDIO_SYSTEM *studiosystem,
                                                int listener, float weight)
{
    FV_System *s;
    FMOD_RESULT r = sys_of(studiosystem, &s);
    if (r != FMOD_OK) return r;
    if (listener < 0 || listener >= FMOD_MAX_LISTENERS) return FMOD_ERR_INVALID_PARAM;
    /* DEGRADED: stored and readable back; only listener 0 pans, so a weight
     * never changes the mix. */
    s->listenerWeight[listener] = weight;
    return FMOD_OK;
}

/* ---- the rest of System ------------------------------------------------- */

FMOD_RESULT FMOD_Studio_System_GetSoundInfo(FMOD_STUDIO_SYSTEM *studiosystem,
                                           const char *key,
                                           FMOD_STUDIO_SOUND_INFO *info)
{
    FV_System *s;
    FMOD_RESULT r = sys_of(studiosystem, &s);
    if (r != FMOD_OK) return r;
    (void)key; (void)info;
    /* Programmer sounds: this would have to hand back an FMOD_CREATESOUNDEXINFO
     * describing a core Sound object, and there is no core implementation. */
    return FMOD_ERR_UNIMPLEMENTED;
}

FMOD_RESULT FMOD_Studio_System_GetCPUUsage(FMOD_STUDIO_SYSTEM *studiosystem,
                                          FMOD_STUDIO_CPU_USAGE *usage)
{
    FV_System *s;
    FMOD_RESULT r = sys_of(studiosystem, &s);
    if (r != FMOD_OK) return r;
    (void)usage;
    /* Nothing here measures its own CPU time; zeros would read as "idle". */
    return FMOD_ERR_UNIMPLEMENTED;
}

FMOD_RESULT FMOD_Studio_System_GetBufferUsage(FMOD_STUDIO_SYSTEM *studiosystem,
                                             FMOD_STUDIO_BUFFER_USAGE *usage)
{
    FV_System *s;
    FMOD_RESULT r = sys_of(studiosystem, &s);
    if (r != FMOD_OK) return r;
    (void)usage;
    return FMOD_ERR_UNIMPLEMENTED;   /* no command queue and no handle pool */
}

FMOD_RESULT FMOD_Studio_System_ResetBufferUsage(FMOD_STUDIO_SYSTEM *studiosystem)
{
    FV_System *s;
    FMOD_RESULT r = sys_of(studiosystem, &s);
    if (r != FMOD_OK) return r;
    return FMOD_ERR_UNIMPLEMENTED;
}

FMOD_RESULT FMOD_Studio_System_SetCallback(FMOD_STUDIO_SYSTEM *studiosystem,
                                          FMOD_STUDIO_SYSTEM_CALLBACK callback,
                                          FMOD_STUDIO_SYSTEM_CALLBACK_TYPE callbackmask)
{
    FV_System *s;
    FMOD_RESULT r = sys_of(studiosystem, &s);
    if (r != FMOD_OK) return r;
    (void)callback; (void)callbackmask;
    /* Storing a callback that is never invoked is worse than refusing it: the
     * caller would wait forever for PREUPDATE/POSTUPDATE/BANK_UNLOAD. */
    return FMOD_ERR_UNIMPLEMENTED;
}

FMOD_RESULT FMOD_Studio_System_GetUserData(FMOD_STUDIO_SYSTEM *studiosystem,
                                          void **userdata)
{
    FV_System *s;
    FMOD_RESULT r = sys_of(studiosystem, &s);
    if (r != FMOD_OK) return r;
    if (!userdata) return FMOD_ERR_INVALID_PARAM;
    *userdata = s->userdata;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_System_SetUserData(FMOD_STUDIO_SYSTEM *studiosystem,
                                          void *userdata)
{
    FV_System *s;
    FMOD_RESULT r = sys_of(studiosystem, &s);
    if (r != FMOD_OK) return r;
    s->userdata = userdata;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_System_StartCommandCapture(FMOD_STUDIO_SYSTEM *studiosystem,
                                                  const char *path,
                                                  FMOD_STUDIO_COMMANDCAPTURE_FLAGS flags)
{
    FV_System *s;
    FMOD_RESULT r = sys_of(studiosystem, &s);
    if (r != FMOD_OK) return r;
    (void)path; (void)flags;
    return FMOD_ERR_UNIMPLEMENTED;
}

FMOD_RESULT FMOD_Studio_System_StopCommandCapture(FMOD_STUDIO_SYSTEM *studiosystem)
{
    FV_System *s;
    FMOD_RESULT r = sys_of(studiosystem, &s);
    if (r != FMOD_OK) return r;
    return FMOD_ERR_UNIMPLEMENTED;
}

FMOD_RESULT FMOD_Studio_System_LoadCommandReplay(FMOD_STUDIO_SYSTEM *studiosystem,
                                                const char *path,
                                                FMOD_STUDIO_COMMANDREPLAY_FLAGS flags,
                                                void **commandReplay)
{
    FV_System *s;
    FMOD_RESULT r = sys_of(studiosystem, &s);
    if (r != FMOD_OK) return r;
    (void)path; (void)flags;
    if (commandReplay) *commandReplay = NULL;
    return FMOD_ERR_UNIMPLEMENTED;
}

FMOD_RESULT FMOD_Studio_ParseID(const char *idString, FMOD_GUID *id)
{
    if (!idString || !id) return FMOD_ERR_INVALID_PARAM;
    if (!parse_guid(idString, id)) return FMOD_ERR_INVALID_STRING;
    return FMOD_OK;
}

/* ------------------------------------------------------------------------- */
/* FMOD_Studio_Bank                                                          */
/* ------------------------------------------------------------------------- */

FMOD_BOOL FMOD_Studio_Bank_IsValid(FMOD_STUDIO_BANK *bank)
{
    FV_BankObj *b;
    return bank_of(bank, &b) == FMOD_OK;
}

FMOD_RESULT FMOD_Studio_Bank_GetID(FMOD_STUDIO_BANK *bank, FMOD_GUID *id)
{
    FV_BankObj *b;
    FMOD_RESULT r = bank_of(bank, &b);
    if (r != FMOD_OK) return r;
    if (!id) return FMOD_ERR_INVALID_PARAM;
    if (!b->bank->haveGuid) return FMOD_ERR_EVENT_NOTFOUND;   /* no BNKI chunk */
    *id = b->bank->guid;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_Bank_GetPath(FMOD_STUDIO_BANK *bank, char *path, int size,
                                    int *retrieved)
{
    FV_BankObj *b;
    FV_System *s;
    int si;
    FMOD_RESULT r = bank_of(bank, &b);
    if (r != FMOD_OK) return r;
    s = b->sys;
    if (!s->haveStrings || !b->bank->haveGuid) return FMOD_ERR_EVENT_NOTFOUND;
    si = fv_strings_find_guid(&s->strings, &b->bank->guid);
    if (si < 0) return FMOD_ERR_EVENT_NOTFOUND;
    return out_string(s->strings.paths[si], path, size, retrieved);
}

FMOD_RESULT FMOD_Studio_Bank_Unload(FMOD_STUDIO_BANK *bank)
{
    FV_BankObj *b;
    FMOD_RESULT r = bank_of(bank, &b);
    if (r != FMOD_OK) return r;
    bank_kill(b);
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_Bank_LoadSampleData(FMOD_STUDIO_BANK *bank)
{
    FV_BankObj *b;
    FMOD_RESULT r = bank_of(bank, &b);
    if (r != FMOD_OK) return r;
    /* NO-OP: no residency.  music.bank alone is 393 MB against ~340 MB of
     * usable RAM (docs 4.2), so residency is impossible by construction; the
     * contract "the samples are now resident" is replaced by "the samples are
     * reachable", which is what the game actually depends on.  Streaming makes
     * the named work empty rather than skipped. */
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_Bank_UnloadSampleData(FMOD_STUDIO_BANK *bank)
{
    FV_BankObj *b;
    FMOD_RESULT r = bank_of(bank, &b);
    if (r != FMOD_OK) return r;
    /* NO-OP: nothing was ever loaded, so there is nothing to unload.  See
     * Bank_LoadSampleData. */
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_Bank_GetLoadingState(FMOD_STUDIO_BANK *bank,
                                            FMOD_STUDIO_LOADING_STATE *state)
{
    FV_BankObj *b;
    FMOD_RESULT r = bank_of(bank, &b);
    if (r != FMOD_OK) {
        /* An unloaded bank handle: report UNLOADED rather than an error, which is
         * what a caller polling the state after Unload() expects. */
        FV_BankObj *raw = (FV_BankObj *)bank;
        if (state && raw && raw->magic == FV_M_BANK && !raw->bank) {
            *state = FMOD_STUDIO_LOADING_STATE_UNLOADED;
            return FMOD_OK;
        }
        return r;
    }
    if (!state) return FMOD_ERR_INVALID_PARAM;
    /* NO-OP: fixed answer.  Bank loading is fully synchronous, so a loaded
     * handle is never in any other state. */
    *state = FMOD_STUDIO_LOADING_STATE_LOADED;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_Bank_GetSampleLoadingState(FMOD_STUDIO_BANK *bank,
                                                  FMOD_STUDIO_LOADING_STATE *state)
{
    FV_BankObj *b;
    FMOD_RESULT r = bank_of(bank, &b);
    if (r != FMOD_OK) return r;
    if (!state) return FMOD_ERR_INVALID_PARAM;
    /* NO-OP: fixed answer.  "Reachable" rather than "resident", see
     * Bank_LoadSampleData.  Reporting UNLOADED would make a caller that polls
     * for LOADED spin forever. */
    *state = FMOD_STUDIO_LOADING_STATE_LOADED;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_Bank_GetStringCount(FMOD_STUDIO_BANK *bank, int *count)
{
    FV_BankObj *b;
    FMOD_RESULT r = bank_of(bank, &b);
    if (r != FMOD_OK) return r;
    if (!count) return FMOD_ERR_INVALID_PARAM;
    /* Only the .strings bank carries a string table; 0 for the others is a fact,
     * not a placeholder. */
    *count = b->providedStrings ? (int)b->sys->strings.count : 0;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_Bank_GetStringInfo(FMOD_STUDIO_BANK *bank, int index,
                                          FMOD_GUID *id, char *path, int size,
                                          int *retrieved)
{
    FV_BankObj *b;
    FV_System *s;
    FMOD_RESULT r = bank_of(bank, &b);
    if (r != FMOD_OK) return r;
    s = b->sys;
    if (!b->providedStrings || index < 0 || (unsigned int)index >= s->strings.count)
        return FMOD_ERR_INVALID_PARAM;
    if (id) *id = s->strings.guids[index];
    if (!path && !retrieved) return FMOD_OK;
    return out_string(s->strings.paths[index], path, size, retrieved);
}

FMOD_RESULT FMOD_Studio_Bank_GetEventCount(FMOD_STUDIO_BANK *bank, int *count)
{
    FV_BankObj *b;
    unsigned int i, n = 0;
    FMOD_RESULT r = bank_of(bank, &b);
    if (r != FMOD_OK) return r;
    if (!count) return FMOD_ERR_INVALID_PARAM;
    for (i = 0; i < b->bank->eventCount; i++)
        if (b->bank->events[i].stringIndex >= 0) n++;
    *count = (int)n;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_Bank_GetEventList(FMOD_STUDIO_BANK *bank, void **array,
                                         int capacity, int *count)
{
    FV_BankObj *b;
    unsigned int i;
    int n = 0;
    FMOD_RESULT r = bank_of(bank, &b);
    if (r != FMOD_OK) return r;
    if (!array || !count || capacity < 0) return FMOD_ERR_INVALID_PARAM;
    for (i = 0; i < b->bank->eventCount; i++) {
        FV_Desc *d;
        if (b->bank->events[i].stringIndex < 0) continue;
        if (n >= capacity) { *count = n; return FMOD_ERR_TRUNCATED; }
        d = desc_create(b->sys, b, i);
        if (!d) continue;
        array[n++] = d;
    }
    *count = n;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_Bank_GetBusCount(FMOD_STUDIO_BANK *bank, int *count)
{
    FV_BankObj *b;
    unsigned int i, n = 0;
    FMOD_RESULT r = bank_of(bank, &b);
    if (r != FMOD_OK) return r;
    if (!count) return FMOD_ERR_INVALID_PARAM;
    if (!b->sys->haveStrings) return FMOD_ERR_EVENT_NOTFOUND;
    for (i = 0; i < b->bank->objectCount; i++) {
        if (b->bank->objects[i].kind != FV_OBJ_BUS) continue;
        if (obj_string_index(b->sys, b->bank, &b->bank->objects[i], "bus:", 4u) >= 0) n++;
    }
    *count = (int)n;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_Bank_GetBusList(FMOD_STUDIO_BANK *bank, void **array,
                                       int capacity, int *count)
{
    FV_BankObj *b;
    unsigned int i;
    int n = 0;
    FMOD_RESULT r = bank_of(bank, &b);
    if (r != FMOD_OK) return r;
    if (!array || !count || capacity < 0) return FMOD_ERR_INVALID_PARAM;
    if (!b->sys->haveStrings) return FMOD_ERR_EVENT_NOTFOUND;
    for (i = 0; i < b->bank->objectCount; i++) {
        int si;
        void *busHandle = NULL;
        if (b->bank->objects[i].kind != FV_OBJ_BUS) continue;
        si = obj_string_index(b->sys, b->bank, &b->bank->objects[i], "bus:", 4u);
        if (si < 0) continue;
        if (n >= capacity) { *count = n; return FMOD_ERR_TRUNCATED; }
        if (FMOD_Studio_System_GetBus((FMOD_STUDIO_SYSTEM *)b->sys,
                                      b->sys->strings.paths[si], &busHandle) != FMOD_OK)
            continue;
        array[n++] = busHandle;
    }
    *count = n;
    return FMOD_OK;
}

/* Real, from the VCAB chunks: LIST VCAS { LCNT, LIST VCA { VCAB } x N }, whose
 * body holds the vca:/ path GUID followed by the GUIDs of the buses it drives.
 * Master Bank defines all three of Celeste's VCAs (vca:/music, vca:/ui_sfx,
 * vca:/gameplay_sfx) and no other bank defines any. */
FMOD_RESULT FMOD_Studio_Bank_GetVCACount(FMOD_STUDIO_BANK *bank, int *count)
{
    FV_BankObj *b;
    unsigned int i, n = 0;
    FMOD_RESULT r = bank_of(bank, &b);
    if (r != FMOD_OK) return r;
    if (!count) return FMOD_ERR_INVALID_PARAM;
    if (!b->sys->haveStrings) return FMOD_ERR_EVENT_NOTFOUND;
    for (i = 0; i < b->bank->objectCount; i++) {
        if (b->bank->objects[i].kind != FV_OBJ_VCA) continue;
        if (obj_string_index(b->sys, b->bank, &b->bank->objects[i], "vca:", 4u) >= 0) n++;
    }
    *count = (int)n;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_Bank_GetVCAList(FMOD_STUDIO_BANK *bank, void **array,
                                       int capacity, int *count)
{
    FV_BankObj *b;
    unsigned int i;
    int n = 0;
    FMOD_RESULT r = bank_of(bank, &b);
    if (r != FMOD_OK) return r;
    if (!array || !count || capacity < 0) return FMOD_ERR_INVALID_PARAM;
    if (!b->sys->haveStrings) return FMOD_ERR_EVENT_NOTFOUND;
    for (i = 0; i < b->bank->objectCount; i++) {
        int si;
        void *vcaHandle = NULL;
        if (b->bank->objects[i].kind != FV_OBJ_VCA) continue;
        si = obj_string_index(b->sys, b->bank, &b->bank->objects[i], "vca:", 4u);
        if (si < 0) continue;
        if (n >= capacity) { *count = n; return FMOD_ERR_TRUNCATED; }
        if (FMOD_Studio_System_GetVCA((FMOD_STUDIO_SYSTEM *)b->sys,
                                      b->sys->strings.paths[si], &vcaHandle) != FMOD_OK)
            continue;
        array[n++] = vcaHandle;
    }
    *count = n;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_Bank_GetUserData(FMOD_STUDIO_BANK *studiosystem, void **userdata)
{
    FV_BankObj *b;
    FMOD_RESULT r = bank_of(studiosystem, &b);
    if (r != FMOD_OK) return r;
    if (!userdata) return FMOD_ERR_INVALID_PARAM;
    *userdata = b->userdata;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_Bank_SetUserData(FMOD_STUDIO_BANK *studiosystem, void *userdata)
{
    FV_BankObj *b;
    FMOD_RESULT r = bank_of(studiosystem, &b);
    if (r != FMOD_OK) return r;
    b->userdata = userdata;
    return FMOD_OK;
}

/* ------------------------------------------------------------------------- */
/* FMOD_Studio_EventDescription                                              */
/* ------------------------------------------------------------------------- */

FMOD_BOOL FMOD_Studio_EventDescription_IsValid(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription)
{
    FV_Desc *d;
    return desc_of(eventdescription, &d) == FMOD_OK;
}

FMOD_RESULT FMOD_Studio_EventDescription_GetID(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription,
                                              FMOD_GUID *id)
{
    FV_Desc *d;
    FMOD_RESULT r = desc_of(eventdescription, &d);
    if (r != FMOD_OK) return r;
    if (!id) return FMOD_ERR_INVALID_PARAM;
    *id = d->guid;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_EventDescription_GetPath(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription,
                                                char *path, int size, int *retrieved)
{
    FV_Desc *d;
    FMOD_RESULT r = desc_of(eventdescription, &d);
    if (r != FMOD_OK) return r;
    return out_string(d->path, path, size, retrieved);
}

FMOD_RESULT FMOD_Studio_EventDescription_GetParameterCount(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription,
                                                          int *count)
{
    FV_Desc *d;
    FMOD_RESULT r = desc_of(eventdescription, &d);
    if (r != FMOD_OK) return r;
    (void)count;
    /* The authored parameter list lives in the PRMB/CURV chunks bank.c leaves
     * opaque.  Reporting 0 would assert this event has no parameters, which is
     * false for most of Celeste's events. */
    return FMOD_ERR_UNIMPLEMENTED;
}

FMOD_RESULT FMOD_Studio_EventDescription_GetParameterByIndex(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription,
                                                            int index,
                                                            FMOD_STUDIO_PARAMETER_DESCRIPTION *parameter)
{
    FV_Desc *d;
    FMOD_RESULT r = desc_of(eventdescription, &d);
    if (r != FMOD_OK) return r;
    (void)index; (void)parameter;
    return FMOD_ERR_UNIMPLEMENTED;   /* see GetParameterCount */
}

FMOD_RESULT FMOD_Studio_EventDescription_GetParameter(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription,
                                                     const char *name,
                                                     FMOD_STUDIO_PARAMETER_DESCRIPTION *parameter)
{
    FV_Desc *d;
    FMOD_RESULT r = desc_of(eventdescription, &d);
    if (r != FMOD_OK) return r;
    (void)name; (void)parameter;
    return FMOD_ERR_UNIMPLEMENTED;   /* see GetParameterCount */
}

FMOD_RESULT FMOD_Studio_EventDescription_GetUserPropertyCount(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription,
                                                             int *count)
{
    FV_Desc *d;
    FMOD_RESULT r = desc_of(eventdescription, &d);
    if (r != FMOD_OK) return r;
    (void)count;
    return FMOD_ERR_UNIMPLEMENTED;   /* user properties are not decoded */
}

FMOD_RESULT FMOD_Studio_EventDescription_GetUserPropertyByIndex(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription,
                                                               int index,
                                                               FMOD_STUDIO_USER_PROPERTY *property)
{
    FV_Desc *d;
    FMOD_RESULT r = desc_of(eventdescription, &d);
    if (r != FMOD_OK) return r;
    (void)index; (void)property;
    return FMOD_ERR_UNIMPLEMENTED;
}

FMOD_RESULT FMOD_Studio_EventDescription_GetUserProperty(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription,
                                                        const char *name,
                                                        FMOD_STUDIO_USER_PROPERTY *property)
{
    FV_Desc *d;
    FMOD_RESULT r = desc_of(eventdescription, &d);
    if (r != FMOD_OK) return r;
    (void)name; (void)property;
    return FMOD_ERR_UNIMPLEMENTED;
}

FMOD_RESULT FMOD_Studio_EventDescription_GetLength(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription,
                                                 int *length)
{
    FV_Desc *d;
    FMOD_RESULT r = desc_of(eventdescription, &d);
    if (r != FMOD_OK) return r;
    (void)length;
    /* Timeline length, not sample length: the timeline is not decoded.  Handing
     * back the first wave's duration would be a different number wearing this
     * one's name. */
    return FMOD_ERR_UNIMPLEMENTED;
}

FMOD_RESULT FMOD_Studio_EventDescription_GetMinimumDistance(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription,
                                                           float *distance)
{
    FV_Desc *d;
    FMOD_RESULT r = desc_of(eventdescription, &d);
    if (r != FMOD_OK) return r;
    (void)distance;
    return FMOD_ERR_UNIMPLEMENTED;   /* authored rolloff is not decoded (docs 5) */
}

FMOD_RESULT FMOD_Studio_EventDescription_GetMaximumDistance(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription,
                                                           float *distance)
{
    FV_Desc *d;
    FMOD_RESULT r = desc_of(eventdescription, &d);
    if (r != FMOD_OK) return r;
    (void)distance;
    return FMOD_ERR_UNIMPLEMENTED;
}

FMOD_RESULT FMOD_Studio_EventDescription_GetSoundSize(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription,
                                                     float *size)
{
    FV_Desc *d;
    FMOD_RESULT r = desc_of(eventdescription, &d);
    if (r != FMOD_OK) return r;
    (void)size;
    return FMOD_ERR_UNIMPLEMENTED;
}

FMOD_RESULT FMOD_Studio_EventDescription_IsSnapshot(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription,
                                                   FMOD_BOOL *snapshot)
{
    FV_Desc *d;
    FMOD_RESULT r = desc_of(eventdescription, &d);
    if (r != FMOD_OK) return r;
    if (!snapshot) return FMOD_ERR_INVALID_PARAM;
    *snapshot = d->isSnapshot ? 1 : 0;   /* real: SNAB chunk / "snapshot:/" path */
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_EventDescription_IsOneshot(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription,
                                                  FMOD_BOOL *oneshot)
{
    FV_Desc *d;
    FMOD_RESULT r = desc_of(eventdescription, &d);
    if (r != FMOD_OK) return r;
    if (!oneshot) return FMOD_ERR_INVALID_PARAM;
    /* DEGRADED: derived from the same path heuristic as looping (path_loops()),
     * because the loop regions and sustain points that decide this are in the
     * timeline chunks bank.c does not decode.  SoundSource uses this to decide
     * whether to auto-release when the instance stops, so an over-eager "true"
     * only costs an early release of something already silent. */
    *oneshot = (d->isSnapshot || d->loops) ? 0 : 1;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_EventDescription_IsStream(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription,
                                                 FMOD_BOOL *isStream)
{
    FV_Desc *d;
    FMOD_RESULT r = desc_of(eventdescription, &d);
    if (r != FMOD_OK) return r;
    if (!isStream) return FMOD_ERR_INVALID_PARAM;
    /* NO-OP: fixed answer, and factually true of this implementation -- nothing
     * is ever resident, all playback streams and decodes from the bank on disk
     * (docs 4.2).  Not a guess about the authored data. */
    *isStream = 1;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_EventDescription_Is3D(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription,
                                             FMOD_BOOL *is3D)
{
    FV_Desc *d;
    FMOD_RESULT r = desc_of(eventdescription, &d);
    if (r != FMOD_OK) return r;
    if (!is3D) return FMOD_ERR_INVALID_PARAM;
    /* DEGRADED: the 3-D flag lives in the event's panner settings, which are not
     * decoded.  Answering "yes" for non-snapshot events is the useful side of
     * the guess: Celeste only ever supplies a position for world-space sounds
     * (Audio.CreateInstance's optional position, SoundSource on an entity), so a
     * false positive costs nothing while a false negative would flatten all
     * positional audio to dead centre. */
    *is3D = d->isSnapshot ? 0 : 1;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_EventDescription_HasCue(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription,
                                               FMOD_BOOL *cue)
{
    FV_Desc *d;
    FMOD_RESULT r = desc_of(eventdescription, &d);
    if (r != FMOD_OK) return r;
    (void)cue;
    /* Sustain points are a timeline feature and the timeline is not decoded. */
    return FMOD_ERR_UNIMPLEMENTED;
}

FMOD_RESULT FMOD_Studio_EventDescription_CreateInstance(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription,
                                                       void **instance)
{
    FV_Desc *d;
    FV_Inst *cell;
    FMOD_RESULT r = desc_of(eventdescription, &d);
    if (r != FMOD_OK) return r;
    if (!instance) return FMOD_ERR_INVALID_PARAM;
    *instance = NULL;
    cell = inst_new(d);
    if (!cell) return FMOD_ERR_MEMORY;
    *instance = cell;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_EventDescription_GetInstanceCount(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription,
                                                         int *count)
{
    FV_Desc *d;
    FMOD_RESULT r = desc_of(eventdescription, &d);
    if (r != FMOD_OK) return r;
    if (!count) return FMOD_ERR_INVALID_PARAM;
    *count = (int)d->instCount;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_EventDescription_GetInstanceList(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription,
                                                        void **array, int capacity,
                                                        int *count)
{
    FV_Desc *d;
    unsigned int i;
    int n = 0;
    FMOD_RESULT r = desc_of(eventdescription, &d);
    if (r != FMOD_OK) return r;
    if (!array || !count || capacity < 0) return FMOD_ERR_INVALID_PARAM;
    for (i = 0; i < d->instCount; i++) {
        if (n >= capacity) { *count = n; return FMOD_ERR_TRUNCATED; }
        array[n++] = d->inst[i];
    }
    *count = n;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_EventDescription_LoadSampleData(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription)
{
    FV_Desc *d;
    FMOD_RESULT r = desc_of(eventdescription, &d);
    if (r != FMOD_OK) return r;
    /* NO-OP: no residency, see Bank_LoadSampleData.  This one IS on Celeste's
     * real call path -- Audio.GetEventDescription calls it on every cache
     * miss -- and the return value is what the game checks, so it must be OK. */
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_EventDescription_UnloadSampleData(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription)
{
    FV_Desc *d;
    FMOD_RESULT r = desc_of(eventdescription, &d);
    if (r != FMOD_OK) return r;
    /* NO-OP: nothing was ever loaded.  See Bank_LoadSampleData. */
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_EventDescription_GetSampleLoadingState(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription,
                                                              FMOD_STUDIO_LOADING_STATE *state)
{
    FV_Desc *d;
    FMOD_RESULT r = desc_of(eventdescription, &d);
    if (r != FMOD_OK) return r;
    if (!state) return FMOD_ERR_INVALID_PARAM;
    /* NO-OP: fixed answer, "reachable" not "resident".  See Bank_* above. */
    *state = FMOD_STUDIO_LOADING_STATE_LOADED;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_EventDescription_ReleaseAllInstances(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription)
{
    FV_Desc *d;
    FMOD_RESULT r = desc_of(eventdescription, &d);
    if (r != FMOD_OK) return r;
    while (d->instCount) inst_destroy(d->inst[d->instCount - 1u]);
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_EventDescription_SetCallback(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription,
                                                    FMOD_STUDIO_EVENT_CALLBACK callback,
                                                    FMOD_STUDIO_EVENT_CALLBACK_TYPE callbackmask)
{
    FV_Desc *d;
    FMOD_RESULT r = desc_of(eventdescription, &d);
    if (r != FMOD_OK) return r;
    (void)callback; (void)callbackmask;
    /* Storing a callback that never fires is worse than refusing it: a caller
     * waiting for STOPPED, TIMELINE_MARKER or CREATE_PROGRAMMER_SOUND would wait
     * forever with no indication why. */
    return FMOD_ERR_UNIMPLEMENTED;
}

FMOD_RESULT FMOD_Studio_EventDescription_GetUserData(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription,
                                                    void **userdata)
{
    FV_Desc *d;
    FMOD_RESULT r = desc_of(eventdescription, &d);
    if (r != FMOD_OK) return r;
    if (!userdata) return FMOD_ERR_INVALID_PARAM;
    *userdata = d->userdata;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_EventDescription_SetUserData(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription,
                                                    void *userdata)
{
    FV_Desc *d;
    FMOD_RESULT r = desc_of(eventdescription, &d);
    if (r != FMOD_OK) return r;
    d->userdata = userdata;
    return FMOD_OK;
}

/* ------------------------------------------------------------------------- */
/* FMOD_Studio_EventInstance                                                 */
/* ------------------------------------------------------------------------- */

FMOD_BOOL FMOD_Studio_EventInstance_IsValid(FMOD_STUDIO_EVENTINSTANCE *_event)
{
    FV_InstBody *ib;
    return inst_of(_event, &ib) == FMOD_OK;
}

FMOD_RESULT FMOD_Studio_EventInstance_GetDescription(FMOD_STUDIO_EVENTINSTANCE *_event,
                                                   void **description)
{
    FV_InstBody *ib;
    FMOD_RESULT r = inst_of(_event, &ib);
    if (r != FMOD_OK) return r;
    if (!description) return FMOD_ERR_INVALID_PARAM;
    if (!ib->desc || ib->desc->magic != FV_M_DESC) return FMOD_ERR_INVALID_HANDLE;
    *description = ib->desc;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_EventInstance_GetVolume(FMOD_STUDIO_EVENTINSTANCE *_event,
                                               float *volume, float *finalvolume)
{
    FV_InstBody *ib;
    FMOD_RESULT r = inst_of(_event, &ib);
    if (r != FMOD_OK) return r;
    if (volume) *volume = ib->volume;
    if (finalvolume) {
        float g, pl, pr;
        int paused;
        inst_compute(ib, &g, &pl, &pr, &paused);
        *finalvolume = g;      /* volume x bus chain x VCA, as actually applied */
    }
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_EventInstance_SetVolume(FMOD_STUDIO_EVENTINSTANCE *_event,
                                               float volume)
{
    FV_InstBody *ib;
    FMOD_RESULT r = inst_of(_event, &ib);
    if (r != FMOD_OK) return r;
    ib->volume = volume;
    inst_apply(ib);
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_EventInstance_GetPitch(FMOD_STUDIO_EVENTINSTANCE *_event,
                                              float *pitch, float *finalpitch)
{
    FV_InstBody *ib;
    FMOD_RESULT r = inst_of(_event, &ib);
    if (r != FMOD_OK) return r;
    if (pitch) *pitch = ib->pitch;
    /* No bus or VCA pitch modifiers exist here, so final == own. */
    if (finalpitch) *finalpitch = ib->pitch;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_EventInstance_SetPitch(FMOD_STUDIO_EVENTINSTANCE *_event,
                                              float pitch)
{
    FV_InstBody *ib;
    FMOD_RESULT r = inst_of(_event, &ib);
    if (r != FMOD_OK) return r;
    if (pitch <= 0.0f) return FMOD_ERR_INVALID_PARAM;
    ib->pitch = pitch;
    /* Resampling pitch shift: it changes duration as well as pitch, where FMOD's
     * pitch parameter is a straight playback-rate multiplier -- which is the same
     * thing.  Real, not degraded. */
    inst_apply(ib);
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_EventInstance_Get3DAttributes(FMOD_STUDIO_EVENTINSTANCE *_event,
                                                     FMOD_STUDIO_3D_ATTRIBUTES *attributes)
{
    FV_InstBody *ib;
    FMOD_RESULT r = inst_of(_event, &ib);
    if (r != FMOD_OK) return r;
    if (!attributes) return FMOD_ERR_INVALID_PARAM;
    *attributes = ib->attr;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_EventInstance_Set3DAttributes(FMOD_STUDIO_EVENTINSTANCE *_event,
                                                     FMOD_STUDIO_3D_ATTRIBUTES *attributes)
{
    FV_InstBody *ib;
    FMOD_RESULT r = inst_of(_event, &ib);
    if (r != FMOD_OK) return r;
    if (!attributes) return FMOD_ERR_INVALID_PARAM;
    /* DEGRADED: stored in full and readable back, but only position.x reaches the
     * mixer, as a pan (see inst_pan()).  Velocity, orientation and distance
     * attenuation are not modelled. */
    ib->attr  = *attributes;
    ib->has3d = 1;
    inst_apply(ib);
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_EventInstance_GetListenerMask(FMOD_STUDIO_EVENTINSTANCE *_event,
                                                    unsigned int *mask)
{
    FV_InstBody *ib;
    FMOD_RESULT r = inst_of(_event, &ib);
    if (r != FMOD_OK) return r;
    if (!mask) return FMOD_ERR_INVALID_PARAM;
    *mask = ib->listenerMask;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_EventInstance_SetListenerMask(FMOD_STUDIO_EVENTINSTANCE *_event,
                                                    unsigned int mask)
{
    FV_InstBody *ib;
    FMOD_RESULT r = inst_of(_event, &ib);
    if (r != FMOD_OK) return r;
    /* DEGRADED: stored and readable back.  Only listener 0 is ever used, so a
     * mask that excludes listener 0 will not actually silence the event. */
    ib->listenerMask = mask;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_EventInstance_GetProperty(FMOD_STUDIO_EVENTINSTANCE *_event,
                                                 FMOD_STUDIO_EVENT_PROPERTY index,
                                                 float *value)
{
    FV_InstBody *ib;
    FMOD_RESULT r = inst_of(_event, &ib);
    if (r != FMOD_OK) return r;
    (void)index; (void)value;
    /* CHANNELPRIORITY needs voice stealing, SCHEDULE_DELAY/LOOKAHEAD need a
     * sample-accurate scheduler, MIN/MAXIMUM_DISTANCE need the authored rolloff.
     * None exists, so none is reported. */
    return FMOD_ERR_UNIMPLEMENTED;
}

FMOD_RESULT FMOD_Studio_EventInstance_SetProperty(FMOD_STUDIO_EVENTINSTANCE *_event,
                                                 FMOD_STUDIO_EVENT_PROPERTY index,
                                                 float value)
{
    FV_InstBody *ib;
    FMOD_RESULT r = inst_of(_event, &ib);
    if (r != FMOD_OK) return r;
    (void)index; (void)value;
    return FMOD_ERR_UNIMPLEMENTED;   /* see GetProperty */
}

FMOD_RESULT FMOD_Studio_EventInstance_GetReverbLevel(FMOD_STUDIO_EVENTINSTANCE *_event,
                                                    int index, float *level)
{
    FV_InstBody *ib;
    FMOD_RESULT r = inst_of(_event, &ib);
    if (r != FMOD_OK) return r;
    (void)index; (void)level;
    return FMOD_ERR_UNIMPLEMENTED;   /* no DSP graph, so no reverb sends */
}

FMOD_RESULT FMOD_Studio_EventInstance_SetReverbLevel(FMOD_STUDIO_EVENTINSTANCE *_event,
                                                    int index, float level)
{
    FV_InstBody *ib;
    FMOD_RESULT r = inst_of(_event, &ib);
    if (r != FMOD_OK) return r;
    (void)index; (void)level;
    return FMOD_ERR_UNIMPLEMENTED;
}

FMOD_RESULT FMOD_Studio_EventInstance_GetPaused(FMOD_STUDIO_EVENTINSTANCE *_event,
                                               FMOD_BOOL *paused)
{
    FV_InstBody *ib;
    FMOD_RESULT r = inst_of(_event, &ib);
    if (r != FMOD_OK) return r;
    if (!paused) return FMOD_ERR_INVALID_PARAM;
    /* The instance's own paused flag, not the bus's -- matching FMOD, where a
     * bus pause does not change the instance's property. */
    *paused = ib->paused ? 1 : 0;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_EventInstance_SetPaused(FMOD_STUDIO_EVENTINSTANCE *_event,
                                               FMOD_BOOL paused)
{
    FV_InstBody *ib;
    FMOD_RESULT r = inst_of(_event, &ib);
    if (r != FMOD_OK) return r;
    ib->paused = paused ? 1 : 0;
    inst_apply(ib);
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_EventInstance_Start(FMOD_STUDIO_EVENTINSTANCE *_event)
{
    FV_InstBody *ib;
    FMOD_RESULT r = inst_of(_event, &ib);
    if (r != FMOD_OK) return r;
    return inst_start(ib);
}

FMOD_RESULT FMOD_Studio_EventInstance_Stop(FMOD_STUDIO_EVENTINSTANCE *_event,
                                          FMOD_STUDIO_STOP_MODE mode)
{
    FV_InstBody *ib;
    FMOD_RESULT r = inst_of(_event, &ib);
    if (r != FMOD_OK) return r;
    /* ALLOWFADEOUT is a short mixer ramp, not the event's authored AHDSR
     * release -- the modulators that shape that are not decoded.  IMMEDIATE is
     * exact. */
    inst_stop(ib, mode == FMOD_STUDIO_STOP_MODE_IMMEDIATE);
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_EventInstance_GetTimelinePosition(FMOD_STUDIO_EVENTINSTANCE *_event,
                                                        int *position)
{
    FV_InstBody *ib;
    FMOD_RESULT r = inst_of(_event, &ib);
    if (r != FMOD_OK) return r;
    (void)position;
    /* There is no timeline: the decoder's position within one wave is a
     * different quantity and would be wrong for any multi-instrument event. */
    return FMOD_ERR_UNIMPLEMENTED;
}

FMOD_RESULT FMOD_Studio_EventInstance_SetTimelinePosition(FMOD_STUDIO_EVENTINSTANCE *_event,
                                                        int position)
{
    FV_InstBody *ib;
    FMOD_RESULT r = inst_of(_event, &ib);
    if (r != FMOD_OK) return r;
    (void)position;
    return FMOD_ERR_UNIMPLEMENTED;
}

FMOD_RESULT FMOD_Studio_EventInstance_GetPlaybackState(FMOD_STUDIO_EVENTINSTANCE *_event,
                                                      FMOD_STUDIO_PLAYBACK_STATE *state)
{
    FV_InstBody *ib;
    FMOD_RESULT r = inst_of(_event, &ib);
    if (r != FMOD_OK) return r;
    if (!state) return FMOD_ERR_INVALID_PARAM;
    *state = inst_state(ib);
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_EventInstance_GetChannelGroup(FMOD_STUDIO_EVENTINSTANCE *_event,
                                                     void **group)
{
    FV_InstBody *ib;
    FMOD_RESULT r = inst_of(_event, &ib);
    if (r != FMOD_OK) return r;
    if (group) *group = NULL;
    /* A ChannelGroup is a core object and the core API is not implemented; every
     * FMOD_ChannelGroup_* entry point would refuse the handle anyway. */
    return FMOD_ERR_UNIMPLEMENTED;
}

FMOD_RESULT FMOD_Studio_EventInstance_Release(FMOD_STUDIO_EVENTINSTANCE *_event)
{
    FV_InstBody *ib;
    FMOD_RESULT r = inst_of(_event, &ib);
    if (r != FMOD_OK) return r;
    /* FMOD semantics: mark for destruction, destroy once it has stopped.  Celeste
     * relies on this for fire-and-forget (Audio.Play does start() then release()
     * and the sound still plays to the end).  sys_reap() does the destroying. */
    ib->wantRelease = 1;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_EventInstance_IsVirtual(FMOD_STUDIO_EVENTINSTANCE *_event,
                                               FMOD_BOOL *virtualstate)
{
    FV_InstBody *ib;
    FMOD_RESULT r = inst_of(_event, &ib);
    if (r != FMOD_OK) return r;
    if (!virtualstate) return FMOD_ERR_INVALID_PARAM;
    /* NO-OP: fixed answer, and factually true -- the mixer has no virtual-voice
     * tier at all.  A voice either holds a slot and is audible, or it was never
     * started (fv_mixer_start refuses rather than virtualising). */
    *virtualstate = 0;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_EventInstance_GetParameter(FMOD_STUDIO_EVENTINSTANCE *_event,
                                                  const char *name, void **parameter)
{
    FV_InstBody *ib;
    FMOD_RESULT r = inst_of(_event, &ib);
    if (r != FMOD_OK) return r;
    (void)name;
    if (parameter) *parameter = NULL;
    /* A ParameterInstance handle would have to outlive nothing in particular and
     * describe an authored parameter we cannot read.  Refused rather than faked;
     * SetParameterValue/GetParameterValue by name do work. */
    return FMOD_ERR_UNIMPLEMENTED;
}

FMOD_RESULT FMOD_Studio_EventInstance_GetParameterByIndex(FMOD_STUDIO_EVENTINSTANCE *_event,
                                                         int index, void **parameter)
{
    FV_InstBody *ib;
    FMOD_RESULT r = inst_of(_event, &ib);
    if (r != FMOD_OK) return r;
    (void)index;
    if (parameter) *parameter = NULL;
    return FMOD_ERR_UNIMPLEMENTED;
}

FMOD_RESULT FMOD_Studio_EventInstance_GetParameterCount(FMOD_STUDIO_EVENTINSTANCE *_event,
                                                       int *count)
{
    FV_InstBody *ib;
    FMOD_RESULT r = inst_of(_event, &ib);
    if (r != FMOD_OK) return r;
    (void)count;
    /* This is the event's authored parameter count, not the number of names the
     * game happens to have set on this instance. */
    return FMOD_ERR_UNIMPLEMENTED;
}

FMOD_RESULT FMOD_Studio_EventInstance_GetParameterValue(FMOD_STUDIO_EVENTINSTANCE *_event,
                                                       const char *name, float *value,
                                                       float *finalvalue)
{
    FV_InstBody *ib;
    FV_Param *p;
    FMOD_RESULT r = inst_of(_event, &ib);
    if (r != FMOD_OK) return r;
    if (!name) return FMOD_ERR_INVALID_PARAM;
    p = param_find(ib, name);
    if (!p) return FMOD_ERR_EVENT_NOTFOUND;
    if (value) *value = p->value;
    /* No automation and no modulators, so the final value is the set value. */
    if (finalvalue) *finalvalue = p->value;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_EventInstance_SetParameterValue(FMOD_STUDIO_EVENTINSTANCE *_event,
                                                       const char *name, float value)
{
    FV_InstBody *ib;
    FMOD_RESULT r = inst_of(_event, &ib);
    if (r != FMOD_OK) return r;
    return param_set(ib, name, value);
}

FMOD_RESULT FMOD_Studio_EventInstance_GetParameterValueByIndex(FMOD_STUDIO_EVENTINSTANCE *_event,
                                                              int index, float *value,
                                                              float *finalvalue)
{
    FV_InstBody *ib;
    FMOD_RESULT r = inst_of(_event, &ib);
    if (r != FMOD_OK) return r;
    (void)index; (void)value; (void)finalvalue;
    /* Index space is the event's authored parameter order, which is not decoded;
     * the insertion order of names this instance has seen is a different thing. */
    return FMOD_ERR_UNIMPLEMENTED;
}

FMOD_RESULT FMOD_Studio_EventInstance_SetParameterValueByIndex(FMOD_STUDIO_EVENTINSTANCE *_event,
                                                              int index, float value)
{
    FV_InstBody *ib;
    FMOD_RESULT r = inst_of(_event, &ib);
    if (r != FMOD_OK) return r;
    (void)index; (void)value;
    return FMOD_ERR_UNIMPLEMENTED;
}

FMOD_RESULT FMOD_Studio_EventInstance_SetParameterValuesByIndices(FMOD_STUDIO_EVENTINSTANCE *_event,
                                                                 int *indices, float *values,
                                                                 int count)
{
    FV_InstBody *ib;
    FMOD_RESULT r = inst_of(_event, &ib);
    if (r != FMOD_OK) return r;
    (void)indices; (void)values; (void)count;
    return FMOD_ERR_UNIMPLEMENTED;   /* see SetParameterValueByIndex */
}

FMOD_RESULT FMOD_Studio_EventInstance_TriggerCue(FMOD_STUDIO_EVENTINSTANCE *_event)
{
    FV_InstBody *ib;
    FMOD_RESULT r = inst_of(_event, &ib);
    if (r != FMOD_OK) return r;
    /* DEGRADED: accepted and counted so CS00_Ending's release of the prologue
     * music's sustain point does not fail, but there is no sustain point to
     * release -- the timeline is not decoded, so the music was never waiting. */
    ib->cueCount++;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_EventInstance_SetCallback(FMOD_STUDIO_EVENTINSTANCE *_event,
                                                 FMOD_STUDIO_EVENT_CALLBACK callback,
                                                 FMOD_STUDIO_EVENT_CALLBACK_TYPE callbackmask)
{
    FV_InstBody *ib;
    FMOD_RESULT r = inst_of(_event, &ib);
    if (r != FMOD_OK) return r;
    (void)callback; (void)callbackmask;
    return FMOD_ERR_UNIMPLEMENTED;   /* see EventDescription_SetCallback */
}

FMOD_RESULT FMOD_Studio_EventInstance_GetUserData(FMOD_STUDIO_EVENTINSTANCE *_event,
                                                 void **userdata)
{
    FV_InstBody *ib;
    FMOD_RESULT r = inst_of(_event, &ib);
    if (r != FMOD_OK) return r;
    if (!userdata) return FMOD_ERR_INVALID_PARAM;
    *userdata = ib->userdata;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_EventInstance_SetUserData(FMOD_STUDIO_EVENTINSTANCE *_event,
                                                 void *userdata)
{
    FV_InstBody *ib;
    FMOD_RESULT r = inst_of(_event, &ib);
    if (r != FMOD_OK) return r;
    ib->userdata = userdata;
    return FMOD_OK;
}

/* ------------------------------------------------------------------------- */
/* FMOD_Studio_ParameterInstance                                             */
/*                                                                           */
/* There is no way to obtain a valid handle (EventInstance_GetParameter* both  */
/* refuse), so every one of these refuses too.  Celeste never calls them.      */
/* ------------------------------------------------------------------------- */

FMOD_BOOL FMOD_Studio_ParameterInstance_IsValid(FMOD_STUDIO_PARAMETERINSTANCE *parameter)
{
    (void)parameter;
    return 0;
}

FMOD_RESULT FMOD_Studio_ParameterInstance_GetDescription(FMOD_STUDIO_PARAMETERINSTANCE *parameter,
                                                        FMOD_STUDIO_PARAMETER_DESCRIPTION *description)
{
    (void)parameter; (void)description;
    return FMOD_ERR_UNIMPLEMENTED;
}

FMOD_RESULT FMOD_Studio_ParameterInstance_GetValue(FMOD_STUDIO_PARAMETERINSTANCE *parameter,
                                                   float *value)
{
    (void)parameter; (void)value;
    return FMOD_ERR_UNIMPLEMENTED;
}

FMOD_RESULT FMOD_Studio_ParameterInstance_SetValue(FMOD_STUDIO_PARAMETERINSTANCE *parameter,
                                                   float value)
{
    (void)parameter; (void)value;
    return FMOD_ERR_UNIMPLEMENTED;
}

/* ------------------------------------------------------------------------- */
/* FMOD_Studio_Bus                                                           */
/* ------------------------------------------------------------------------- */

FMOD_BOOL FMOD_Studio_Bus_IsValid(FMOD_STUDIO_BUS *bus)
{
    FV_BusObj *b;
    return bus_of(bus, &b) == FMOD_OK;
}

FMOD_RESULT FMOD_Studio_Bus_GetID(FMOD_STUDIO_BUS *bus, FMOD_GUID *id)
{
    FV_BusObj *b;
    FMOD_RESULT r = bus_of(bus, &b);
    if (r != FMOD_OK) return r;
    if (!id) return FMOD_ERR_INVALID_PARAM;
    if (!b->haveGuid) return FMOD_ERR_EVENT_NOTFOUND;
    *id = b->guid;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_Bus_GetPath(FMOD_STUDIO_BUS *bus, char *path, int size,
                                   int *retrieved)
{
    FV_BusObj *b;
    FMOD_RESULT r = bus_of(bus, &b);
    if (r != FMOD_OK) return r;
    return out_string(b->path, path, size, retrieved);
}

FMOD_RESULT FMOD_Studio_Bus_GetVolume(FMOD_STUDIO_BUS *bus, float *volume,
                                     float *finalvolume)
{
    FV_BusObj *b;
    FMOD_RESULT r = bus_of(bus, &b);
    if (r != FMOD_OK) return r;
    if (volume) *volume = b->volume;
    if (finalvolume) {
        int muted = 0, paused = 0;
        /* The product of this bus's own chain, exactly as route_gain() applies it
         * to an instance sitting on this bus. */
        *finalvolume = route_gain(b->sys, b->path, &muted, &paused);
        if (muted) *finalvolume = 0.0f;
    }
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_Bus_SetVolume(FMOD_STUDIO_BUS *bus, float volume)
{
    FV_BusObj *b;
    FMOD_RESULT r = bus_of(bus, &b);
    if (r != FMOD_OK) return r;
    b->volume = volume;
    sys_reapply(b->sys);
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_Bus_GetPaused(FMOD_STUDIO_BUS *bus, FMOD_BOOL *paused)
{
    FV_BusObj *b;
    FMOD_RESULT r = bus_of(bus, &b);
    if (r != FMOD_OK) return r;
    if (!paused) return FMOD_ERR_INVALID_PARAM;
    *paused = b->paused ? 1 : 0;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_Bus_SetPaused(FMOD_STUDIO_BUS *bus, FMOD_BOOL paused)
{
    FV_BusObj *b;
    FMOD_RESULT r = bus_of(bus, &b);
    if (r != FMOD_OK) return r;
    /* Real: reaches every live voice whose event routes to this bus or one below
     * it, without touching the instances' own paused property. */
    b->paused = paused ? 1 : 0;
    sys_reapply(b->sys);
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_Bus_GetMute(FMOD_STUDIO_BUS *bus, FMOD_BOOL *mute)
{
    FV_BusObj *b;
    FMOD_RESULT r = bus_of(bus, &b);
    if (r != FMOD_OK) return r;
    if (!mute) return FMOD_ERR_INVALID_PARAM;
    *mute = b->mute ? 1 : 0;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_Bus_SetMute(FMOD_STUDIO_BUS *bus, FMOD_BOOL mute)
{
    FV_BusObj *b;
    FMOD_RESULT r = bus_of(bus, &b);
    if (r != FMOD_OK) return r;
    b->mute = mute ? 1 : 0;
    sys_reapply(b->sys);
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_Bus_StopAllEvents(FMOD_STUDIO_BUS *bus,
                                         FMOD_STUDIO_STOP_MODE mode)
{
    FV_BusObj *b;
    FV_System *s;
    unsigned int di, i;
    FMOD_RESULT r = bus_of(bus, &b);
    if (r != FMOD_OK) return r;
    s = b->sys;
    for (di = 0; di < s->descCount; di++) {
        FV_Desc *d = s->descs[di];
        if (d->magic != FV_M_DESC) continue;
        if (!bus_covers(b->path, d->busPath)) continue;
        for (i = 0; i < d->instCount; i++)
            if (d->inst[i]->b)
                inst_stop(d->inst[i]->b, mode == FMOD_STUDIO_STOP_MODE_IMMEDIATE);
    }
    /* Events whose output bus never resolved (see desc_create) are not reached;
     * that is the one gap, and it is counted rather than hidden. */
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_Bus_LockChannelGroup(FMOD_STUDIO_BUS *bus)
{
    FV_BusObj *b;
    FMOD_RESULT r = bus_of(bus, &b);
    if (r != FMOD_OK) return r;
    return FMOD_ERR_UNIMPLEMENTED;   /* no core ChannelGroup to lock */
}

FMOD_RESULT FMOD_Studio_Bus_UnlockChannelGroup(FMOD_STUDIO_BUS *bus)
{
    FV_BusObj *b;
    FMOD_RESULT r = bus_of(bus, &b);
    if (r != FMOD_OK) return r;
    return FMOD_ERR_UNIMPLEMENTED;
}

FMOD_RESULT FMOD_Studio_Bus_GetChannelGroup(FMOD_STUDIO_BUS *bus, void **group)
{
    FV_BusObj *b;
    FMOD_RESULT r = bus_of(bus, &b);
    if (r != FMOD_OK) return r;
    if (group) *group = NULL;
    return FMOD_ERR_UNIMPLEMENTED;
}

/* ------------------------------------------------------------------------- */
/* FMOD_Studio_VCA                                                           */
/* ------------------------------------------------------------------------- */

FMOD_BOOL FMOD_Studio_VCA_IsValid(FMOD_STUDIO_VCA *vca)
{
    FV_VcaObj *v;
    return vca_of(vca, &v) == FMOD_OK;
}

FMOD_RESULT FMOD_Studio_VCA_GetID(FMOD_STUDIO_VCA *vca, FMOD_GUID *id)
{
    FV_VcaObj *v;
    FMOD_RESULT r = vca_of(vca, &v);
    if (r != FMOD_OK) return r;
    if (!id) return FMOD_ERR_INVALID_PARAM;
    if (!v->haveGuid) return FMOD_ERR_EVENT_NOTFOUND;
    *id = v->guid;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_VCA_GetPath(FMOD_STUDIO_VCA *vca, char *path, int size,
                                   int *retrieved)
{
    FV_VcaObj *v;
    FMOD_RESULT r = vca_of(vca, &v);
    if (r != FMOD_OK) return r;
    return out_string(v->path, path, size, retrieved);
}

FMOD_RESULT FMOD_Studio_VCA_GetVolume(FMOD_STUDIO_VCA *vca, float *volume,
                                     float *finalvolume)
{
    FV_VcaObj *v;
    FMOD_RESULT r = vca_of(vca, &v);
    if (r != FMOD_OK) return r;
    if (volume) *volume = v->volume;
    /* No VCA nesting is modelled, so final == own.  Celeste reads `volume`. */
    if (finalvolume) *finalvolume = v->volume;
    return FMOD_OK;
}

FMOD_RESULT FMOD_Studio_VCA_SetVolume(FMOD_STUDIO_VCA *vca, float value)
{
    FV_VcaObj *v;
    FMOD_RESULT r = vca_of(vca, &v);
    if (r != FMOD_OK) return r;
    v->volume = value;
    sys_reapply(v->sys);
    return FMOD_OK;
}

/* ------------------------------------------------------------------------- */
/* FMOD_Studio_CommandReplay                                                 */
/*                                                                           */
/* Command capture and replay are a profiling/debug facility: they need every   */
/* API call to be journalled with a stable handle-to-index mapping.  Nothing    */
/* here does that, LoadCommandReplay refuses, and so no valid handle can exist. */
/* ------------------------------------------------------------------------- */

FMOD_BOOL FMOD_Studio_CommandReplay_IsValid(FMOD_STUDIO_COMMANDREPLAY *replay)
{
    (void)replay;
    return 0;
}

#define FV_CR_STUB0(fn) \
    FMOD_RESULT fn(FMOD_STUDIO_COMMANDREPLAY *replay) \
    { (void)replay; return FMOD_ERR_UNIMPLEMENTED; }

FV_CR_STUB0(FMOD_Studio_CommandReplay_Start)
FV_CR_STUB0(FMOD_Studio_CommandReplay_Stop)
FV_CR_STUB0(FMOD_Studio_CommandReplay_Release)

FMOD_RESULT FMOD_Studio_CommandReplay_GetSystem(FMOD_STUDIO_COMMANDREPLAY *replay,
                                               void **system)
{
    (void)replay;
    if (system) *system = NULL;
    return FMOD_ERR_UNIMPLEMENTED;
}
FMOD_RESULT FMOD_Studio_CommandReplay_GetLength(FMOD_STUDIO_COMMANDREPLAY *replay,
                                               float *totalTime)
{
    (void)replay; (void)totalTime;
    return FMOD_ERR_UNIMPLEMENTED;
}
FMOD_RESULT FMOD_Studio_CommandReplay_GetCommandCount(FMOD_STUDIO_COMMANDREPLAY *replay,
                                                     int *count)
{
    (void)replay; (void)count;
    return FMOD_ERR_UNIMPLEMENTED;
}
FMOD_RESULT FMOD_Studio_CommandReplay_GetCommandInfo(FMOD_STUDIO_COMMANDREPLAY *replay,
                                                    int commandIndex,
                                                    FMOD_STUDIO_COMMAND_INFO *info)
{
    (void)replay; (void)commandIndex; (void)info;
    return FMOD_ERR_UNIMPLEMENTED;
}
FMOD_RESULT FMOD_Studio_CommandReplay_GetCommandString(FMOD_STUDIO_COMMANDREPLAY *replay,
                                                      int commandIndex,
                                                      char *description, int capacity)
{
    (void)replay; (void)commandIndex; (void)description; (void)capacity;
    return FMOD_ERR_UNIMPLEMENTED;
}
FMOD_RESULT FMOD_Studio_CommandReplay_GetCommandAtTime(FMOD_STUDIO_COMMANDREPLAY *replay,
                                                      float time, int *commandIndex)
{
    (void)replay; (void)time; (void)commandIndex;
    return FMOD_ERR_UNIMPLEMENTED;
}
FMOD_RESULT FMOD_Studio_CommandReplay_SetBankPath(FMOD_STUDIO_COMMANDREPLAY *replay,
                                                 const char *bankPath)
{
    (void)replay; (void)bankPath;
    return FMOD_ERR_UNIMPLEMENTED;
}
FMOD_RESULT FMOD_Studio_CommandReplay_SeekToTime(FMOD_STUDIO_COMMANDREPLAY *replay,
                                                float time)
{
    (void)replay; (void)time;
    return FMOD_ERR_UNIMPLEMENTED;
}
FMOD_RESULT FMOD_Studio_CommandReplay_SeekToCommand(FMOD_STUDIO_COMMANDREPLAY *replay,
                                                   int commandIndex)
{
    (void)replay; (void)commandIndex;
    return FMOD_ERR_UNIMPLEMENTED;
}
FMOD_RESULT FMOD_Studio_CommandReplay_GetPaused(FMOD_STUDIO_COMMANDREPLAY *replay,
                                               FMOD_BOOL *paused)
{
    (void)replay; (void)paused;
    return FMOD_ERR_UNIMPLEMENTED;
}
FMOD_RESULT FMOD_Studio_CommandReplay_SetPaused(FMOD_STUDIO_COMMANDREPLAY *replay,
                                               FMOD_BOOL paused)
{
    (void)replay; (void)paused;
    return FMOD_ERR_UNIMPLEMENTED;
}
FMOD_RESULT FMOD_Studio_CommandReplay_GetPlaybackState(FMOD_STUDIO_COMMANDREPLAY *replay,
                                                      FMOD_STUDIO_PLAYBACK_STATE *state)
{
    (void)replay; (void)state;
    return FMOD_ERR_UNIMPLEMENTED;
}
FMOD_RESULT FMOD_Studio_CommandReplay_GetCurrentCommand(FMOD_STUDIO_COMMANDREPLAY *replay,
                                                       int *commandIndex,
                                                       float *currentTime)
{
    (void)replay; (void)commandIndex; (void)currentTime;
    return FMOD_ERR_UNIMPLEMENTED;
}
FMOD_RESULT FMOD_Studio_CommandReplay_SetFrameCallback(FMOD_STUDIO_COMMANDREPLAY *replay,
                                                      FMOD_STUDIO_COMMANDREPLAY_FRAME_CALLBACK callback)
{
    (void)replay; (void)callback;
    return FMOD_ERR_UNIMPLEMENTED;
}
FMOD_RESULT FMOD_Studio_CommandReplay_SetLoadBankCallback(FMOD_STUDIO_COMMANDREPLAY *replay,
                                                         FMOD_STUDIO_COMMANDREPLAY_LOAD_BANK_CALLBACK callback)
{
    (void)replay; (void)callback;
    return FMOD_ERR_UNIMPLEMENTED;
}
FMOD_RESULT FMOD_Studio_CommandReplay_SetCreateInstanceCallback(FMOD_STUDIO_COMMANDREPLAY *replay,
                                                               FMOD_STUDIO_COMMANDREPLAY_CREATE_INSTANCE_CALLBACK callback)
{
    (void)replay; (void)callback;
    return FMOD_ERR_UNIMPLEMENTED;
}
FMOD_RESULT FMOD_Studio_CommandReplay_GetUserData(FMOD_STUDIO_COMMANDREPLAY *replay,
                                                 void **userdata)
{
    (void)replay;
    if (userdata) *userdata = NULL;
    return FMOD_ERR_UNIMPLEMENTED;
}
FMOD_RESULT FMOD_Studio_CommandReplay_SetUserData(FMOD_STUDIO_COMMANDREPLAY *replay,
                                                 void *userdata)
{
    (void)replay; (void)userdata;
    return FMOD_ERR_UNIMPLEMENTED;
}

/* ------------------------------------------------------------------------- */
/* fmodvita extensions (not part of the FMOD ABI)                            */
/* ------------------------------------------------------------------------- */

FMOD_RESULT FMODVita_RegisterVorbisSetup(unsigned int crc32,
                                        const void *setup_packet,
                                        unsigned int setup_len,
                                        int blocksize_short,
                                        int blocksize_long)
{
    if (!setup_packet || setup_len < 7u) return FMOD_ERR_INVALID_PARAM;
    return fsb5_register_vorbis_setup(crc32, setup_packet, setup_len,
                                      blocksize_short, blocksize_long);
}

FMOD_RESULT FMODVita_LoadVorbisSetupFile(const char *path)
{
    return fv_load_vorbis_setup_file(path);
}
