/* host_bank_test.c -- host-side validation harness for the layers of fmodvita
 * that are pure data parsing: bank.c (RIFF 'FEV ', STDT string table, GUID
 * reference graph), fsb5.c (FSB5 container, sample table, Vorbis setup lookup)
 * and vorbis_setup.c (the FVVS sidecar reader).
 *
 * Those three files touch nothing Vita-specific -- their only I/O is through
 * util.c's open/read/lseek wrappers -- so they can be compiled and run against
 * the user's real .bank files on a desktop.  That is the only way to check the
 * reverse-engineered container work without hardware, and it is where the
 * numbers quoted in docs/fmod-abi.md 6.2/6.3/6.4 come from.
 *
 * mixer.c, core_api.c and studio_api.c are NOT built here: they need
 * psp2/audioout.h and pthreads.  This harness therefore proves the parsing is
 * right, not that the ABI layer behaves -- do not read more into a pass than
 * that.
 *
 * Build and run with test/run-host-test.sh.  Nothing here ships to the device.
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bank.h"
#include "fsb5.h"
#include "fmodvita_internal.h"

static int g_fail;

static void ok(int cond, const char *what, ...)
{
    va_list ap;
    va_start(ap, what);
    printf(cond ? "  ok   : " : "  FAIL : ");
    vprintf(what, ap);
    printf("\n");
    va_end(ap);
    if (!cond) g_fail++;
}

/* The ABI only ever exposes an event description for an object that has a path
 * in the string table (System_GetEvent, Bank_GetEventList).  bank.c's
 * FV_EventInfo table also includes the pathless SNAB bodies that back each
 * snapshot -- see docs/fmod-abi.md 6.4.
 *
 * `withWaves` and friends are regression locks: they pin the current numbers so
 * a change that alters them has to be deliberate.  They are NOT correctness
 * oracles, and an earlier version of this file mistook them for one -- it
 * hard-coded sfx.bank's withWaves at 374 when 132 of its events were failing to
 * resolve, which blessed the bug as the expected answer.  The oracles are the
 * two checks below that do not mention a fitted number:
 *
 *   - every non-snapshot description resolves an output bus (count must be 0);
 *   - every FSB5 sample is referenced by at least one event.
 *
 * The second is what catches a hole in the event->wave graph walk. Measured
 * against the body-only scan that bug lived in, coverage was 60.0 / 61.3 / 61.6
 * / 100 / 100 / 58.4 % per bank; it is 100% in all six now.  Any future
 * regression in the walk drops it below 100 and fails here. */
typedef struct {
    const char  *name;
    unsigned int exposed, events, snapshots, withWaves, samples;
    /* Non-snapshot events that genuinely carry no wave, verified individually:
     * they reach only snapshots and/or nested events.  Named, not just counted,
     * so a NEW silent event cannot hide inside a tolerance. */
    const char  *silentOk[4];
} BankExpect;

