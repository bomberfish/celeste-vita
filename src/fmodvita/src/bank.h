/* bank.h -- FMOD Studio .bank (RIFF 'FEV ') reader.
 *
 * Two jobs:
 *   1. the string table in Master Bank.strings.bank, which is the only place
 *      object paths ("event:/...", "bus:/...", "vca:/...") exist -> GUID; and
 *   2. per-bank object metadata: which events/buses/VCAs/snapshots the bank
 *      defines, and which FSB5 subsounds each event resolves to.
 *
 * The container layout and the reverse-engineering of both are documented in
 * docs/fmod-abi.md sections 6.1, 6.2 and 6.4.  Anything not understood is left
 * opaque rather than guessed at.
 */
#ifndef FMODVITA_BANK_H
#define FMODVITA_BANK_H

#include "fmod.h"
#include "fsb5.h"

/* ---- global string table (from the .strings bank) ----------------------- */

typedef struct FV_StringTable {
    unsigned int count;
    FMOD_GUID   *guids;      /* count entries, index-parallel with paths */
    char       **paths;       /* count entries, NUL-terminated, owned    */
    char        *pathBlob;    /* backing store for paths                 */
} FV_StringTable;

FMOD_RESULT fv_strings_parse(const unsigned char *stdt, unsigned int stdtSize,
                             FV_StringTable *out);
void        fv_strings_free(FV_StringTable *t);
/* Case-insensitive, as FMOD's own tolower-folded trie requires. -1 if absent. */
int         fv_strings_find_path(const FV_StringTable *t, const char *path);
int         fv_strings_find_guid(const FV_StringTable *t, const FMOD_GUID *g);

/* ---- per-bank objects --------------------------------------------------- */

typedef enum FV_ObjKind {
    FV_OBJ_OTHER = 0,
    FV_OBJ_EVENT,       /* EVTB */
    FV_OBJ_SNAPSHOT,    /* SNAB */
    FV_OBJ_WAVE,        /* WAV  */
    FV_OBJ_BUS,         /* IBSB / GBSB / MBSB */
    FV_OBJ_VCA          /* VCAB */
} FV_ObjKind;

typedef struct FV_Object {
    FMOD_GUID    guid;
    unsigned int bodyOff;      /* offset into FV_Bank.meta */
    unsigned int bodyLen;
    /* The region scanned for outgoing GUID references.  This is NOT the body
     * chunk: in the FEV container every object is wrapped in its own singular
     * LIST and its references are spread across sibling chunks --
     * LIST MUIT { MUIB, PLST, INST, LIST PRPS } keeps a multi-instrument's whole
     * playlist in the PLST sibling while MUIB itself is only 16 bytes of GUID.
     * So scanOff/scanLen is that enclosing LIST's payload.  See docs 6.4. */
    unsigned int scanOff;
    unsigned int scanLen;
    unsigned int edgeFirst;    /* index into FV_Bank.edges */
    unsigned int edgeCount;
    unsigned int subsound;     /* FV_OBJ_WAVE only */
    unsigned char kind;
} FV_Object;

typedef struct FV_EventInfo {
    unsigned int  objIndex;      /* index into FV_Bank.objects            */
    int           stringIndex;   /* index into the global string table, -1 */
    unsigned int *waves;         /* FSB5 subsound indices                 */
    unsigned int  waveCount;
    int           busStringIndex;/* output bus path in the string table, -1 */
    unsigned char isSnapshot;
} FV_EventInfo;

typedef struct FV_Bank {
    char         *path;          /* owned */
    int           fd;            /* open for the bank's lifetime */
    FMOD_GUID     guid;          /* from 'BNKI'; zero if the chunk was absent */
    int           haveGuid;
    unsigned char *meta;         /* the whole LIST 'PROJ' payload */
    unsigned int  metaLen;
    FSB5          fsb;
    int           haveFsb;

    FV_Object    *objects;
    unsigned int  objectCount;
    unsigned int *edges;         /* flat array of target object indices */
    unsigned int  edgeCount;

    FV_EventInfo *events;
    unsigned int  eventCount;
} FV_Bank;

/* Opens the bank, reads its PROJ metadata, locates the FSB5 and builds the
 * object/edge graph.  `strings` may be NULL (the strings bank itself). */
FMOD_RESULT fv_bank_open(const char *path, const FV_StringTable *strings,
                         FV_Bank **out);
void        fv_bank_close(FV_Bank *b);
/* Extracts the STDT payload, if this bank has one.  Returns NULL if not. */
const unsigned char *fv_bank_stdt(const FV_Bank *b, unsigned int *size);
/* Re-resolves every event's string-table and output-bus links.  Needed because
 * Celeste loads Master Bank.bank before Master Bank.strings.bank, so the first
 * bank is parsed with no string table available. */
void        fv_bank_relink(FV_Bank *b, const FV_StringTable *strings);
/* -1 if this bank does not define that string-table entry. */
int         fv_bank_find_event(const FV_Bank *b, int stringIndex);

#endif /* FMODVITA_BANK_H */
