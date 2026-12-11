/* celeste-vita graphics smoke test.
 *
 * Boots SDL2 + FNA3D with the GXM driver, clears the screen to a slowly
 * cycling colour and presents. It exercises device creation, the display
 * queue, scene management, the internal clear shaders (which go through the
 * full MojoShader-Cg-SceShaccCg path) and buffer/texture allocation, without
 * needing any of the user's game files.
 *
 * This is the thing to run first on real hardware: if it shows colour, the
 * GXM backend is alive.
 */

#define SDL_MAIN_HANDLED
#include <SDL.h>

/* FNA3D.h forward-declares the MojoShader effect types unless mojoshader.h has
 * already been included, and this test needs the real definitions to reach the
 * effect's parameters. */
#include <mojoshader.h>
#include <mojoshader_effects.h>

#include <FNA3D.h>

#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/gxm.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/ctrl.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* SceShaccCg is a complete shader compiler and allocates through the
 * allocators we hand vitaShaRK, which draw on the newlib heap. The vitasdk
 * default is nowhere near enough, and the symptom is not an allocation
 * failure -- it is "fatal internal error" from the compiler on every shader,
 * including a three-line passthrough. 128MB leaves plenty for GXM's own
 * memblocks out of the app's ~330MB budget. */
unsigned int _newlib_heap_size_user = 128 * 1024 * 1024;


/* Everything FNA3D says goes to a file as well as the debug port. On a retail
 * console nobody is watching the debug port, and "black screen, no output" is
 * the least actionable bug report there is -- so the first hardware run should
 * leave a log behind explaining itself. */
#define SMOKE_LOG     "ux0:data/celeste-vita-smoketest.log"
#define CAPTURE_PATH  "ux0:data/celeste-vita-frame.bmp"
#define CAPTURE_FRAME 90

/* Which experiment to run, read from ux0:data/celeste-vita-testmode.txt.
 *
 * Kept in a file rather than compiled in so a hypothesis can be switched by
 * writing one byte over FTP -- no rebuild, and no need to overwrite eboot.bin,
 * which a crashed app keeps locked. Each mode isolates one variable:
 *
 *   0  clear only                      baseline; known good
 *   1  clear + quad to the backbuffer  known good for 60+ frames
 *   2  render target + composite       the failing case
 *   3  two backbuffer scenes, no RT    is it multiple scenes per display buffer?
 *   4  render to the RT, never sample  is it writing the RT, or reading it?
 *   5  texture format/type probe       which UBC layouts does GXM accept?
 *   6  DXT5 quad straight to screen    is UBC sampling right, ignoring the RT?
 *   7  clear the RT, composite it      does rendering to a target work at all,
 *                                      with no draw of ours in the target pass?
 *   8  as 2, but a 1922x1082 target    Celeste's HUD target is bigger than the
 *                                      screen and its content never appears;
 *                                      does the size alone break the composite?
 */
#define TESTMODE_PATH "ux0:data/celeste-vita-testmode.txt"

#define MODE_CLEAR_ONLY      0
#define MODE_QUAD_DIRECT     1
#define MODE_RT_COMPOSITE    2
#define MODE_TWO_SCENES      3
#define MODE_RT_WRITE_ONLY   4
#define MODE_FORMAT_PROBE    5
#define MODE_DXT_DIRECT      6
#define MODE_RT_CLEAR_ONLY   7
#define MODE_RT_HIRES        8
#define MODE_VM_PROBE        9

static int read_test_mode(void)
{
	SceUID fd = sceIoOpen(TESTMODE_PATH, SCE_O_RDONLY, 0777);
	char buf[8];
	int n;

	if (fd < 0)
	{
		return MODE_RT_COMPOSITE;   /* default: the case under investigation */
	}
	n = sceIoRead(fd, buf, sizeof(buf) - 1);
	sceIoClose(fd);
	if (n <= 0)
	{
		return MODE_RT_COMPOSITE;
	}
	buf[n] = '\0';
	return atoi(buf);
}

/* FNA's stock SpriteEffect, extracted from the user's own FNA.dll with
 * `monodis --mresources`. It is the shader SpriteBatch uses, so getting a quad
 * on screen with it exercises the entire real pipeline: MojoShader parsing DX9
 * bytecode, the HLSL->Cg translation, SceShaccCg, the shader patcher, the
 * vertex-declaration-keyed program cache, texture binding and uniform upload.
 * Everything the game will actually do, minus the game. */
#define EFFECT_PATH "ux0:data/celeste-vita-spriteeffect.fxb"

static void smoke_write(const char *prefix, const char *msg)
{
	SceUID fd = sceIoOpen(SMOKE_LOG, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_APPEND, 0777);
	printf("%s%s\n", prefix, msg);
	if (fd < 0)
	{
		return;
	}
	sceIoWrite(fd, prefix, strlen(prefix));
	sceIoWrite(fd, msg, strlen(msg));
	sceIoWrite(fd, "\n", 1);
	sceIoClose(fd);
}

static void smoke_info(const char *msg)  { smoke_write("[info] ", msg); }
static void smoke_warn(const char *msg)  { smoke_write("[warn] ", msg); }
static void smoke_error(const char *msg) { smoke_write("[error] ", msg); }

/* ------------------------------------------------------- format/type probe */

/* Which (format, texture type, size) combinations does GXM actually accept?
 *
 * This matters because the port's whole art path rests on it: Celeste's 1065
 * atlases come to 1010MB as RGBA8888 but 207MB as UBC, so UBC is mandatory --
 * and 1049 of them are non-power-of-two, so *not* padding to POT (which would
 * cost 389MB) is equally mandatory. That leaves one question: will GXM sample a
 * non-POT UBC texture, and under which texture type?
 *
 * Rather than infer the answer from another project's choices, ask the device.
 * sceGxmTextureInit* validates the whole triple and returns an error rather
 * than faulting, so the probe is cheap and exhaustive. */

typedef int (*probe_init_fn)(
	SceGxmTexture*, const void*, SceGxmTextureFormat,
	unsigned int, unsigned int, unsigned int
);

static void probe_one(
	const char *typeName,
	probe_init_fn fn,
	const char *fmtName,
	SceGxmTextureFormat fmt,
	void *data,
	unsigned int w,
	unsigned int h
) {
	SceGxmTexture tex;
	char msg[192];
	int rc;

	memset(&tex, 0, sizeof(tex));
	rc = fn(&tex, data, fmt, w, h, 1);
	if (rc < 0)
	{
		snprintf(msg, sizeof(msg), "  %-9s %-15s %4ux%-4u  REJECTED 0x%08X",
		         typeName, fmtName, w, h, (unsigned int) rc);
	}
	else
	{
		/* Read the size back: a call that says yes but silently rounds or
		 * clamps the dimensions is still useless to us, so report what GXM
		 * thinks the texture is, not merely that it accepted the call. */
		snprintf(msg, sizeof(msg),
		         "  %-9s %-15s %4ux%-4u  ok (reads back %ux%u)",
		         typeName, fmtName, w, h,
		         (unsigned int) sceGxmTextureGetWidth(&tex),
		         (unsigned int) sceGxmTextureGetHeight(&tex));
	}
	smoke_info(msg);
}