static void check_bank(const char *dir, const FV_StringTable *st,
                       const BankExpect *e, FV_Bank **keep)
{
    char path[1024];
    FV_Bank *b = NULL;
    unsigned int i, j, exposed = 0, ev = 0, snap = 0, waves = 0;
    unsigned int nobusEvents = 0, nobusSnapshots = 0, unexpectedSilent = 0;
    unsigned int nExpectSilent = 0, referenced = 0;
    unsigned char *seen = NULL;

    snprintf(path, sizeof(path), "%s/%s.bank", dir, e->name);
    if (fv_bank_open(path, st, &b) != FMOD_OK) {
        ok(0, "%s.bank: fv_bank_open", e->name);
        return;
    }
    while (nExpectSilent < 4u && e->silentOk[nExpectSilent]) nExpectSilent++;
    if (b->haveFsb && b->fsb.numSamples)
        seen = (unsigned char *)calloc(b->fsb.numSamples, 1u);

    for (i = 0; i < b->eventCount; i++) {
        FV_EventInfo *info = &b->events[i];
        const char *q;
        int isSnap;
        if (info->stringIndex < 0) continue;      /* not addressable via the ABI */
        q = st->paths[info->stringIndex];
        isSnap = (strncmp(q, "snapshot:", 9) == 0);
        exposed++;
        if (isSnap) snap++; else ev++;
        if (info->waveCount) waves++;
        /* A snapshot legitimately has no output bus of its own; an audible event
         * must have one or Bus_SetPaused/SetMute and VCA volume cannot reach it.
         * Splitting the two is the point: the previous version of this check
         * asserted `nobus <= snapshots`, which passes whether the bus-less
         * descriptions are snapshots or audible events, so it could not detect
         * the condition its own message named. */
        if (info->busStringIndex < 0) { if (isSnap) nobusSnapshots++; else nobusEvents++; }
        if (!isSnap && info->waveCount == 0u) {
            int allowed = 0;
            for (j = 0; j < nExpectSilent; j++)
                if (strcmp(q, e->silentOk[j]) == 0) { allowed = 1; break; }
            if (!allowed) {
                unexpectedSilent++;
                printf("         unexpectedly silent: %s\n", q);
            }
        }
        if (seen)
            for (j = 0; j < info->waveCount; j++)
                if (info->waves[j] < b->fsb.numSamples) seen[info->waves[j]] = 1u;
    }
    if (seen)
        for (j = 0; j < b->fsb.numSamples; j++) if (seen[j]) referenced++;

    ok(exposed == e->exposed, "%s.bank: %u addressable descriptions (got %u)",
       e->name, e->exposed, exposed);
    ok(ev == e->events && snap == e->snapshots,
       "%s.bank: %u events + %u snapshots (got %u + %u)",
       e->name, e->events, e->snapshots, ev, snap);
    ok(waves == e->withWaves, "%s.bank: %u resolve to at least one wave (got %u)",
       e->name, e->withWaves, waves);
    ok(b->haveFsb && b->fsb.numSamples == e->samples,
       "%s.bank: FSB5 has %u samples (got %u)",
       e->name, e->samples, b->haveFsb ? b->fsb.numSamples : 0u);

    /* ---- oracle 1: audio routing reaches every audible event ------------ */
    ok(nobusEvents == 0u,
       "%s.bank: every non-snapshot description resolves an output bus "
       "(%u audible events without one; %u of %u snapshots also have none, "
       "which is allowed)", e->name, nobusEvents, nobusSnapshots, snap);

    /* ---- oracle 2: no content is orphaned by the graph walk ------------- */
    ok(seen != NULL && referenced == b->fsb.numSamples,
       "%s.bank: every FSB5 sample is reachable from some event "
       "(%u of %u referenced)", e->name, referenced,
       b->haveFsb ? b->fsb.numSamples : 0u);
    ok(unexpectedSilent == 0u,
       "%s.bank: no event resolves to zero waves except the %u known wave-less "
       "ones (%u unexpected)", e->name, nExpectSilent, unexpectedSilent);

    free(seen);
    if (keep) *keep = b; else fv_bank_close(b);
}

/* Resolves an event path and checks the FSB5 samples it maps to.
 *
 * When `expectSampleSubstr` is given, EVERY resolved wave's name must contain
 * it, not just the first.  Checking only waves[0] would pass an over-connected
 * graph that had picked up another event's samples -- which is the failure mode
 * on the other side of the reference-scan fix, so it has to be tested for.
 * `expectSampleSubstr == NULL` asserts the opposite: that the event resolves to
 * no wave at all. */
static void check_event(FV_Bank *b, const FV_StringTable *st, const char *path,
                        const char *expectSampleSubstr)
{
    int si = fv_strings_find_path(st, path);
    int ei;
    if (si < 0) { ok(0, "'%s' is not in the string table", path); return; }
    ei = fv_bank_find_event(b, si);
    if (ei < 0) { ok(0, "'%s' is not defined by this bank", path); return; }
    if (b->events[ei].waveCount == 0u) {
        ok(expectSampleSubstr == NULL, "'%s' resolves to no wave", path);
        return;
    }
    if (!expectSampleSubstr) {
        ok(0, "'%s' was expected to resolve to no wave, but got %u",
           path, b->events[ei].waveCount);
        return;
    }
    {
        unsigned int j, bad = 0, first = b->events[ei].waves[0];
        const char *badName = NULL;
        for (j = 0; j < b->events[ei].waveCount; j++) {
            unsigned int w = b->events[ei].waves[j];
            const char *nm = (b->haveFsb && w < b->fsb.numSamples &&
                              b->fsb.samples[w].name)
                             ? b->fsb.samples[w].name : "(unnamed)";
            if (!strstr(nm, expectSampleSubstr)) { bad++; if (!badName) badName = nm; }
        }
        ok(bad == 0u,
           "'%s' -> %u wave(s), all named '*%s*' (first is subsound %u '%s'"
           "%s%s)", path, b->events[ei].waveCount, expectSampleSubstr, first,
           (b->haveFsb && first < b->fsb.numSamples && b->fsb.samples[first].name)
               ? b->fsb.samples[first].name : "(unnamed)",
           bad ? "; MISMATCH e.g. " : "", bad ? badName : "");
    }
}

