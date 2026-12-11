/* On-device JIT cost probe (microbench.txt). Times the managed constructs in
 * CelesteVita.Microbench and the same arithmetic compiled by GCC, in one
 * launch, so the managed/native ratio is measured on identical clocks. */
#include <math.h>
#include <stdint.h>
#include <psp2/io/fcntl.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <mono/jit/jit.h>
#include <mono/metadata/assembly.h>
#include <mono/metadata/class.h>
#include <mono/metadata/object.h>

extern void monovita_logf(const char *fmt, ...);

#define N 1000000
static volatile double g_dsink;
static volatile float g_fsink;

static double ns_since(uint64_t start)
{
    return (double)(sceKernelGetProcessTimeWide() - start) * 1000.0 / N;
}

static void native_reference(void)
{
    volatile double step = 0.7, three = 3.0, tenth = 0.1;
    volatile float fstep = 0.25f;
    double d; float f; uint64_t t;
    int i;

    f = 0.5f; t = sceKernelGetProcessTimeWide();
    for (i = 0; i < N; i++) f += fstep;
    g_fsink = f; double empty = ns_since(t);

    d = 0.5; t = sceKernelGetProcessTimeWide();
    for (i = 0; i < N; i++) d = floor(d + step);
    g_dsink = d; double fl = ns_since(t);

    d = 2.0; t = sceKernelGetProcessTimeWide();
    for (i = 0; i < N; i++) d = sqrt(d + three);
    g_dsink = d; double sq = ns_since(t);

    d = 0.3; t = sceKernelGetProcessTimeWide();
    for (i = 0; i < N; i++) d = sin(d) + tenth;
    g_dsink = d; double sn = ns_since(t);

    d = 0.3; t = sceKernelGetProcessTimeWide();
    for (i = 0; i < N; i++) d = rint(d + step);
    g_dsink = d; double rn = ns_since(t);

    monovita_logf("microbench native: empty-float-loop %.1fns; floor %.1fns; sqrt %.1fns; "
                  "sin %.1fns; rint %.1fns\n", empty, fl, sq, sn, rn);
}


static inline void *read_tp(void)
{
    void *tp;
    __asm__ volatile("mrc p15, 0, %0, c13, c0, 3" : "=r"(tp));
    return tp;
}

static void tls_layout(const char *who)
{
    char used[1024];
    int k, linear = 1, n = 0;
    uintptr_t tp = (uintptr_t)read_tp();
    uintptr_t a0 = (uintptr_t)sceKernelGetTLSAddr(0);
    used[0] = 0;
    for (k = 0; k < 256; k++) {
        uintptr_t a = (uintptr_t)sceKernelGetTLSAddr(k);
        if (a != a0 + 4u * k) linear = 0;
        if (a && *(uint32_t *)a && n < 900) n += snprintf(used + n, sizeof(used) - n, "%x ", k);
    }
    monovita_logf("microbench tls[%s]: tp=%08x slot0=%08x (tp%+d) slot255=%08x linear=%d nonzero:%s\n",
                  who, (unsigned)tp, (unsigned)a0, (int)(a0 - tp),
                  (unsigned)(uintptr_t)sceKernelGetTLSAddr(255), linear, used);
}

static void *tls_thread(void *arg)
{
    (void)arg;
    tls_layout("thread");
    return NULL;
}

static void tls_costs(void)
{
    pthread_key_t key;
    pthread_t th;
    volatile uintptr_t sink = 0;
    uint64_t t;
    int i;
    tls_layout("main");
    if (pthread_create(&th, NULL, tls_thread, NULL) == 0) pthread_join(th, NULL);
    pthread_key_create(&key, NULL);
    pthread_setspecific(key, (void *)1);
    t = sceKernelGetProcessTimeWide();
    for (i = 0; i < N; i++) sink += (uintptr_t)pthread_getspecific(key);
    double pg = ns_since(t);
    t = sceKernelGetProcessTimeWide();
    for (i = 0; i < N; i++) sink += (uintptr_t)sceKernelGetTLSAddr(0x8a);
    double kg = ns_since(t);
    t = sceKernelGetProcessTimeWide();
    for (i = 0; i < N; i++) sink += *(volatile uintptr_t *)((uintptr_t)read_tp() + 0x10);
    double mg = ns_since(t);
    monovita_logf("microbench tls: pthread_getspecific %.1fns; sceKernelGetTLSAddr %.1fns; mrc+ldr %.1fns\n", pg, kg, mg);
}


/* Memory latency and whether PLD helps. A dependent pointer chase over a random
 * cycle of 32-byte nodes gives the load-to-use latency of each level; then the
 * same nodes are visited in random order from an index array (independent
 * addresses, like walking an entity list), plain, with a plain load 4 ahead,
 * and with PLD 4 ahead. Each visit reads one word and writes one. */
struct mb_node { struct mb_node *next; uint32_t pad[7]; };
static uint32_t mb_rand(uint32_t *s) { *s = *s * 1664525u + 1013904223u; return *s >> 8; }

