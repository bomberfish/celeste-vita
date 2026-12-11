
/* Called with the queue gate held; reset/dump only while the producer is joined.
 * Capture bounded metadata in RAM so no filesystem work enters the mixer. */
#define QUEUE_AUDIT_CAPACITY 4096u

typedef struct {
    uint64_t begin_us, end_us, offset;
    uintptr_t owner;
    unsigned lifetime, kind, frame, lead, requested, received;
    unsigned channels, source_frames, flags;
} QueueAudit;

#ifdef CV_AUDIO_CAPTURE
static QueueAudit queue_audit[QUEUE_AUDIT_CAPACITY];
#endif
static unsigned queue_audit_seen;

static void queue_audit_record(const QueueAudit *row, unsigned phase)
{
    (void) row;
    (void) phase;
#ifdef CV_AUDIO_CAPTURE
    if (phase != CODEC_TIME_CAPTURE && codec_timing_phase() != CODEC_TIME_CAPTURE)
        return;
    unsigned index = queue_audit_seen++;
    if (index < QUEUE_AUDIT_CAPACITY)
        queue_audit[index] = *row;
#endif
}

static void queue_audit_dump(FILE *log)
{
    (void) log;
#ifdef CV_AUDIO_CAPTURE
    unsigned retained = queue_audit_seen < QUEUE_AUDIT_CAPACITY ?
        queue_audit_seen : QUEUE_AUDIT_CAPACITY;
    fprintf(log, "CODEC QUEUE AUDIT seen=%u retained=%u capacity=%u bytes=%u\n",
            queue_audit_seen, retained, QUEUE_AUDIT_CAPACITY, (unsigned) sizeof(queue_audit));
    for (unsigned i = 0; i < retained; ++i) {
        const QueueAudit *row = &queue_audit[i];
        fprintf(log, "CODEC QUEUE ROW index=%u begin_us=%llu end_us=%llu owner=%llx "
                "lifetime=%u kind=%u offset=%llu frame=%u lead=%u requested=%u received=%u "
                "channels=%u source_frames=%u flags=%u\n",
                i, (unsigned long long) row->begin_us, (unsigned long long) row->end_us,
                (unsigned long long) row->owner, row->lifetime, row->kind,
                (unsigned long long) row->offset, row->frame, row->lead,
                row->requested, row->received, row->channels, row->source_frames, row->flags);
    }
#endif
}