static void run_format_probe(void)
{
	/* Far more than any probe texture needs; the pointer only has to be a
	 * validly mapped GPU address for init to accept it. */
	const SceSize probeSize = 4 * 1024 * 1024;
	SceUID block;
	void *data = NULL;
	unsigned int i, j, k;

	static const struct { const char *name; SceGxmTextureFormat fmt; } formats[] = {
		{ "UBC1_ABGR",     SCE_GXM_TEXTURE_FORMAT_UBC1_ABGR     },
		{ "UBC3_ABGR",     SCE_GXM_TEXTURE_FORMAT_UBC3_ABGR     },
		{ "U8U8U8U8_ABGR", SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR },
	};
	static const struct { const char *name; probe_init_fn fn; } types[] = {
		{ "linear",   sceGxmTextureInitLinear            },
		{ "swizzled", sceGxmTextureInitSwizzled          },
		{ "swz-arb",  sceGxmTextureInitSwizzledArbitrary },
	};
	static const struct { unsigned int w, h; } sizes[] = {
		{   64,  64 },  /* POT square                                  */
		{   64,  32 },  /* POT non-square                              */
		{   60,  36 },  /* non-POT, both multiples of 4 (blocks align)  */
		{   63,  35 },  /* non-POT, not multiples of 4                  */
		{ 4096, 820 },  /* skybox_2.data: a real atlas from the game    */
	};

	block = sceKernelAllocMemBlock(
		"probe", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE, probeSize, NULL
	);
	if (block < 0)
	{
		smoke_error("format probe: could not allocate a memblock");
		return;
	}
	if (sceKernelGetMemBlockBase(block, &data) < 0 ||
	    sceGxmMapMemory(data, probeSize,
	        (SceGxmMemoryAttribFlags) (SCE_GXM_MEMORY_ATTRIB_READ |
	                                   SCE_GXM_MEMORY_ATTRIB_WRITE)) < 0)
	{
		smoke_error("format probe: could not map the probe memory for the GPU");
		sceKernelFreeMemBlock(block);
		return;
	}

	smoke_info("format probe: which (format, type, size) triples does GXM accept?");
	for (i = 0; i < sizeof(formats) / sizeof(formats[0]); i += 1)
	{
		for (j = 0; j < sizeof(types) / sizeof(types[0]); j += 1)
		{
			for (k = 0; k < sizeof(sizes) / sizeof(sizes[0]); k += 1)
			{
				probe_one(types[j].name, types[j].fn,
				          formats[i].name, formats[i].fmt,
				          data, sizes[k].w, sizes[k].h);
			}
		}
	}
	smoke_info("format probe: done");

	sceGxmUnmapMemory(data);
	sceKernelFreeMemBlock(block);
}


/* Writes a 24-bit BMP so the frame can be checked from a PC without a camera.
 * ReadBackbuffer hands back the display buffer as R,G,B,A bytes; BMP wants B,G,R
 * bottom-up, hence the row walk. */