static void memory_latency(void)
{
    static const unsigned sizes[] = { 16u << 10, 128u << 10, 512u << 10, 2u << 20, 16u << 20 };
    unsigned k;
    for (k = 0; k < sizeof(sizes) / sizeof(sizes[0]); k++) {
        unsigned n = sizes[k] / sizeof(struct mb_node), i, steps = 200000;
        struct mb_node *nodes = malloc((size_t)n * sizeof(struct mb_node));
        uint32_t *order = malloc((size_t)n * sizeof(uint32_t)), seed = 12345 + k;
        struct mb_node *p;
        uint64_t t;
        double chase, plain, touched, pld;
        volatile uint32_t sink = 0;
        uint32_t acc = 0;
        if (!nodes || !order) { free(nodes); free(order); monovita_logf("microbench mem: %u KiB alloc failed\n", sizes[k] >> 10); continue; }
        for (i = 0; i < n; i++) order[i] = i;
        for (i = n - 1; i > 0; i--) { uint32_t j = mb_rand(&seed) % (i + 1), x = order[i]; order[i] = order[j]; order[j] = x; }
        for (i = 0; i < n; i++) { nodes[order[i]].next = &nodes[order[(i + 1) % n]]; nodes[order[i]].pad[0] = i; }
        p = &nodes[order[0]];
        t = sceKernelGetProcessTimeWide();
        for (i = 0; i < steps; i++) p = p->next;
        chase = (double)(sceKernelGetProcessTimeWide() - t) * 1000.0 / steps;
        sink = (uint32_t)(uintptr_t)p;
        #define VISIT(idx) do { struct mb_node *q = &nodes[order[(idx) % n]]; acc += q->pad[0]; q->pad[1] = acc; } while (0)
        t = sceKernelGetProcessTimeWide();
        for (i = 0; i < steps; i++) VISIT(i);
        plain = (double)(sceKernelGetProcessTimeWide() - t) * 1000.0 / steps;
        t = sceKernelGetProcessTimeWide();
        for (i = 0; i < steps; i++) { acc += *(volatile uint32_t *)&nodes[order[(i + 4) % n]].pad[2] & 0; VISIT(i); }
        touched = (double)(sceKernelGetProcessTimeWide() - t) * 1000.0 / steps;
        t = sceKernelGetProcessTimeWide();
        for (i = 0; i < steps; i++) { __builtin_prefetch(&nodes[order[(i + 4) % n]]); VISIT(i); }
        pld = (double)(sceKernelGetProcessTimeWide() - t) * 1000.0 / steps;
        #undef VISIT
        sink = acc;
        (void)sink;
        monovita_logf("microbench mem: %5u KiB chase %.1fns/load; random visits plain %.1fns, load-ahead %.1fns, pld-ahead %.1fns\n",
                      sizes[k] >> 10, chase, plain, touched, pld);
        free(nodes); free(order);
    }
}

void vita_microbench_run(MonoDomain *domain, const char *hook_path)
{
    SceUID fd = sceIoOpen("ux0:data/Celeste/microbench.txt", SCE_O_RDONLY, 0777);
    MonoAssembly *hook;
    MonoClass *klass;
    MonoMethod *run;
    MonoObject *exception = NULL, *result;
    if (fd < 0) return;
    sceIoClose(fd);

    memory_latency();
    native_reference();
    tls_costs();
    {
        /* How much VM-domain memory will the kernel give this process? */
        SceUID ids[64];
        int n = 0, mb = 0;
        extern SceUID sceKernelAllocMemBlockForVM(const char *name, SceSize size);
        extern int sceKernelFreeMemBlock(SceUID uid);
        while (n < 64) {
            SceUID id = sceKernelAllocMemBlockForVM("vmprobe", 1024 * 1024);
            if (id < 0) { monovita_logf("microbench vm: 1 MiB block %d failed 0x%08x\n", n, (unsigned)id); break; }
            ids[n++] = id; mb++;
        }
        while (n > 0) sceKernelFreeMemBlock(ids[--n]);
        monovita_logf("microbench vm: %d MiB of extra VM-domain blocks available at this point\n", mb);
    }
    hook = mono_domain_assembly_open(domain, hook_path);
    klass = hook ? mono_class_from_name(mono_assembly_get_image(hook), "CelesteVita", "Microbench") : NULL;
    run = klass ? mono_class_get_method_from_name(klass, "Run", 0) : NULL;
    if (!run) {
        monovita_logf("microbench: CelesteVita.Microbench.Run not found\n");
        return;
    }
    result = mono_runtime_invoke(run, NULL, NULL, &exception);
    if (exception || !result) {
        monovita_logf("microbench: managed run threw\n");
        return;
    }
    {
        char *text = mono_string_to_utf8((MonoString *)result);
        monovita_logf("microbench managed: %s\n", text);
        mono_free(text);
    }
}