int main(int argc, char **argv)
{
    const char *dir;
    char path[1024];
    FV_StringTable st;
    FV_Bank *master = NULL, *strings = NULL, *ui = NULL, *music = NULL;
    const unsigned char *stdt;
    unsigned int stdtSize = 0;
    unsigned int i;

    if (argc < 2) {
        fprintf(stderr, "usage: %s <dir containing Master Bank.bank>\n", argv[0]);
        return 2;
    }
    dir = argv[1];
    memset(&st, 0, sizeof(st));

    /* ---- 1. the strings bank and its STDT trie ------------------------- */
    printf("[1] Master Bank.strings.bank -> STDT string table\n");
    snprintf(path, sizeof(path), "%s/Master Bank.strings.bank", dir);
    if (fv_bank_open(path, NULL, &strings) != FMOD_OK) {
        ok(0, "fv_bank_open('%s')", path);
        return 1;
    }
    stdt = fv_bank_stdt(strings, &stdtSize);
    ok(stdt != NULL && stdtSize > 0, "the strings bank carries an STDT chunk (%u bytes)", stdtSize);
    if (!stdt) return 1;
    ok(fv_strings_parse(stdt, stdtSize, &st) == FMOD_OK, "fv_strings_parse");
    ok(st.count == 996u, "string table has 996 entries (got %u)", st.count);
    {   /* Every entry is one of the five kinds, and none is empty -- that is the
         * check that the trie walk reconstructed whole paths rather than losing
         * a fragment somewhere. */
        unsigned int k[5] = {0,0,0,0,0}, empty = 0;
        for (i = 0; i < st.count; i++) {
            const char *q = st.paths[i];
            if (!q[0]) { empty++; continue; }
            if      (strncmp(q, "event:",    6) == 0) k[0]++;
            else if (strncmp(q, "snapshot:", 9) == 0) k[1]++;
            else if (strncmp(q, "bus:",      4) == 0) k[2]++;
            else if (strncmp(q, "vca:",      4) == 0) k[3]++;
            else if (strncmp(q, "bank:",     5) == 0) k[4]++;
        }
        ok(empty == 0u, "no path decoded to an empty string (%u empty)", empty);
        ok(k[0] == 810u && k[1] == 58u && k[2] == 118u && k[3] == 3u && k[4] == 7u,
           "810 event / 58 snapshot / 118 bus / 3 vca / 7 bank "
           "(got %u / %u / %u / %u / %u)", k[0], k[1], k[2], k[3], k[4]);
        ok(k[0]+k[1]+k[2]+k[3]+k[4] == st.count,
           "every entry is one of those five kinds");
    }

    /* Every path kind Celeste hard-codes must resolve (docs 4.1). */
    {
        static const char *required[] = {
            "bus:/music", "bus:/music/stings", "bus:/gameplay_sfx", "bus:/ui_sfx",
            "vca:/music", "vca:/gameplay_sfx", "vca:/ui_sfx",
            "snapshot:/underwater", "snapshot:/music_mains_mute"
        };
        for (i = 0; i < sizeof(required) / sizeof(required[0]); i++)
            ok(fv_strings_find_path(&st, required[i]) >= 0,
               "hard-coded path '%s' resolves", required[i]);
    }
    /* Case-insensitive lookup, as FMOD's tolower-folded trie requires. */
    ok(fv_strings_find_path(&st, "BUS:/MUSIC") >= 0, "lookup is case-insensitive");
    ok(fv_strings_find_path(&st, "event:/does/not/exist") < 0, "a bogus path does not resolve");
    /* GUID round trip. */
    {
        int si = fv_strings_find_path(&st, "vca:/music");
        ok(si >= 0 && fv_strings_find_guid(&st, &st.guids[si]) == si,
           "path -> GUID -> path round trips");
    }

    /* ---- 2. every bank: addressable descriptions and wave resolution --- */
    printf("[2] all six banks\n");
    {
        /* Ground truth measured from the user's own banks; see
         * docs/fmod-abi.md 6.4 for how the numbers arise. */
        static const BankExpect banks[] = {
            { "Master Bank",  69u,  11u, 58u,  11u,   15u, { NULL } },
            { "ui",          105u, 104u,  1u, 104u,  150u, { NULL } },
            /* The two sfx.bank events with no wave reach a snapshot and/or a
             * nested event only; neither has a sample anywhere in the banks. */
            { "sfx",         527u, 506u, 21u, 504u, 3464u,
              { "event:/state/underwater",
                "event:/game/09_core/final_heart_get", NULL } },
            { "music",        70u,  60u, 10u,  60u,  647u, { NULL } },
            { "dlc_music",    16u,  13u,  3u,  13u,   34u, { NULL } },
            { "dlc_sfx",     135u, 125u, 10u, 123u,  659u,
              { "event:/new_content/timeline_bubble_to_remembered",
                "event:/state/cafe_computer_active", NULL } },
        };
        for (i = 0; i < sizeof(banks) / sizeof(banks[0]); i++)
            check_bank(dir, &st, &banks[i], NULL);
    }
    snprintf(path, sizeof(path), "%s/Master Bank.bank", dir);
    ok(fv_bank_open(path, &st, &master) == FMOD_OK, "Master Bank.bank reopens");
    if (master) {
        ok(master->haveGuid, "BNKI bank GUID was parsed");
        check_event(master, &st, "event:/ui/world_map/whoosh/1000ms_back",
                    "ui_world_whoosh_1000ms_back");
        /* These two used to resolve to nothing: their playlist hangs off a
         * sibling PLST chunk that the body-only reference scan could not see.
         * Note the sample names are zero-padded ("0700ms") while the event path
         * is not ("700ms"), so this pair also guards against anyone "fixing"
         * wave resolution by matching on names. */
        check_event(master, &st, "event:/ui/world_map/whoosh/700ms_forward",
                    "ui_world_whoosh_0700ms_forward");
        check_event(master, &st, "event:/ui/world_map/whoosh/700ms_back",
                    "ui_world_whoosh_0700ms_back");
        /* Snapshots are addressable event descriptions and must carry no wave. */
        {
            int si = fv_strings_find_path(&st, "snapshot:/underwater");
            int ei = (si >= 0) ? fv_bank_find_event(master, si) : -1;
            ok(ei >= 0, "snapshot:/underwater is defined by Master Bank");
            if (ei >= 0) {
                ok(master->events[ei].isSnapshot,
                   "snapshot:/underwater is flagged as a snapshot");
                ok(master->events[ei].waveCount == 0u,
                   "snapshot:/underwater resolves to no wave");
            }
        }
    }

    /* ---- 2b. the event->wave walk on real gameplay SFX ----------------- */
    /* These are the events the body-only reference scan silently dropped: their
     * instrument is a multi-instrument whose playlist lives in a PLST sibling
     * chunk (docs 6.4).  Each expects a sample whose NAME matches the event
     * path, so the check proves the walk lands on the right content rather than
     * merely on some content. */
    printf("[2b] sfx.bank: multi-instrument playlist resolution\n");
    {
        FV_Bank *sfx = NULL;
        snprintf(path, sizeof(path), "%s/sfx.bank", dir);
        if (fv_bank_open(path, &st, &sfx) != FMOD_OK) {
            ok(0, "fv_bank_open('%s')", path);
        } else {
            check_event(sfx, &st, "event:/char/madeline/footstep",   "char_mad_foot");
            check_event(sfx, &st, "event:/char/madeline/water_out",  "char_mad_water");
            check_event(sfx, &st, "event:/char/badeline/handhold",   "char_bad_handhold");
            check_event(sfx, &st, "event:/char/oshiro/boss_charge",  "char_oshiro_boss_charge");
            check_event(sfx, &st, "event:/game/03_resort/door_wood_open",
                        "game_03_door_wood_open");
            /* Verified individually to carry no wave at all: it reaches a
             * snapshot and a nested event, never an instrument. */
            check_event(sfx, &st, "event:/state/underwater", NULL);
            fv_bank_close(sfx);
        }
    }

    /* ---- 2c. VCAB: the VCA -> bus mixer mapping ------------------------ */
    /* Bank_GetVCACount/GetVCAList used to refuse, on the belief that the VCAS
     * list had no decodable body chunk.  It has: LIST VCAS { LCNT,
     * LIST VCA { VCAB } x N }, and the VCAB body carries the vca:/ path GUID
     * followed by the GUIDs of every bus:/ the VCA drives.  That also replaces
     * route_gain()'s "vca:/x controls bus:/x" leaf-name guess with real data. */
    printf("[2c] VCAB: vca:/ -> bus:/ mapping\n");
    {
        static const char *vcaExpect[3][2] = {
            { "vca:/music",        "bus:/music" },
            { "vca:/ui_sfx",       "bus:/ui_sfx" },
            { "vca:/gameplay_sfx", "bus:/gameplay_sfx" },
        };
        unsigned int totalVca = 0, bi2;
        static const char *allBanks[] = { "Master Bank", "ui", "sfx", "music",
                                          "dlc_music", "dlc_sfx" };
        for (bi2 = 0; bi2 < sizeof(allBanks) / sizeof(allBanks[0]); bi2++) {
            FV_Bank *bb = NULL;
            unsigned int oi, nvca = 0;
            snprintf(path, sizeof(path), "%s/%s.bank", dir, allBanks[bi2]);
            if (fv_bank_open(path, &st, &bb) != FMOD_OK) continue;
            for (oi = 0; oi < bb->objectCount; oi++)
                if (bb->objects[oi].kind == FV_OBJ_VCA) nvca++;
            if (bi2 == 0) {
                ok(nvca == 3u, "Master Bank defines 3 VCAs (got %u VCAB chunks)", nvca);
                /* Each VCAB must name its own vca:/ path and at least the bus of
                 * the same leaf name.  Scanning byte offsets, as the shipping
                 * code does, rather than trusting a stride. */
                for (i = 0; i < 3u; i++) {
                    int sawVca = 0, sawBus = 0;
                    for (oi = 0; oi < bb->objectCount; oi++) {
                        FV_Object *o = &bb->objects[oi];
                        unsigned int k;
                        int thisOne = 0, busHere = 0;
                        if (o->kind != FV_OBJ_VCA) continue;
                        for (k = 0; k + 16u <= o->bodyLen; k++) {
                            FMOD_GUID g;
                            const unsigned char *raw = bb->meta + o->bodyOff + k;
                            int si2;
                            g.Data1 = (unsigned int)raw[0] | ((unsigned int)raw[1] << 8) |
                                      ((unsigned int)raw[2] << 16) | ((unsigned int)raw[3] << 24);
                            g.Data2 = (unsigned short)(raw[4] | (raw[5] << 8));
                            g.Data3 = (unsigned short)(raw[6] | (raw[7] << 8));
                            memcpy(g.Data4, raw + 8, 8);
                            si2 = fv_strings_find_guid(&st, &g);
                            if (si2 < 0) continue;
                            if (strcmp(st.paths[si2], vcaExpect[i][0]) == 0) thisOne = 1;
                            if (strcmp(st.paths[si2], vcaExpect[i][1]) == 0) busHere = 1;
                        }
                        if (thisOne) { sawVca = 1; if (busHere) sawBus = 1; break; }
                    }
                    ok(sawVca, "'%s' is defined by a VCAB chunk", vcaExpect[i][0]);
                    ok(sawBus, "'%s' names '%s' in the same VCAB body",
                       vcaExpect[i][0], vcaExpect[i][1]);
                }
            } else {
                ok(nvca == 0u, "%s.bank defines no VCA (got %u)", allBanks[bi2], nvca);
            }
            totalVca += nvca;
            fv_bank_close(bb);
        }
        ok(totalVca == 3u,
           "exactly 3 VCAB chunks across all six banks, matching the 3 vca: "
           "paths in the string table (got %u)", totalVca);
    }

    /* ---- 3. ui.bank: events, FSB5, Vorbis setup requirements ----------- */
    printf("[3] ui.bank\n");
    snprintf(path, sizeof(path), "%s/ui.bank", dir);
    ok(fv_bank_open(path, &st, &ui) == FMOD_OK, "fv_bank_open");
    if (ui) {
        ok(ui->haveFsb, "an FSB5 was located via SNDH");
        ok(ui->fsb.codec == FSB5_CODEC_VORBIS, "codec is Vorbis (%u)", ui->fsb.codec);
        check_event(ui, &st, "event:/ui/main/postcard_ch3_in", "ui_main_postcard_ch3_in");
        check_event(ui, &st, "event:/ui/postgame/crystal_heart", "ui_postgame_crystalheart");
        check_event(ui, &st, "event:/ui/world_map/icon/roll_right", "ui_world_icon_roll_right");

        /* Sample table sanity + the distinct setup-packet crc32s needed. */
        {
            unsigned int crcs[8], ncrc = 0, mono = 0, stereo = 0, rateBad = 0, j;
            for (i = 0; i < ui->fsb.numSamples; i++) {
                FSB5_Sample *s = &ui->fsb.samples[i];
                if (s->rate != 48000u) rateBad++;
                if (s->channels == 1) mono++; else if (s->channels == 2) stereo++;
                if (!s->hasVorbisCrc) continue;
                for (j = 0; j < ncrc; j++) if (crcs[j] == s->vorbisCrc) break;
                if (j == ncrc && ncrc < 8u) crcs[ncrc++] = s->vorbisCrc;
            }
            ok(rateBad == 0u, "every sample is 48 kHz (%u exceptions)", rateBad);
            ok(mono + stereo == ui->fsb.numSamples,
               "every sample is mono or stereo (%u mono, %u stereo, %u total)",
               mono, stereo, ui->fsb.numSamples);
            ok(ncrc == 2u, "ui.bank needs exactly 2 distinct Vorbis setup packets (got %u)", ncrc);
            for (j = 0; j < ncrc; j++) printf("         setup crc32 0x%08X\n", crcs[j]);
        }

        /* The honest-failure contract: with no setup packet registered, opening a
         * decoder must fail with FMOD_ERR_FORMAT, never yield silence. */
        {
            FSB5_Decoder *d = NULL;
            FMOD_RESULT r = fsb5_decoder_open(&ui->fsb, 0, &d);
            ok(r == FMOD_ERR_FORMAT && d == NULL,
               "decoder_open without a registered setup packet -> FMOD_ERR_FORMAT (got %d)", r);
            if (d) fsb5_decoder_close(d);
        }
        /* Out-of-range subsound must be rejected. */
        {
            FSB5_Decoder *d = NULL;
            ok(fsb5_decoder_open(&ui->fsb, ui->fsb.numSamples + 100u, &d) != FMOD_OK,
               "decoder_open rejects an out-of-range subsound");
            if (d) fsb5_decoder_close(d);
        }
    }

    /* ---- 4. music.bank: the 393 MB case ------------------------------- */
    printf("[4] music.bank (393 MB: must parse without loading sample data)\n");
    snprintf(path, sizeof(path), "%s/music.bank", dir);
    if (fv_bank_open(path, &st, &music) == FMOD_OK) {
        ok(1, "fv_bank_open: %u objects, %u raw event entries, %u samples",
           music->objectCount, music->eventCount,
           music->haveFsb ? music->fsb.numSamples : 0u);
        ok(music->haveFsb && music->fsb.dataSize > 300u * 1024u * 1024u,
           "the FSB5 sample area is >300 MB (%u bytes) and was not read into RAM",
           music->haveFsb ? music->fsb.dataSize : 0u);
        /* Three layered stems (perc / synths / piano).  All three are resolved;
         * inst_start() plays ONE of them, which is the disclosed DEGRADED
         * behaviour at studio_api.c's playlist-selection site, not a parse gap. */
        check_event(music, &st, "event:/music/lvl1/main", "mus_lvl1_main_");
    } else {
        ok(0, "fv_bank_open('%s')", path);
    }

    /* ---- 5. sidecar reader rejects junk ------------------------------- */
    printf("[5] FVVS sidecar reader\n");
    ok(fv_load_vorbis_setup_file("/nonexistent/fmod_vorbis_setup.bin") != FMOD_OK,
       "a missing sidecar is an error, not a silent success");
    {
        FILE *f = fopen("/tmp/fv_bad_sidecar.bin", "wb");
        if (f) { fwrite("NOPE\1\0\0\0\1\0\0\0", 1, 12, f); fclose(f); }
        ok(fv_load_vorbis_setup_file("/tmp/fv_bad_sidecar.bin") == FMOD_ERR_FORMAT,
           "a sidecar with a bad magic -> FMOD_ERR_FORMAT");
    }

    if (music) fv_bank_close(music);
    if (ui) fv_bank_close(ui);
    if (master) fv_bank_close(master);
    if (strings) fv_bank_close(strings);
    fv_strings_free(&st);
    fsb5_registry_free();
    fv_vorbis_setup_forget();

    printf("\n%s\n", g_fail ? "FAILURES PRESENT" : "all checks passed");
    return g_fail ? 1 : 0;
}