static void write_bmp(const char *path, const uint8_t *rgba, int w, int h)
{
	SceUID fd = sceIoOpen(path, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
	uint8_t header[54];
	uint32_t rowBytes = (uint32_t) (w * 3);
	uint32_t pad = (4 - (rowBytes % 4)) % 4;
	uint32_t imageBytes = (rowBytes + pad) * (uint32_t) h;
	uint32_t fileBytes = 54 + imageBytes;
	uint8_t *row;
	int x, y;

	if (fd < 0) return;

	SDL_memset(header, 0, sizeof(header));
	header[0] = 'B'; header[1] = 'M';
	SDL_memcpy(header + 2, &fileBytes, 4);
	header[10] = 54;
	header[14] = 40;
	SDL_memcpy(header + 18, &w, 4);
	SDL_memcpy(header + 22, &h, 4);
	header[26] = 1;                 /* planes */
	header[28] = 24;                /* bits per pixel */
	SDL_memcpy(header + 34, &imageBytes, 4);
	sceIoWrite(fd, header, sizeof(header));

	row = (uint8_t *) SDL_malloc(rowBytes + pad);
	if (row == NULL) { sceIoClose(fd); return; }
	SDL_memset(row, 0, rowBytes + pad);

	for (y = h - 1; y >= 0; y -= 1)     /* BMP rows run bottom-up */
	{
		const uint8_t *src = rgba + ((size_t) y * w * 4);
		for (x = 0; x < w; x += 1)
		{
			row[(x * 3) + 0] = src[(x * 4) + 2];   /* B */
			row[(x * 3) + 1] = src[(x * 4) + 1];   /* G */
			row[(x * 3) + 2] = src[(x * 4) + 0];   /* R */
		}
		sceIoWrite(fd, row, rowBytes + pad);
	}
	SDL_free(row);
	sceIoClose(fd);
}

/* XNA's VertexPositionColorTexture. Positions are supplied already in clip
 * space and MatrixTransform is left as identity, which sidesteps any row- vs
 * column-major disagreement about the projection matrix -- not what this test
 * is trying to verify. */
typedef struct QuadVertex
{
	float x, y, z;
	uint32_t color;      /* RGBA bytes, as XNA's Color packs them */
	float u, v;
} QuadVertex;

static FNA3D_VertexElement quadElements[3] = {
	{ 0,  FNA3D_VERTEXELEMENTFORMAT_VECTOR3, FNA3D_VERTEXELEMENTUSAGE_POSITION, 0 },
	{ 12, FNA3D_VERTEXELEMENTFORMAT_COLOR,   FNA3D_VERTEXELEMENTUSAGE_COLOR, 0 },
	{ 16, FNA3D_VERTEXELEMENTFORMAT_VECTOR2,
	      FNA3D_VERTEXELEMENTUSAGE_TEXTURECOORDINATE, 0 },
};

/* Returns nonzero if the effect was loaded and prepared. */
static int load_sprite_effect(
	FNA3D_Device *device,
	FNA3D_Effect **effect,
	MOJOSHADER_effect **effectData
) {
	SceUID fd;
	uint8_t *code;
	int size;
	char msg[192];
	int i;

	fd = sceIoOpen(EFFECT_PATH, SCE_O_RDONLY, 0777);
	if (fd < 0)
	{
		smoke_info("no " EFFECT_PATH "; skipping the effect draw test");
		return 0;
	}
	size = (int) sceIoLseek(fd, 0, SCE_SEEK_END);
	sceIoLseek(fd, 0, SCE_SEEK_SET);
	if (size <= 0 || size > (1 << 20))
	{
		sceIoClose(fd);
		smoke_error("effect file has a bad size");
		return 0;
	}
	code = (uint8_t *) SDL_malloc((size_t) size);
	if (code == NULL) { sceIoClose(fd); return 0; }
	sceIoRead(fd, code, size);
	sceIoClose(fd);

	snprintf(msg, sizeof(msg), "loading SpriteEffect (%d bytes)", size);
	smoke_info(msg);

	*effect = NULL;
	*effectData = NULL;
	FNA3D_CreateEffect(device, code, (uint32_t) size, effect, effectData);
	SDL_free(code);

	if (*effect == NULL || *effectData == NULL)
	{
		smoke_error("FNA3D_CreateEffect failed -- see the Cg errors above");
		return 0;
	}

	snprintf(msg, sizeof(msg), "effect compiled: %d techniques, %d params",
	         (*effectData)->technique_count, (*effectData)->param_count);
	smoke_info(msg);

	/* MatrixTransform is the only parameter the vertex shader reads. Identity,
	 * for the reason in the QuadVertex comment. */
	for (i = 0; i < (*effectData)->param_count; i += 1)
	{
		const char *name = (*effectData)->params[i].value.name;
		if (name != NULL && SDL_strcmp(name, "MatrixTransform") == 0)
		{
			float *m = (float *) (*effectData)->params[i].value.values;
			if (m != NULL)
			{
				SDL_memset(m, 0, sizeof(float) * 16);
				m[0] = 1.0f; m[5] = 1.0f; m[10] = 1.0f; m[15] = 1.0f;
				smoke_info("MatrixTransform set to identity");
			}
			break;
		}
	}

	if ((*effectData)->technique_count > 0)
	{
		FNA3D_SetEffectTechnique(device, *effect, &(*effectData)->techniques[0]);
	}
	return 1;
}

/* ------------------------------------------------- VM-domain write semantics

   MODE_VM_PROBE measures what sceKernelAllocMemBlockForVM memory actually
   permits, because the port has been built on the vitasdk header's description
   of it and src/monovita/vita_codeman.h records, in as many words, that those
   semantics are UNVERIFIED ON HARDWARE. That note has now cost real time: the
   runtime dies on its first managed thread with a store into a JIT slab, at a
   pc that is identical in three independent coredumps, and the candidate
   explanations differ in what they demand of this API.

   WHY A PROBE AND NOT REASONING. The two leading explanations make opposite
   predictions and both are consistent with what the runtime does today:
     - "the domain must be closed to write" cannot be the whole story, since the
       runtime JITs thousands of methods on its main thread with the domain held
       open, and none of those writes fault.
     - "a synced range becomes read-only" is not obviously it either, because
       the codeman syncs the whole slab at creation and code written afterwards
       still executes.
   A measurement settles which, if either, is true. Guessing has already been
   tried.

   HOW A FAULT IS REPORTED. There is no signal delivery here, so a bad store
   kills the process outright -- no handler, no unwinding. Every step therefore
   logs what it is ABOUT to do before doing it, and the log is opened, written
   and closed per line, so it is on the card before the store executes. The
   first step without a matching "ok" is the one that faulted. That makes one
   run sufficient to locate the first failure, instead of one run per step.

   The last step deliberately writes from a SECOND thread while the main thread
   syncs, because that is the situation the runtime dies in and nothing before
   this point in the port has ever exercised it.

   STEP ORDER MATTERS, and the first version of this probe got it wrong. A step
   that faults ends the process and every measurement after it is simply never
   taken -- so a step believed capable of faulting belongs LAST, not in the
   middle. The original order put "store with the domain closed" second, it
   faulted, and the run therefore answered nothing about the open-domain
   behaviour it existed to measure. Fatal candidates now run at the end.

   MEASURED HERE (retail unit, firmware as reported in the dump's BUILD_VER):
     - Legal sizes: 4 MiB, 2 MiB and 1 MiB are accepted; 256 KiB, 64 KiB and
       4 KiB are all rejected with ILLEGAL_MEMBLOCK_SIZE. VM memory therefore
       comes in whole megabytes, which is why the codeman's slab is coarse.
     - Writing with the domain CLOSED faults. Closing the domain does not merely
       drop execute permission, it drops access altogether -- so the "close to
       write, open to execute" W^X scheme that vita_codeman.h floats as a
       fallback is not implementable on this firmware. The codeman is only
       correct today because it opens the domain during init, before the first
       slab exists, so it never writes to VM memory while closed. */

typedef struct {
	volatile unsigned char *target;
	volatile int            go;
	volatile int            wrote;
} vm_writer_arg_t;

/* Does a thread need to open the VM domain for ITSELF before it may write?
 *
 * vita_codeman.h asserts, from the vitasdk header documentation, that
 * OpenVMDomain is process-global. That was never measured, and if it is actually
 * per-thread it explains the port's hardware death completely and without any
 * race: the main thread opens the domain during init and can write code, and
 * every later thread cannot. The concurrency reading of steps 10-11 is also
 * consistent with a per-thread domain, because those writer threads never opened
 * it either -- so the two explanations must be separated by a test where nothing
 * is syncing at all. */
typedef struct {
	volatile unsigned char *target;
	volatile int            open_first;
	volatile int            go;
	volatile int            wrote;
	volatile int            open_rc;
} vm_thread_arg_t;

/* Logs each of its own sub-steps, so one run localises the restriction even
 * though a fault ends the process. The worker writes the log itself rather than
 * reporting back through the main thread, because it will not survive to
 * report. */
static int vm_domain_thread(SceSize argsz, void *argp)
{
	vm_thread_arg_t *a = *(vm_thread_arg_t **) argp;
	char m[160];
	SceUID myuid;
	void *mybase = NULL;
	int rc;

	(void) argsz;
	while (!a->go)
	{
		sceKernelDelayThread(200);
	}

	smoke_info("  worker: sceKernelOpenVMDomain from this thread");
	rc = sceKernelOpenVMDomain();
	snprintf(m, sizeof(m), "  worker: open returned 0x%08X", (unsigned) rc);
	smoke_info(m);

	smoke_info("  worker: allocate a VM block of MY OWN");
	myuid = sceKernelAllocMemBlockForVM("vm_worker", 1024u * 1024u);
	if (myuid < 0)
	{
		snprintf(m, sizeof(m), "  worker: alloc FAILED 0x%08X", (unsigned) myuid);
		smoke_error(m);
	}
	else
	{
		sceKernelGetMemBlockBase(myuid, &mybase);
		snprintf(m, sizeof(m), "  worker: my block base=%p", mybase);
		smoke_info(m);

		smoke_info("  worker: store into MY OWN block");
		((volatile unsigned char *) mybase)[0] = 0x66;
		smoke_info("  worker: store into my own block ok");
	}

	smoke_info("  worker: store into the MAIN thread's block  <-- the real question");
	a->target[0] = 0x77;
	smoke_info("  worker: store into the main thread's block ok");
	a->wrote = 1;
	return 0;
}

typedef struct {
	int (*fn)(void);
	volatile int go;
	volatile long calls;
	volatile int  bad;
} vm_exec_arg_t;

/* Runs already-synced code from the block while another thread syncs it.
 *
 * This distinguishes the two possible scopes of the concurrency problem, and
 * they need very different fixes. If only STORES fault during a sync, the port
 * can serialise its own code writes against its own flushes with a lock it
 * already owns. If EXECUTION faults too, then every thread running JIT-compiled
 * code has to be stopped for the duration of every icache flush -- which means
 * routing each flush through Mono's stop-the-world machinery. */
static int vm_exec_thread(SceSize argsz, void *argp)
{
	vm_exec_arg_t *a = *(vm_exec_arg_t **) argp;
	(void) argsz;
	while (!a->go)
	{
		sceKernelDelayThread(200);
	}
	while (a->go == 1)
	{
		if (a->fn() != 42)
		{
			a->bad = 1;
		}
		a->calls++;
	}
	return 0;
}

static int vm_writer_thread(SceSize argsz, void *argp)
{
	vm_writer_arg_t *a = *(vm_writer_arg_t **) argp;
	(void) argsz;
	while (!a->go)
	{
		sceKernelDelayThread(200);
	}
	/* If a concurrent sync makes this range momentarily unwritable, this store
	 * is where the process dies -- which is the result we are after. */
	a->target[0] = 0x5A;
	a->wrote = 1;
	return 0;
}

/* Can domain ownership be HANDED OVER between threads?
 *
 * If it can, the port has a cheap fix: serialise code emission with a mutex and
 * pass the domain around it, instead of marshalling every JIT write to one
 * dedicated thread. This worker runs after the main thread has closed the
 * domain, so its open should succeed where the earlier one failed. */
static int vm_handover_thread(SceSize argsz, void *argp)
{
	vm_thread_arg_t *a = *(vm_thread_arg_t **) argp;
	char m[160];
	int rc;

	(void) argsz;
	while (!a->go)
	{
		sceKernelDelayThread(200);
	}
	smoke_info("  handover worker: OpenVMDomain (main has closed it)");
	rc = sceKernelOpenVMDomain();
	a->open_rc = rc;
	snprintf(m, sizeof(m), "  handover worker: open returned 0x%08X", (unsigned) rc);
	smoke_info(m);

	smoke_info("  handover worker: store into the main thread's block");
	a->target[0] = 0x88;
	smoke_info("  handover worker: store ok -- ownership CAN move between threads");
	a->wrote = 1;

	sceKernelCloseVMDomain();
	smoke_info("  handover worker: closed the domain again");
	return 0;
}

#define RUN_FATAL_VM_STEPS 0

static void run_vm_probe(void)
{
	/* Sizes to try, largest first. A 64 KiB request is rejected outright with
	 * SCE_KERNEL_ERROR_ILLEGAL_MEMBLOCK_SIZE (0x80024B05), so VM memory has a
	 * coarser granularity than ordinary memblocks -- measured here rather than
	 * assumed, since the figure decides how finely the codeman could ever
	 * subdivide its slabs. */
	static const SceSize TRY[] = {
		4u * 1024u * 1024u, 2u * 1024u * 1024u, 1u * 1024u * 1024u,
		256u * 1024u, 64u * 1024u, 4u * 1024u
	};
	SceSize SLAB = 0;
	SceUID uid = -1;
	void *base = NULL;
	unsigned char *p;
	char msg[160];
	int rc;
	unsigned int ti;

	smoke_info("VM-domain probe: measuring what VM memory permits");

	smoke_info("step 1: which sizes does sceKernelAllocMemBlockForVM accept?");
	for (ti = 0; ti < sizeof(TRY) / sizeof(TRY[0]); ti++)
	{
		SceUID u = sceKernelAllocMemBlockForVM("vm_probe", TRY[ti]);
		snprintf(msg, sizeof(msg), "  %6uK -> %s0x%08X",
		         (unsigned) (TRY[ti] / 1024u), u < 0 ? "REJECTED " : "uid ",
		         (unsigned) u);
		smoke_info(msg);
		if (u >= 0)
		{
			if (uid < 0)
			{
				uid = u;            /* keep the largest that worked */
				SLAB = TRY[ti];
			}
			else
			{
				sceKernelFreeMemBlock(u);
			}
		}
	}
	if (uid < 0)
	{
		smoke_error("step 1 FAILED: no VM block size was accepted");
		return;
	}
	rc = sceKernelGetMemBlockBase(uid, &base);
	if (rc < 0 || base == NULL)
	{
		snprintf(msg, sizeof(msg), "step 1 base FAILED: 0x%08X", (unsigned) rc);
		smoke_error(msg);
		return;
	}
	p = (unsigned char *) base;
	snprintf(msg, sizeof(msg), "step 1 ok: uid=0x%08X base=%p", (unsigned) uid, base);
	smoke_info(msg);

	smoke_info("step 2: sceKernelOpenVMDomain");
	rc = sceKernelOpenVMDomain();
	snprintf(msg, sizeof(msg), "step 2 returned 0x%08X", (unsigned) rc);
	smoke_info(msg);

	smoke_info("step 3: store with the domain OPEN  <-- the port assumes this works");
	p[1] = 0x22;
	smoke_info("step 3 ok (writable while the domain is open)");

	smoke_info("step 4: sceKernelSyncVMDomain over the whole block");
	rc = sceKernelSyncVMDomain(uid, base, SLAB);
	snprintf(msg, sizeof(msg), "step 4 returned 0x%08X", (unsigned) rc);
	smoke_info(msg);

	smoke_info("step 5: store AFTER a sync  <-- does sync revoke write access?");
	p[2] = 0x33;
	smoke_info("step 5 ok (a synced range is still writable)");

	/* Thumb: movs r0,#42 ; bx lr. Written, synced, then called. If execution
	 * works the domain is doing its job; if it faults, the port's whole JIT
	 * story is wrong in a way no amount of allocator work would fix. */
	smoke_info("step 6: write a tiny Thumb function and sync it");
	p[0] = 0x2A; p[1] = 0x20;          /* movs r0, #42 */
	p[2] = 0x70; p[3] = 0x47;          /* bx lr        */
	rc = sceKernelSyncVMDomain(uid, base, 64);
	snprintf(msg, sizeof(msg), "step 6 sync returned 0x%08X", (unsigned) rc);
	smoke_info(msg);

	smoke_info("step 7: CALL it");
	{
		int (*fn)(void) = (int (*)(void)) (((uintptr_t) base) | 1u);
		int got = fn();
		snprintf(msg, sizeof(msg), "step 7 ok: returned %d (expected 42)", got);
		smoke_info(msg);
	}

	smoke_info("step 8: store again after executing from the block");
	p[8] = 0x44;
	smoke_info("step 8 ok");

	/* The case the runtime actually dies in: another thread writing code while
	 * this thread syncs. */
	smoke_info("step 9: a SECOND thread EXECUTES from the block while this "
	           "thread syncs");
	{
		vm_exec_arg_t earg;
		vm_exec_arg_t *eargp = &earg;
		SceUID eth;

		earg.fn = (int (*)(void)) (((uintptr_t) base) | 1u);
		earg.go = 0;
		earg.calls = 0;
		earg.bad = 0;
		eth = sceKernelCreateThread("vm_exec", vm_exec_thread,
		                            0x40, 0x4000, 0, 0, NULL);
		if (eth < 0)
		{
			snprintf(msg, sizeof(msg), "step 9 could not create a thread: 0x%08X",
			         (unsigned) eth);
			smoke_warn(msg);
		}
		else
		{
			sceKernelStartThread(eth, sizeof(eargp), &eargp);
			earg.go = 1;
			for (int i = 0; i < 400; i++)
			{
				sceKernelSyncVMDomain(uid, base, SLAB);
			}
			earg.go = 2;                       /* ask it to stop */
			sceKernelDelayThread(50000);
			snprintf(msg, sizeof(msg),
			         "step 9 ok: %ld call(s) completed during 400 syncs, %s",
			         (long) earg.calls,
			         earg.bad ? "SOME RETURNED THE WRONG VALUE"
			                  : "all returned 42");
			smoke_info(msg);
		}
	}

	/* Separate "per-thread domain" from "race with a sync". Nothing syncs during
	 * either of these two steps. The one expected to succeed runs first, so a
	 * fault in the second cannot mask it. */
	/* Step 10's answer is already recorded: a non-main thread cannot write VM
	 * memory at all -- it faults storing even into a block it allocated itself,
	 * with nothing syncing anywhere. It is fatal, so it is left out of the
	 * default run rather than masking every step after it. Flip this to re-take
	 * the measurement on another firmware. */
	if (RUN_FATAL_VM_STEPS)
		smoke_info("step 10: what may ANOTHER thread do with VM memory?");
	if (RUN_FATAL_VM_STEPS)
	{
		vm_thread_arg_t targ;
		vm_thread_arg_t *targp = &targ;
		SceUID tth;

		targ.target = p + 32;
		targ.open_first = 1;
		targ.go = 0;
		targ.wrote = 0;
		targ.open_rc = 0x7FFFFFFF;
		tth = sceKernelCreateThread("vm_dom_open", vm_domain_thread,
		                            0x40, 0x4000, 0, 0, NULL);
		if (tth < 0)
		{
			smoke_warn("step 10 could not create a thread");
		}
		else
		{
			sceKernelStartThread(tth, sizeof(targp), &targp);
			targ.go = 1;
			for (int i = 0; i < 300 && !targ.wrote; i++)
			{
				sceKernelDelayThread(2000);
			}
			snprintf(msg, sizeof(msg),
			         "step 10 %s: OpenVMDomain in-thread returned 0x%08X, store %s",
			         targ.wrote ? "ok" : "INCONCLUSIVE",
			         (unsigned) targ.open_rc,
			         targ.wrote ? "completed" : "never completed");
			smoke_info(msg);
		}
	}

	smoke_info("step 11: hand the domain OVER to another thread");
	{
		vm_thread_arg_t harg;
		vm_thread_arg_t *hargp = &harg;
		SceUID hth;

		harg.target = p + 64;
		harg.open_first = 0;
		harg.go = 0;
		harg.wrote = 0;
		harg.open_rc = 0x7FFFFFFF;
		hth = sceKernelCreateThread("vm_handover", vm_handover_thread,
		                            0x40, 0x4000, 0, 0, NULL);
		if (hth < 0)
		{
			smoke_warn("step 11 could not create a thread");
		}
		else
		{
			smoke_info("  main: CloseVMDomain, releasing ownership");
			sceKernelCloseVMDomain();
			sceKernelStartThread(hth, sizeof(hargp), &hargp);
			harg.go = 1;
			for (int i = 0; i < 400 && !harg.wrote; i++)
			{
				sceKernelDelayThread(2000);
			}
			snprintf(msg, sizeof(msg), "step 11 %s: handover open=0x%08X, store %s",
			         harg.wrote ? "ok" : "INCONCLUSIVE",
			         (unsigned) harg.open_rc,
			         harg.wrote ? "completed" : "never completed");
			smoke_info(msg);

			smoke_info("  main: re-open the domain for itself");
			rc = sceKernelOpenVMDomain();
			snprintf(msg, sizeof(msg), "  main: re-open returned 0x%08X", (unsigned) rc);
			smoke_info(msg);
			{
				int (*fn2)(void) = (int (*)(void)) (((uintptr_t) base) | 1u);
				snprintf(msg, sizeof(msg),
				         "  main: code in the block still runs, returned %d", fn2());
				smoke_info(msg);
			}
		}
	}

	/* THE question that decides whether handover is safe in a running runtime.
	 *
	 * Handing the domain between threads means it is briefly closed. If threads
	 * that are merely EXECUTING JIT code fault while it is closed, then every
	 * handover has to stop the world first, and the fix becomes expensive. If
	 * execution survives a closed domain, a plain mutex around ownership is
	 * enough and nothing else in the runtime has to change.
	 *
	 * Possibly fatal, so it runs after everything that is not. */
	smoke_info("step 12: EXECUTE with the domain CLOSED  <-- decides if handover "
	           "needs a stop-the-world");
	{
		int (*fn3)(void) = (int (*)(void)) (((uintptr_t) base) | 1u);
		int got3;

		sceKernelCloseVMDomain();
		smoke_info("  domain closed; calling into the block");
		got3 = fn3();
		snprintf(msg, sizeof(msg),
		         "step 12 ok: returned %d with the domain CLOSED -- execution does "
		         "NOT need the domain, so handover is safe without stopping threads",
		         got3);
		smoke_info(msg);
		rc = sceKernelOpenVMDomain();
		snprintf(msg, sizeof(msg), "  domain re-opened: 0x%08X", (unsigned) rc);
		smoke_info(msg);
	}

	/* Is the exclusion block-wide, or only over the range being synced?
	 *
	 * This decides the shape of the fix, so it is worth its own step. The
	 * runtime does NOT sync whole slabs when it flushes -- vita_codeman.c syncs
	 * just the range Mono wrote -- and it still died with a concurrent store. If
	 * exclusion were limited to the synced range, that death would need a
	 * different explanation (two overlapping ranges), and the fix could be as
	 * cheap as never syncing a range another thread might be inside. If it is
	 * block-wide, then any flush anywhere in a slab excludes every write to that
	 * slab, and the port has to serialise its code writes against its flushes.
	 *
	 * Sync 4 KiB at the very start; write a byte 1 KiB from the very end. The two
	 * ranges are megabytes apart inside one block. */
	smoke_info("step 10: sync the FIRST 4K while another thread writes near the END");
	{
		vm_writer_arg_t farg;
		vm_writer_arg_t *fargp = &farg;
		SceUID fth;

		farg.target = p + (SLAB - 1024u);
		farg.go = 0;
		farg.wrote = 0;
		fth = sceKernelCreateThread("vm_far", vm_writer_thread,
		                           0x40, 0x4000, 0, 0, NULL);
		if (fth < 0)
		{
			snprintf(msg, sizeof(msg), "step 10 could not create a thread: 0x%08X",
			         (unsigned) fth);
			smoke_warn(msg);
		}
		else
		{
			sceKernelStartThread(fth, sizeof(fargp), &fargp);
			farg.go = 1;
			for (int i = 0; i < 400; i++)
			{
				sceKernelSyncVMDomain(uid, base, 4096u);
			}
			for (int i = 0; i < 200 && !farg.wrote; i++)
			{
				sceKernelDelayThread(1000);
			}
			snprintf(msg, sizeof(msg),
			         "step 10 %s: the distant store %s -- exclusion is %s",
			         farg.wrote ? "ok" : "INCONCLUSIVE",
			         farg.wrote ? "completed" : "never completed",
			         farg.wrote ? "limited to the synced range" : "unknown");
			smoke_info(msg);
		}
	}

	smoke_info("step 11: a SECOND thread stores while this thread syncs");
	{
		vm_writer_arg_t arg;
		vm_writer_arg_t *argp = &arg;
		SceUID th;

		arg.target = p + 16;
		arg.go = 0;
		arg.wrote = 0;
		th = sceKernelCreateThread("vm_writer", vm_writer_thread,
		                           0x40, 0x4000, 0, 0, NULL);
		if (th < 0)
		{
			snprintf(msg, sizeof(msg), "step 10 could not create a thread: 0x%08X",
			         (unsigned) th);
			smoke_warn(msg);
		}
		else
		{
			sceKernelStartThread(th, sizeof(argp), &argp);
			arg.go = 1;
			for (int i = 0; i < 400; i++)
			{
				sceKernelSyncVMDomain(uid, base, SLAB);
			}
			for (int i = 0; i < 200 && !arg.wrote; i++)
			{
				sceKernelDelayThread(1000);
			}
			snprintf(msg, sizeof(msg), "step 11 %s (the other thread's store %s)",
			         arg.wrote ? "ok" : "INCONCLUSIVE",
			         arg.wrote ? "completed" : "never completed");
			smoke_info(msg);
		}
	}

	/* LAST, because it is expected to be fatal: a store to VM memory with the
	 * domain closed. Measured once already; kept so the finding can be
	 * re-confirmed on another firmware without rewriting the probe. Everything
	 * above has been reported by now, so losing the process here costs nothing. */
	smoke_info("step 12 (expected to be FATAL): store with the domain CLOSED");
	sceKernelCloseVMDomain();
	p[4] = 0x11;
	smoke_info("step 12 ok -- writable with the domain closed, which contradicts "
	           "the earlier measurement; re-check the codeman's assumptions");

	smoke_info("VM-domain probe: finished -- every step above completed");
	sceKernelFreeMemBlock(uid);
}

int main(int argc, char **argv)
{
	FNA3D_PresentationParameters presentation;
	FNA3D_Device *device;
	FNA3D_Vec4 clearColor;
	FNA3D_Texture *texture;
	FNA3D_Buffer *vertexBuffer;
	FNA3D_Buffer *quadVertices = NULL;
	FNA3D_Buffer *quadIndices = NULL;
	FNA3D_Effect *spriteEffect = NULL;
	MOJOSHADER_effect *spriteEffectData = NULL;
	MOJOSHADER_effectStateChanges stateChanges;
	FNA3D_VertexBufferBinding quadBinding;
	FNA3D_SamplerState quadSampler;
	FNA3D_BlendState quadBlend;
	FNA3D_DepthStencilState quadDepth;
	FNA3D_RasterizerState quadRaster;
	FNA3D_Texture *quadTexture = NULL;
	FNA3D_Texture *dxtTexture = NULL;
	/* Celeste renders its whole frame into a 320x180 target and upscales, so
	 * this is the single most important path to prove after plain drawing. */
	FNA3D_Texture *renderTarget = NULL;
	FNA3D_Renderbuffer *rtDepth = NULL;
	FNA3D_RenderTargetBinding rtBinding;
	int haveEffect = 0;
	int rtOk = 0;
	/* Celeste's HUD and wipe targets are 1922x1082 -- larger than the screen,
	 * and the one size whose content has never appeared on screen. */
	int rtWidth = 320, rtHeight = 180;
	char rtMsg[64];
	int testMode;
	SDL_Window *window;
	SceCtrlData pad;
	uint32_t windowFlags = 0;
	uint32_t pixels[16 * 16];
	int frame = 0;
	int i;

	(void) argc;
	(void) argv;

	/* Start the log fresh so a run's output is not confused with the last one. */
	sceIoRemove(SMOKE_LOG);
	FNA3D_HookLogFunctions(smoke_info, smoke_warn, smoke_error);
	smoke_info("celeste-vita graphics smoke test");
	testMode = read_test_mode();
	if (testMode == MODE_VM_PROBE)
	{
		/* Deliberately before any graphics setup: this probe needs no device,
		 * and keeping it independent means a graphics regression cannot be
		 * mistaken for a VM-domain result. */
		run_vm_probe();
		sceKernelExitProcess(0);
		return 0;
	}
	if (testMode == MODE_RT_HIRES)
	{
		rtWidth = 1922;
		rtHeight = 1082;
	}
	{
		char msg[96];
		static const char *names[] = {
			"clear only", "quad direct to backbuffer", "render target + composite",
			"two backbuffer scenes, no RT", "render to RT, never sampled",
			"texture format/type probe", "DXT5 quad direct to backbuffer",
			"clear the RT only, then composite"
		};
		snprintf(msg, sizeof(msg), "test mode %d (%s)", testMode,
		         (testMode >= 0 && testMode <= MODE_RT_CLEAR_ONLY)
		             ? names[testMode] : "unknown");
		smoke_info(msg);
	}

	SDL_SetMainReady();
	if (SDL_Init(SDL_INIT_VIDEO) != 0)
	{
		smoke_error(SDL_GetError());
		return 1;
	}

	windowFlags = FNA3D_PrepareWindowAttributes();
	window = SDL_CreateWindow(
		"celeste-vita smoketest",
		SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED,
		960, 544,
		windowFlags
	);
	if (window == NULL)
	{
		SDL_Quit();
		return 1;
	}

	SDL_memset(&presentation, 0, sizeof(presentation));
	presentation.backBufferWidth = 960;
	presentation.backBufferHeight = 544;
	presentation.backBufferFormat = FNA3D_SURFACEFORMAT_COLOR;
	presentation.multiSampleCount = 0;
	presentation.deviceWindowHandle = window;
	presentation.isFullScreen = 1;
	presentation.depthStencilFormat = FNA3D_DEPTHFORMAT_D24S8;
	presentation.presentationInterval = FNA3D_PRESENTINTERVAL_ONE;
	presentation.displayOrientation = FNA3D_DISPLAYORIENTATION_DEFAULT;
	presentation.renderTargetUsage = FNA3D_RENDERTARGETUSAGE_DISCARDCONTENTS;

	device = FNA3D_CreateDevice(&presentation, 1);
	if (device == NULL)
	{
		/* The overwhelmingly likely cause is the runtime Cg compiler: the
		 * driver's clear shaders are compiled on device, and that needs
		 * libshacccg.suprx installed. Say so rather than just failing. */
		smoke_error(
			"FNA3D_CreateDevice failed. If the log above mentions the Cg "
			"compiler, install libshacccg.suprx to ur0:data/libshacccg.suprx"
		);
		SDL_DestroyWindow(window);
		SDL_Quit();
		return 1;
	}
	smoke_info("device created; clearing. START exits.");

	if (testMode == MODE_FORMAT_PROBE)
	{
		/* GXM is initialised by now (FNA3D_CreateDevice does it), which
		 * sceGxmMapMemory requires. The probe answers a static API question, so
		 * there is nothing to render and nothing to wait for. */
		run_format_probe();
		FNA3D_DestroyDevice(device);
		SDL_DestroyWindow(window);
		SDL_Quit();
		return 0;
	}

	/* Exercise the resource paths too, so a regression in texture or buffer
	 * allocation shows up here rather than deep inside the game. */
	for (i = 0; i < 16 * 16; i += 1)
	{
		pixels[i] = 0xFF00FF00u;
	}
	texture = FNA3D_CreateTexture2D(device, FNA3D_SURFACEFORMAT_COLOR, 16, 16, 1, 0);
	if (texture != NULL)
	{
		FNA3D_SetTextureData2D(device, texture, 0, 0, 16, 16, 0, pixels, sizeof(pixels));
	}
	else
	{
		smoke_error("CreateTexture2D returned NULL");
	}
	vertexBuffer = FNA3D_GenVertexBuffer(device, 1, FNA3D_BUFFERUSAGE_WRITEONLY, 4096);
	if (vertexBuffer == NULL)
	{
		smoke_error("GenVertexBuffer returned NULL");
	}
	else
	{
		/* Exercise the renaming path that the review found broken: several
		 * discarding uploads in a row must each land in their own slot. */
		int32_t discard;
		for (discard = 0; discard < 8; discard += 1)
		{
			FNA3D_SetVertexBufferData(
				device, vertexBuffer, 0, pixels, 16, 4, 4,
				FNA3D_SETDATAOPTIONS_DISCARD
			);
		}
		smoke_info("8 discarding buffer uploads survived");
	}

	/* --- the real pipeline test --------------------------------------- */
	haveEffect = load_sprite_effect(device, &spriteEffect, &spriteEffectData);
	if (haveEffect)
	{
		static const QuadVertex verts[4] = {
			/* A centred quad, already in clip space. Vertex colour is white so
			 * the drawn colour is the texture's, making the check unambiguous. */
			{ -0.5f, -0.5f, 0.0f, 0xFFFFFFFFu, 0.0f, 1.0f },
			{  0.5f, -0.5f, 0.0f, 0xFFFFFFFFu, 1.0f, 1.0f },
			{ -0.5f,  0.5f, 0.0f, 0xFFFFFFFFu, 0.0f, 0.0f },
			{  0.5f,  0.5f, 0.0f, 0xFFFFFFFFu, 1.0f, 0.0f },
		};
		static const uint16_t idx[6] = { 0, 1, 2, 2, 1, 3 };
		uint32_t texel[8 * 8];
		int i;

		/* Solid, saturated, and not a colour the clear ever produces, so the
		 * checker can tell "the quad drew" from "the clear drew". */
		for (i = 0; i < 8 * 8; i += 1)
		{
			texel[i] = 0xFF20C040u;   /* RGBA: r=0x40 g=0xC0 b=0x20 a=0xFF */
		}
		quadTexture = FNA3D_CreateTexture2D(
			device, FNA3D_SURFACEFORMAT_COLOR, 8, 8, 1, 0
		);
		if (quadTexture != NULL)
		{
			FNA3D_SetTextureData2D(device, quadTexture, 0, 0, 8, 8, 0,
			                       texel, sizeof(texel));
		}

		quadVertices = FNA3D_GenVertexBuffer(
			device, 0, FNA3D_BUFFERUSAGE_WRITEONLY, sizeof(verts)
		);
		quadIndices = FNA3D_GenIndexBuffer(
			device, 0, FNA3D_BUFFERUSAGE_WRITEONLY, sizeof(idx)
		);
		if (quadVertices != NULL && quadIndices != NULL)
		{
			FNA3D_SetVertexBufferData(
				device, quadVertices, 0, (void *) verts, 4,
				sizeof(QuadVertex), sizeof(QuadVertex),
				FNA3D_SETDATAOPTIONS_NONE
			);
			FNA3D_SetIndexBufferData(
				device, quadIndices, 0, (void *) idx, sizeof(idx),
				FNA3D_SETDATAOPTIONS_NONE
			);
		}

		SDL_memset(&quadBinding, 0, sizeof(quadBinding));
		quadBinding.vertexBuffer = quadVertices;
		quadBinding.vertexDeclaration.vertexStride = sizeof(QuadVertex);
		quadBinding.vertexDeclaration.elementCount = 3;
		quadBinding.vertexDeclaration.elements = quadElements;
		quadBinding.vertexOffset = 0;
		quadBinding.instanceFrequency = 0;

		SDL_memset(&quadSampler, 0, sizeof(quadSampler));
		quadSampler.filter = FNA3D_TEXTUREFILTER_POINT;
		quadSampler.addressU = FNA3D_TEXTUREADDRESSMODE_CLAMP;
		quadSampler.addressV = FNA3D_TEXTUREADDRESSMODE_CLAMP;
		quadSampler.addressW = FNA3D_TEXTUREADDRESSMODE_CLAMP;
		quadSampler.maxAnisotropy = 1;

		SDL_memset(&quadBlend, 0, sizeof(quadBlend));
		quadBlend.colorSourceBlend = FNA3D_BLEND_ONE;
		quadBlend.colorDestinationBlend = FNA3D_BLEND_ZERO;
		quadBlend.alphaSourceBlend = FNA3D_BLEND_ONE;
		quadBlend.alphaDestinationBlend = FNA3D_BLEND_ZERO;
		quadBlend.colorWriteEnable = FNA3D_COLORWRITECHANNELS_ALL;
		quadBlend.multiSampleMask = -1;

		SDL_memset(&quadDepth, 0, sizeof(quadDepth));
		quadDepth.depthBufferEnable = 0;
		quadDepth.depthBufferFunction = FNA3D_COMPAREFUNCTION_ALWAYS;

		SDL_memset(&quadRaster, 0, sizeof(quadRaster));
		quadRaster.cullMode = FNA3D_CULLMODE_NONE;
		quadRaster.fillMode = FNA3D_FILLMODE_SOLID;

		/* --- render target ------------------------------------------ */
		renderTarget = FNA3D_CreateTexture2D(
			device, FNA3D_SURFACEFORMAT_COLOR, rtWidth, rtHeight, 1, 1
		);
		if (renderTarget != NULL)
		{
			SDL_memset(&rtBinding, 0, sizeof(rtBinding));
			rtBinding.type = FNA3D_RENDERTARGET_TYPE_2D;
			rtBinding.twod.width = rtWidth;
			rtBinding.twod.height = rtHeight;
			rtBinding.levelCount = 1;
			rtBinding.multiSampleCount = 0;
			rtBinding.texture = renderTarget;
			rtBinding.colorBuffer = NULL;
			rtOk = 1;
			snprintf(rtMsg, sizeof(rtMsg), "render target %dx%d created",
			         rtWidth, rtHeight);
			smoke_info(rtMsg);
		}
		else
		{
			smoke_error("CreateTexture2D(isRenderTarget) failed");
		}

		/* --- a DXT5 texture ----------------------------------------- */
		/* The packager transcodes every atlas to DXT, so GXM sampling UBC3
		 * correctly is on the critical path.
		 *
		 * Four 4x4 blocks, one per quadrant, each a different solid colour:
		 * colour0 == colour1 with all-zero indices selects colour0 for every
		 * texel, and alpha0 == alpha1 == 255 likewise.
		 *
		 * The colours differ deliberately. This texture used to be one colour
		 * repeated, which proved that UBC3 sampling produces the right *colour*
		 * -- and proved nothing at all about the swizzled block layout, because
		 * every permutation of identical blocks looks identical. Distinct
		 * quadrants make the layout visible: drawn to the screen the result must
		 * read red, green / blue, white in reading order, and a transposed
		 * Morton interleave shows up immediately as red, blue / green, white. */
		{
			uint8_t dxt[64];
			/* RGB565, one per block in linear (row-major) block order. */
			static const uint16_t quad565[4] = {
				(uint16_t) ((31 <<  11) | ( 0 << 5) |  0),   /* red    */
				(uint16_t) (( 0 <<  11) | (63 << 5) |  0),   /* green  */
				(uint16_t) (( 0 <<  11) | ( 0 << 5) | 31),   /* blue   */
				(uint16_t) 0xFFFF                            /* white  */
			};
			int b;
			for (b = 0; b < 4; b += 1)
			{
				uint8_t *blk = dxt + (b * 16);
				uint16_t c565 = quad565[b];
				blk[0] = 0xFF;                    /* alpha0 */
				blk[1] = 0xFF;                    /* alpha1 */
				SDL_memset(blk + 2, 0, 6);        /* alpha indices -> alpha0 */
				blk[8]  = (uint8_t) (c565 & 0xFF);
				blk[9]  = (uint8_t) (c565 >> 8);
				blk[10] = (uint8_t) (c565 & 0xFF);
				blk[11] = (uint8_t) (c565 >> 8);
				SDL_memset(blk + 12, 0, 4);       /* colour indices -> colour0 */
			}
			dxtTexture = FNA3D_CreateTexture2D(
				device, FNA3D_SURFACEFORMAT_DXT5, 8, 8, 1, 0
			);
			if (dxtTexture != NULL)
			{
				FNA3D_SetTextureData2D(device, dxtTexture, 0, 0, 8, 8, 0,
				                       dxt, sizeof(dxt));
				smoke_info("DXT5 (UBC3) texture uploaded:"
				           " red,green / blue,white in block order");
			}
			else
			{
				smoke_error("DXT5 texture creation failed");
			}
		}

		smoke_info("effect draw test prepared");
	}

	sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);

	while (1)
	{
		SDL_memset(&pad, 0, sizeof(pad));
		sceCtrlPeekBufferPositive(0, &pad, 1);
		if (pad.buttons & SCE_CTRL_START)
		{
			break;
		}

		clearColor.x = (float) ((frame % 180) / 180.0);
		clearColor.y = 0.15f;
		clearColor.z = 1.0f - (float) ((frame % 180) / 180.0);
		clearColor.w = 1.0f;

		FNA3D_Clear(
			device,
			(FNA3D_ClearOptions) (FNA3D_CLEAROPTIONS_TARGET |
			                      FNA3D_CLEAROPTIONS_DEPTHBUFFER),
			&clearColor,
			1.0f,
			0
		);
		/* Mode 3: a second scene on the backbuffer, with no render target
		 * involved at all. If this faults, the cause is opening more than one
		 * scene per display buffer per frame, not anything about the RT. */
		if (testMode == MODE_TWO_SCENES && haveEffect && quadVertices != NULL)
		{
			FNA3D_Vec4 second;
			second.x = 0.2f; second.y = 0.4f; second.z = 0.2f; second.w = 1.0f;
			FNA3D_SetBlendState(device, &quadBlend);
			FNA3D_SetDepthStencilState(device, &quadDepth);
			FNA3D_ApplyRasterizerState(device, &quadRaster);
			SDL_memset(&stateChanges, 0, sizeof(stateChanges));
			FNA3D_ApplyEffect(device, spriteEffect, 0, &stateChanges);
			FNA3D_VerifySampler(device, 0, quadTexture, &quadSampler);
			FNA3D_ApplyVertexBufferBindings(device, &quadBinding, 1, 1, 0);
			FNA3D_DrawIndexedPrimitives(
				device, FNA3D_PRIMITIVETYPE_TRIANGLELIST,
				0, 0, 4, 0, 2, quadIndices, FNA3D_INDEXELEMENTSIZE_16BIT
			);
			/* Force the scene to close and a second one to open, without
			 * touching a render target. */
			FNA3D_ReadBackbuffer(device, 0, 0, 1, 1, &second, 4);
			FNA3D_Clear(device, FNA3D_CLEAROPTIONS_TARGET, &second, 1.0f, 0);
			FNA3D_ApplyVertexBufferBindings(device, &quadBinding, 1, 1, 0);
			FNA3D_DrawIndexedPrimitives(
				device, FNA3D_PRIMITIVETYPE_TRIANGLELIST,
				0, 0, 4, 0, 2, quadIndices, FNA3D_INDEXELEMENTSIZE_16BIT
			);
		}
		/* Mode 6: like mode 1, but sampling the DXT5 texture instead of the
		 * RGBA one. Mode 1 is known good, so this isolates UBC sampling from
		 * the render-target round trip -- with both in one draw, a black result
		 * does not say which half is at fault. */
		else if (testMode == MODE_DXT_DIRECT && haveEffect &&
		         quadVertices != NULL && dxtTexture != NULL)
		{
			FNA3D_SetBlendState(device, &quadBlend);
			FNA3D_SetDepthStencilState(device, &quadDepth);
			FNA3D_ApplyRasterizerState(device, &quadRaster);
			SDL_memset(&stateChanges, 0, sizeof(stateChanges));
			FNA3D_ApplyEffect(device, spriteEffect, 0, &stateChanges);
			FNA3D_VerifySampler(device, 0, dxtTexture, &quadSampler);
			FNA3D_ApplyVertexBufferBindings(device, &quadBinding, 1, 1, 0);
			FNA3D_DrawIndexedPrimitives(
				device, FNA3D_PRIMITIVETYPE_TRIANGLELIST,
				0, 0, 4, 0, 2, quadIndices, FNA3D_INDEXELEMENTSIZE_16BIT
			);
		}
		/* Mode 1: straight to the backbuffer, one scene. */
		else if (testMode == MODE_QUAD_DIRECT && haveEffect && quadVertices != NULL)
		{
			FNA3D_SetBlendState(device, &quadBlend);
			FNA3D_SetDepthStencilState(device, &quadDepth);
			FNA3D_ApplyRasterizerState(device, &quadRaster);
			SDL_memset(&stateChanges, 0, sizeof(stateChanges));
			FNA3D_ApplyEffect(device, spriteEffect, 0, &stateChanges);
			FNA3D_VerifySampler(device, 0, quadTexture, &quadSampler);
			FNA3D_ApplyVertexBufferBindings(device, &quadBinding, 1, 1, 0);
			FNA3D_DrawIndexedPrimitives(
				device, FNA3D_PRIMITIVETYPE_TRIANGLELIST,
				0, 0, 4, 0, 2, quadIndices, FNA3D_INDEXELEMENTSIZE_16BIT
			);
		}
		else if ((testMode == MODE_RT_COMPOSITE || testMode == MODE_RT_WRITE_ONLY ||
		          testMode == MODE_RT_CLEAR_ONLY || testMode == MODE_RT_HIRES) &&
		         haveEffect && quadVertices != NULL && quadIndices != NULL && rtOk)
		{
			/* Pass 1: draw the quad into the render target. */
			FNA3D_Vec4 rtClear;

			/* Each stage announces itself once. A GPU fault takes the console
			 * down without any error, so the last line in the log is the only
			 * evidence of which stage was executing. */
			if (frame == 0) smoke_info("stage: bind render target");
			if (testMode == MODE_RT_CLEAR_ONLY)
			{
				rtClear.x = 1.0f; rtClear.y = 0.0f; rtClear.z = 0.0f; rtClear.w = 1.0f;
			}
			else
			{
				rtClear.x = 0.0f; rtClear.y = 0.0f; rtClear.z = 0.35f; rtClear.w = 1.0f;
			}


			FNA3D_SetRenderTargets(device, &rtBinding, 1, NULL,
			                       FNA3D_DEPTHFORMAT_NONE, 0);
			{
				FNA3D_Viewport rtView;
				rtView.x = 0; rtView.y = 0;
				rtView.w = rtWidth; rtView.h = rtHeight;
				rtView.minDepth = 0.0f; rtView.maxDepth = 1.0f;
				FNA3D_SetViewport(device, &rtView);
			}
			FNA3D_Clear(device, FNA3D_CLEAROPTIONS_TARGET, &rtClear, 1.0f, 0);

			FNA3D_SetBlendState(device, &quadBlend);
			FNA3D_SetDepthStencilState(device, &quadDepth);
			FNA3D_ApplyRasterizerState(device, &quadRaster);
			SDL_memset(&stateChanges, 0, sizeof(stateChanges));
			FNA3D_ApplyEffect(device, spriteEffect, 0, &stateChanges);
			if (testMode != MODE_RT_CLEAR_ONLY)
			{
				if (dxtTexture != NULL)
				{
					/* Sample the DXT5 texture here so one draw proves both the
					 * render target and UBC3 sampling. */
					FNA3D_VerifySampler(device, 0, dxtTexture, &quadSampler);
				}
				FNA3D_ApplyVertexBufferBindings(device, &quadBinding, 1, 1, 0);
				FNA3D_DrawIndexedPrimitives(
					device, FNA3D_PRIMITIVETYPE_TRIANGLELIST,
					0, 0, 4, 0, 2, quadIndices, FNA3D_INDEXELEMENTSIZE_16BIT
				);
			}
			if (frame == 0) smoke_info("stage: RT draw done, resolving");
			FNA3D_ResolveTarget(device, &rtBinding);

			if (frame == 0)
			{
				/* Read the target's own memory. If this shows the clear colour
				 * and the quad, the GPU did write the target and any black on
				 * screen is a sampling fault; if it shows black, the write side
				 * is at fault. One log line settles which half to look at. */
				uint32_t probe[4];
				char msg[192];

				memset(probe, 0xCD, sizeof(probe));
				FNA3D_GetTextureData2D(device, renderTarget,
				                       0, 0, 2, 2, 0, probe, sizeof(probe));
				snprintf(msg, sizeof(msg),
				         "RT readback at (0,0): %08X %08X / %08X %08X"
				         " (expect the 0,0,0.35 clear)",
				         (unsigned int) probe[0], (unsigned int) probe[1],
				         (unsigned int) probe[2], (unsigned int) probe[3]);
				smoke_info(msg);

				memset(probe, 0xCD, sizeof(probe));
				FNA3D_GetTextureData2D(device, renderTarget,
				                       160, 90, 2, 2, 0, probe, sizeof(probe));
				snprintf(msg, sizeof(msg),
				         "RT readback at centre: %08X %08X / %08X %08X"
				         " (expect the DXT5 green)",
				         (unsigned int) probe[0], (unsigned int) probe[1],
				         (unsigned int) probe[2], (unsigned int) probe[3]);
				smoke_info(msg);
			}

			/* Mode 4 never samples the target: it isolates writing to it. */
			if (testMode == MODE_RT_WRITE_ONLY)
			{
				FNA3D_SetRenderTargets(device, NULL, 0, NULL,
				                       FNA3D_DEPTHFORMAT_NONE, 0);
			}
			else
			{

			/* Pass 2: back to the screen, and draw the target over the clear so
			 * the captured frame shows the round trip. */
			if (frame == 0) smoke_info("stage: back to backbuffer");
			FNA3D_SetRenderTargets(device, NULL, 0, NULL,
			                       FNA3D_DEPTHFORMAT_NONE, 0);
			{
				FNA3D_Viewport bbView;
				bbView.x = 0; bbView.y = 0;
				bbView.w = 960; bbView.h = 544;
				bbView.minDepth = 0.0f; bbView.maxDepth = 1.0f;
				FNA3D_SetViewport(device, &bbView);
			}
			FNA3D_SetBlendState(device, &quadBlend);
			FNA3D_SetDepthStencilState(device, &quadDepth);
			FNA3D_ApplyRasterizerState(device, &quadRaster);

			SDL_memset(&stateChanges, 0, sizeof(stateChanges));
			FNA3D_ApplyEffect(device, spriteEffect, 0, &stateChanges);

			FNA3D_SetDepthStencilState(device, &quadDepth);
			FNA3D_ApplyRasterizerState(device, &quadRaster);
			SDL_memset(&stateChanges, 0, sizeof(stateChanges));
			FNA3D_ApplyEffect(device, spriteEffect, 0, &stateChanges);
			FNA3D_VerifySampler(device, 0, renderTarget, &quadSampler);
			FNA3D_ApplyVertexBufferBindings(device, &quadBinding, 1, 1, 0);
			FNA3D_DrawIndexedPrimitives(
				device, FNA3D_PRIMITIVETYPE_TRIANGLELIST,
				0, 0, 4, 0, 2, quadIndices, FNA3D_INDEXELEMENTSIZE_16BIT
			);
			if (frame == 0) smoke_info("stage: composite done, frame 0 complete");
			}
		}

		FNA3D_SwapBuffers(device, NULL, NULL, window);

		/* Tell the system we are alive. Without this the screen dims and the
		 * console suspends after a couple of minutes of no button input, which
		 * kills any unattended run. The real game needs this too. */
		sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);

		frame += 1;
		/* Per-frame for the first few, then sparsely. A GPU fault takes the
		 * console down with no error, so the last line written is the only
		 * evidence of when it died -- and *when* is the whole question here:
		 * frame 1 means per-frame state, frame 3 means display-buffer rotation
		 * (there are three), much later means resource exhaustion. */
		if (frame <= 8 || (frame % 30) == 0)
		{
			char msg[64];
			snprintf(msg, sizeof(msg), "frame %d presented", frame);
			smoke_info(msg);
		}
		if (frame == 60)
		{
			smoke_info("60 frames presented without a hang");
		}

		/* Capture one frame so the result can be verified from a PC instead of
		 * by looking at the console. Done once, at a frame whose clear colour
		 * is known, so the checker can assert an actual value. */
		if (frame == CAPTURE_FRAME)
		{
			int32_t w = 0, h = 0;
			uint8_t *pixels;
			FNA3D_GetBackbufferSize(device, &w, &h);
			pixels = (uint8_t *) SDL_malloc((size_t) w * h * 4);
			if (pixels != NULL)
			{
				char msg[160];
				FNA3D_ReadBackbuffer(device, 0, 0, w, h, pixels, w * h * 4);
				write_bmp(CAPTURE_PATH, pixels, w, h);
				snprintf(msg, sizeof(msg),
				         "captured frame %d to %s; expected clear colour "
				         "r=%.3f g=%.3f b=%.3f",
				         CAPTURE_FRAME, CAPTURE_PATH,
				         (double) clearColor.x, (double) clearColor.y,
				         (double) clearColor.z);
				smoke_info(msg);
				SDL_free(pixels);
			}
		}
	}

	if (rtDepth != NULL) FNA3D_AddDisposeRenderbuffer(device, rtDepth);
	if (renderTarget != NULL) FNA3D_AddDisposeTexture(device, renderTarget);
	if (dxtTexture != NULL) FNA3D_AddDisposeTexture(device, dxtTexture);
	if (quadIndices != NULL) FNA3D_AddDisposeIndexBuffer(device, quadIndices);
	if (quadVertices != NULL) FNA3D_AddDisposeVertexBuffer(device, quadVertices);
	if (quadTexture != NULL) FNA3D_AddDisposeTexture(device, quadTexture);
	if (spriteEffect != NULL) FNA3D_AddDisposeEffect(device, spriteEffect);
	if (vertexBuffer != NULL) FNA3D_AddDisposeVertexBuffer(device, vertexBuffer);
	if (texture != NULL) FNA3D_AddDisposeTexture(device, texture);
	FNA3D_DestroyDevice(device);
	SDL_DestroyWindow(window);
	SDL_Quit();
	sceKernelExitProcess(0);
	return 0;
}