/* ---- jitdump.txt ---------------------------------------------------------
 * Lines "Namespace.Class:Method[(sig)]". After the delay on the first line
 * ("delay 60"), a background thread attaches, looks each method up in the game,
 * FNA, the hook and corlib, and appends its JIT code to jitdump.bin as
 * records {name\0, u32 addr, u32 size, bytes}. Methods the game already ran
 * return their existing code, so the dump shows exactly what gameplay executes. */
#include <mono/metadata/appdomain.h>
#include <mono/metadata/debug-helpers.h>
#include <mono/metadata/threads.h>
#include <mono/metadata/image.h>
#include <stdlib.h>
#include <unistd.h>

static MonoDomain *g_dump_domain;
static char g_dump_spec[4096];

static MonoMethod *dump_find(const char *name)
{
    static const char *assemblies[] = { "Celeste", "FNA", "CelesteVitaContent", "mscorlib", "System", "System.Core" };
    MonoMethodDesc *desc = mono_method_desc_new(name, 1);
    MonoMethod *m = NULL;
    unsigned i;
    if (!desc) return NULL;
    for (i = 0; i < sizeof(assemblies) / sizeof(assemblies[0]) && !m; i++) {
        MonoImage *image = mono_image_loaded(assemblies[i]);
        if (image) m = mono_method_desc_search_in_image(desc, image);
    }
    mono_method_desc_free(desc);
    return m;
}

static void *dump_thread(void *arg)
{
    char *line, *save = NULL;
    int delay = 60, dumped = 0;
    SceUID fd;
    (void)arg;
    if (sscanf(g_dump_spec, "delay %d", &delay) != 1) delay = 60;
    sleep(delay);
    mono_thread_attach(g_dump_domain);
    fd = sceIoOpen("ux0:data/Celeste/jitdump.bin", SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
    if (fd < 0) return NULL;
    for (line = strtok_r(g_dump_spec, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        MonoMethod *m;
        unsigned char *code;
        MonoJitInfo *ji;
        uint32_t hdr[2];
        if (!strncmp(line, "delay", 5) || !*line || *line == '#') continue;
        m = dump_find(line);
        if (!m) { monovita_logf("jitdump: %s not found\n", line); continue; }
        code = mono_compile_method(m);
        ji = code ? mono_jit_info_table_find(g_dump_domain, code) : NULL;
        if (!ji) { monovita_logf("jitdump: %s has no jit info\n", line); continue; }
        hdr[0] = (uint32_t)(uintptr_t)mono_jit_info_get_code_start(ji);
        hdr[1] = (uint32_t)mono_jit_info_get_code_size(ji);
        sceIoWrite(fd, line, strlen(line) + 1);
        sceIoWrite(fd, hdr, sizeof(hdr));
        sceIoWrite(fd, (void *)(uintptr_t)hdr[0], hdr[1]);
        dumped++;
    }
    sceIoClose(fd);
    monovita_logf("jitdump: wrote %d method(s)\n", dumped);
    return NULL;
}

void vita_jitdump_start(MonoDomain *domain)
{
    SceUID fd = sceIoOpen("ux0:data/Celeste/jitdump.txt", SCE_O_RDONLY, 0777);
    pthread_t th;
    pthread_attr_t attr;
    int n;
    if (fd < 0) return;
    n = sceIoRead(fd, g_dump_spec, sizeof(g_dump_spec) - 1);
    sceIoClose(fd);
    if (n <= 0) return;
    g_dump_spec[n] = 0;
    g_dump_domain = domain;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 256 * 1024);
    pthread_create(&th, &attr, dump_thread, NULL);
    monovita_logf("jitdump: armed\n");
}

/* ---- aot-layout-probe.txt -------------------------------------------------
 * Print the runtime's field offsets for the listed classes ("Namespace.Class"
 * per line), to compare with offsets compiled into AOT images. */
void vita_layout_probe (MonoImage *game)
{
    SceUID fd = sceIoOpen("ux0:data/Celeste/aot-layout-probe.txt", SCE_O_RDONLY, 0777);
    char spec[1024], *line, *save = NULL;
    int n;
    if (fd < 0) return;
    n = sceIoRead(fd, spec, sizeof(spec) - 1);
    sceIoClose(fd);
    if (n <= 0) return;
    spec[n] = 0;
    for (line = strtok_r(spec, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char ns[128] = "", *dot = strrchr(line, '.');
        MonoClass *klass;
        MonoClassField *field;
        void *iter = NULL;
        if (!dot) continue;
        memcpy(ns, line, dot - line); ns[dot - line] = 0;
        klass = mono_class_from_name(game, ns, dot + 1);
        if (!klass) { monovita_logf("layout: %s not found\n", line); continue; }
        mono_class_init(klass);
        monovita_logf("layout: %s instance size %d\n", line, mono_class_instance_size(klass));
        while ((field = mono_class_get_fields(klass, &iter)))
            monovita_logf("layout:   %s.%s @ %d\n", line, mono_field_get_name(field), mono_field_get_offset(field));
    }
}
