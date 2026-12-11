/* vita_aot_loader.c — load prelinked Mono AOT images into executable memory.
 *
 * scripts/build-aot.sh compiles the player's own Celeste.exe and FNA.dll with
 * Mono's LLVM backend on a PC and combines the two halves of each image (Mono's
 * tables and LLVM's methods) with `ld -r` into one ARM ELF relocatable object:
 * ux0:data/Celeste/aot/<Assembly>.o. Nothing derived from the game ships in the
 * VPK; without these files the runtime simply JIT-compiles as before.
 *
 * This file is a minimal static linker for those objects. Code and read-only data
 * go in one VM-domain block (vita_codeman_alloc_image), so they are executable and
 * covered by the code manager's flush/ownership tracking; .data/.bss go on the heap.
 * The C++ unwind tables are not loaded. Relocations are
 * the handful a non-PIC ARM object uses; out-of-range or interworking branches to
 * firmware/newlib functions go through veneers at the end of the block. The image
 * is then handed to mono_aot_register_module before its assembly loads, and Mono
 * checks the assembly GUID itself, so an image built from a different game
 * binary is ignored rather than run.
 *
 * Markers: no-aot.txt disables loading (same binary, for A/B measurement);
 * aot-skip.txt lists assembly names whose images are not loaded. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#ifndef VITA_AOT_HOST_TEST
#include <malloc.h>
#endif
#include <stdlib.h>
#include <string.h>
#ifndef VITA_AOT_HOST_TEST
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#endif

#ifdef VITA_AOT_HOST_TEST
/* tools/tests/aot_loader_test.c supplies these and links at a fixed address. */
#include "aot_loader_host.h"
#else
#include "vita_codeman.h"
extern void monovita_logf (const char *fmt, ...);
extern void mono_aot_register_module (void **aot_info);
extern void monovita_host_log_flush (void) __attribute__ ((weak));
#define AOT_IMAGE_VBASE(image) ((uint32_t) (uintptr_t) (image))
#define AOT_DATA_VBASE(data) ((uint32_t) (uintptr_t) (data))
#define AOT_DATA_ALLOC(size) memalign (16, (size))
#define AOT_DATA_FREE(p) free (p)
#endif

/* MONO_AOT_FILE_VERSION in ext/mono/mono/mini/aot-runtime.h (internal header). */
#define AOT_FILE_VERSION 172

/* ---- ELF32 ------------------------------------------------------------ */
typedef struct { unsigned char e_ident[16]; uint16_t e_type, e_machine; uint32_t e_version, e_entry, e_phoff, e_shoff, e_flags; uint16_t e_ehsize, e_phentsize, e_phnum, e_shentsize, e_shnum, e_shstrndx; } Elf32_Ehdr;
typedef struct { uint32_t sh_name, sh_type, sh_flags, sh_addr, sh_offset, sh_size, sh_link, sh_info, sh_addralign, sh_entsize; } Elf32_Shdr;
typedef struct { uint32_t st_name, st_value, st_size; unsigned char st_info, st_other; uint16_t st_shndx; } Elf32_Sym;
typedef struct { uint32_t r_offset, r_info; } Elf32_Rel;

#define SHT_PROGBITS 1
#define SHT_SYMTAB   2
#define SHT_NOBITS   8
#define SHT_REL      9
#define SHT_ARM_EXIDX 0x70000001
#define SHF_ALLOC    2
#define SHN_UNDEF    0
#define SHN_ABS      0xfff1
#define STT_FUNC     2

#define R_ARM_NONE         0
#define R_ARM_ABS32        2
#define R_ARM_REL32        3
#define R_ARM_CALL        28
#define R_ARM_JUMP24      29
#define R_ARM_V4BX        40
#define R_ARM_PREL31      42
#define R_ARM_MOVW_ABS_NC 43
#define R_ARM_MOVT_ABS    44

/* ---- external symbols the AOT code may reference ------------------------ */
#ifndef VITA_AOT_HOST_TEST
/* Compiler helpers: referenced by LLVM for 64-bit and integer division on a
 * core without SDIV. Declared, not called, so only their addresses are taken. */
extern void sincos (double, double *, double *);
extern void sincosf (float, float *, float *);
extern void __aeabi_idiv (void), __aeabi_uidiv (void), __aeabi_idivmod (void), __aeabi_uidivmod (void);
extern void __aeabi_ldivmod (void), __aeabi_uldivmod (void);
extern void __aeabi_d2lz (void), __aeabi_d2ulz (void), __aeabi_f2lz (void), __aeabi_f2ulz (void);
extern void __aeabi_l2d (void), __aeabi_ul2d (void), __aeabi_l2f (void), __aeabi_ul2f (void);
extern void __aeabi_llsl (void), __aeabi_llsr (void), __aeabi_lasr (void), __aeabi_lmul (void);
extern void __aeabi_memcpy (void), __aeabi_memcpy4 (void), __aeabi_memcpy8 (void);
extern void __aeabi_memmove (void), __aeabi_memset (void), __aeabi_memclr (void), __aeabi_memclr4 (void);

typedef struct { const char *name; void *addr; } ext_sym_t;
static const ext_sym_t g_externals[] = {
	{ "memcpy", (void *) memcpy }, { "memmove", (void *) memmove }, { "memset", (void *) memset },
	{ "sin", (void *) sin }, { "cos", (void *) cos }, { "tan", (void *) tan },
	{ "asin", (void *) asin }, { "acos", (void *) acos }, { "atan", (void *) atan }, { "atan2", (void *) atan2 },
	{ "sinf", (void *) sinf }, { "cosf", (void *) cosf },
	{ "sincos", (void *) sincos }, { "sincosf", (void *) sincosf },
	{ "pow", (void *) pow }, { "powf", (void *) powf }, { "exp", (void *) exp }, { "exp2", (void *) exp2 },
	{ "expf", (void *) expf }, { "exp2f", (void *) exp2f },
	{ "log", (void *) log }, { "log10", (void *) log10 }, { "log2", (void *) log2 }, { "logf", (void *) logf },
	{ "floor", (void *) floor }, { "ceil", (void *) ceil }, { "floorf", (void *) floorf }, { "ceilf", (void *) ceilf },
	{ "trunc", (void *) trunc }, { "truncf", (void *) truncf }, { "round", (void *) round }, { "roundf", (void *) roundf },
	{ "rint", (void *) rint }, { "rintf", (void *) rintf }, { "nearbyint", (void *) nearbyint },
	{ "fmod", (void *) fmod }, { "fmodf", (void *) fmodf }, { "sqrt", (void *) sqrt }, { "sqrtf", (void *) sqrtf },
	{ "fmin", (void *) fmin }, { "fmax", (void *) fmax }, { "fminf", (void *) fminf }, { "fmaxf", (void *) fmaxf },
	{ "sinh", (void *) sinh }, { "cosh", (void *) cosh }, { "tanh", (void *) tanh },
	{ "__aeabi_idiv", (void *) __aeabi_idiv }, { "__aeabi_uidiv", (void *) __aeabi_uidiv },
	{ "__aeabi_idivmod", (void *) __aeabi_idivmod }, { "__aeabi_uidivmod", (void *) __aeabi_uidivmod },
	{ "__aeabi_ldivmod", (void *) __aeabi_ldivmod }, { "__aeabi_uldivmod", (void *) __aeabi_uldivmod },
	{ "__aeabi_d2lz", (void *) __aeabi_d2lz }, { "__aeabi_d2ulz", (void *) __aeabi_d2ulz },
	{ "__aeabi_f2lz", (void *) __aeabi_f2lz }, { "__aeabi_f2ulz", (void *) __aeabi_f2ulz },
	{ "__aeabi_l2d", (void *) __aeabi_l2d }, { "__aeabi_ul2d", (void *) __aeabi_ul2d },
	{ "__aeabi_l2f", (void *) __aeabi_l2f }, { "__aeabi_ul2f", (void *) __aeabi_ul2f },
	{ "__aeabi_llsl", (void *) __aeabi_llsl }, { "__aeabi_llsr", (void *) __aeabi_llsr },
	{ "__aeabi_lasr", (void *) __aeabi_lasr }, { "__aeabi_lmul", (void *) __aeabi_lmul },
	{ "__aeabi_memcpy", (void *) __aeabi_memcpy }, { "__aeabi_memcpy4", (void *) __aeabi_memcpy4 },
	{ "__aeabi_memcpy8", (void *) __aeabi_memcpy8 }, { "__aeabi_memmove", (void *) __aeabi_memmove },
	{ "__aeabi_memset", (void *) __aeabi_memset }, { "__aeabi_memclr", (void *) __aeabi_memclr },
	{ "__aeabi_memclr4", (void *) __aeabi_memclr4 },
};
#endif

#ifndef VITA_AOT_HOST_TEST
static void *
find_external (const char *name)
{
	for (size_t i = 0; i < sizeof (g_externals) / sizeof (g_externals[0]); i++)
		if (!strcmp (g_externals[i].name, name))
			return g_externals[i].addr;
	return NULL;
}
#endif

/* ---- loading ------------------------------------------------------------- */
#define MAX_VENEERS 256

typedef struct {
	const char *tag;
	unsigned char *file;
	size_t file_size;
	const Elf32_Ehdr *eh;
	const Elf32_Shdr *sh;
	const char *shstr;
	uint32_t *sec_addr;          /* load address per section, 0 if not loaded */
	const Elf32_Sym *syms;
	unsigned nsyms;
	const char *strtab;
	/* Region 0: code and read-only data, in a VM-domain block (executable, and
	 * writable only by the thread holding the domain: detours bracket that).
	 * Region 1: .data/.bss -- the GOTs Mono fills lazily from any thread -- in
	 * ordinary heap memory. A GOT store into the VM block from a thread that does
	 * not hold the domain blocks it, which stalled the first hardware runs. */
	unsigned char *image, *data;
	uint32_t vbase, dbase;       /* addresses the regions run at (== host on the Vita) */
	size_t image_size, data_size;
	uint32_t *veneers;           /* 2 words each: ldr pc,[pc,#-4]; .word target */
	uint32_t veneer_target[MAX_VENEERS];
	unsigned nveneers;
} aot_obj_t;

static int
load_section (const aot_obj_t *o, unsigned i)
{
	const Elf32_Shdr *s = &o->sh[i];
	if (!(s->sh_flags & SHF_ALLOC) || s->sh_size == 0)
		return 0;
	/* The ARM C++ unwind tables are meaningless to Mono (it unwinds from its own
	 * eh_frame) and would only pull in personality routines. */
	if (s->sh_type == SHT_ARM_EXIDX || !strcmp (o->shstr + s->sh_name, ".ARM.extab"))
		return 0;
	return s->sh_type == SHT_PROGBITS || s->sh_type == SHT_NOBITS;
}

static int
writable_section (const Elf32_Shdr *s)
{
	return (s->sh_flags & 1 /* SHF_WRITE */) != 0;
}

static uint32_t
VA (const aot_obj_t *o, const void *ptr)
{
	const unsigned char *p = ptr;
	if (p >= o->data && p < o->data + o->data_size)
		return o->dbase + (uint32_t) (p - o->data);
	return o->vbase + (uint32_t) (p - o->image);
}

static unsigned char *
HOSTPTR (const aot_obj_t *o, uint32_t va)
{
	if (va >= o->dbase && va < o->dbase + o->data_size)
		return o->data + (va - o->dbase);
	return o->image + (va - o->vbase);
}

static uint32_t
veneer_for (aot_obj_t *o, uint32_t target)
{
	for (unsigned i = 0; i < o->nveneers; i++)
		if (o->veneer_target[i] == target)
			return VA (o, &o->veneers[i * 2]);
	if (o->nveneers >= MAX_VENEERS)
		return 0;
	o->veneer_target[o->nveneers] = target;
	o->veneers[o->nveneers * 2] = 0xe51ff004u;   /* ldr pc, [pc, #-4]; interworks on ARMv7 */
	o->veneers[o->nveneers * 2 + 1] = target;
	return VA (o, &o->veneers[o->nveneers++ * 2]);
}

static int
symbol_value (aot_obj_t *o, unsigned idx, uint32_t *out, int *is_thumb_func)
{
	const Elf32_Sym *sym = &o->syms[idx];
	*is_thumb_func = 0;
	if (sym->st_shndx == SHN_UNDEF) {
		const char *name = o->strtab + sym->st_name;
		void *addr = find_external (name);
		if (!addr) {
			monovita_logf ("aot: %s: unresolved symbol '%s'", o->tag, name);
			return -1;
		}
		*out = (uint32_t) (uintptr_t) addr;
		*is_thumb_func = (*out & 1) != 0;
		return 0;
	}
	if (sym->st_shndx == SHN_ABS) {
		*out = sym->st_value;
		return 0;
	}
	if (sym->st_shndx >= o->eh->e_shnum || !o->sec_addr[sym->st_shndx]) {
		monovita_logf ("aot: %s: symbol %u in unloaded section %u", o->tag, idx, sym->st_shndx);
		return -1;
	}
	*out = o->sec_addr[sym->st_shndx] + sym->st_value;
	*is_thumb_func = (sym->st_info & 0xf) == STT_FUNC && (sym->st_value & 1);
	return 0;
}

static int
apply_relocations (aot_obj_t *o, unsigned *counts)
{
	for (unsigned r = 0; r < o->eh->e_shnum; r++) {
		const Elf32_Shdr *rs = &o->sh[r];
		if (rs->sh_type != SHT_REL || !o->sec_addr[rs->sh_info])
			continue;
		const Elf32_Rel *rel = (const Elf32_Rel *) (o->file + rs->sh_offset);
		unsigned n = rs->sh_size / sizeof (Elf32_Rel);
		uint32_t base = o->sec_addr[rs->sh_info];
		for (unsigned k = 0; k < n; k++) {
			unsigned type = rel[k].r_info & 0xff, symi = rel[k].r_info >> 8;
			uint32_t PV = base + rel[k].r_offset;
			uint32_t *P = (uint32_t *) HOSTPTR (o, PV);
			uint32_t S, insn = *P;
			int thumb;
			if (type == R_ARM_NONE || type == R_ARM_V4BX)
				continue;
			if (symbol_value (o, symi, &S, &thumb) < 0)
				return -1;
			switch (type) {
			case R_ARM_ABS32:
				*P = insn + S;
				break;
			case R_ARM_REL32:
				*P = insn + S - PV;
				break;
			case R_ARM_PREL31: {
				int32_t a = (int32_t) (insn << 1) >> 1;
				*P = (insn & 0x80000000u) | ((S + a - PV) & 0x7fffffffu);
				break;
			}
			case R_ARM_CALL:
			case R_ARM_JUMP24: {
				int32_t a = (int32_t) ((insn & 0x00ffffffu) << 8) >> 6;
				uint32_t target = S;
				int32_t off = (int32_t) (target + a - PV);
				/* Thumb targets and anything beyond +-32 MiB (firmware/newlib in
				 * the eboot) go through an ARM veneer; LDR to PC interworks. */
				if (thumb || off < -0x2000000 || off >= 0x2000000) {
					target = veneer_for (o, S);
					if (!target) {
						monovita_logf ("aot: %s: out of veneers", o->tag);
						return -1;
					}
					off = (int32_t) (target + a - PV);
					if (off < -0x2000000 || off >= 0x2000000) {
						monovita_logf ("aot: %s: veneer out of range", o->tag);
						return -1;
					}
				}
				*P = (insn & 0xff000000u) | (((uint32_t) off >> 2) & 0x00ffffffu);
				break;
			}
			case R_ARM_MOVW_ABS_NC:
			case R_ARM_MOVT_ABS: {
				int32_t a = (int32_t) (int16_t) (((insn >> 4) & 0xf000u) | (insn & 0x0fffu));
				uint32_t v = S + a;
				if (type == R_ARM_MOVT_ABS)
					v >>= 16;
				*P = (insn & 0xfff0f000u) | ((v & 0xf000u) << 4) | (v & 0x0fffu);
				break;
			}
			default:
				monovita_logf ("aot: %s: unsupported relocation type %u", o->tag, type);
				return -1;
			}
			counts[type & 63]++;
		}
	}
	return 0;
}

#ifndef VITA_AOT_HOST_TEST
#include <psp2/kernel/sysmem.h>
/* The whole object is read once into its own kernel memblock and returned whole
 * afterwards. Reading it with malloc fragmented newlib's 24 MiB heap, and the
 * next multi-MiB AllocHGlobal (the Gameplay atlas payload) failed. */
static SceUID g_file_block = -1;

static unsigned char *
file_buffer (size_t size)
{
	void *base = NULL;
	size_t rounded = (size + 0xfffff) & ~(size_t) 0xfffff;
	g_file_block = sceKernelAllocMemBlock ("monovita_aot_file", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, (SceSize) rounded, NULL);
	if (g_file_block < 0 || sceKernelGetMemBlockBase (g_file_block, &base) < 0) {
		if (g_file_block >= 0)
			sceKernelFreeMemBlock (g_file_block);
		g_file_block = -1;
		return NULL;
	}
	return base;
}

static void
file_buffer_free (unsigned char *buf)
{
	(void) buf;
	if (g_file_block >= 0)
		sceKernelFreeMemBlock (g_file_block);
	g_file_block = -1;
}
#else
static unsigned char *file_buffer (size_t size) { return malloc (size); }
static void file_buffer_free (unsigned char *buf) { free (buf); }
#endif

static unsigned char *
read_file (const char *path, size_t *out_size)
{
	SceIoStat st;
	SceUID fd;
	unsigned char *buf;
	size_t done = 0;
	if (sceIoGetstat (path, &st) < 0 || st.st_size <= 0)
		return NULL;
	fd = sceIoOpen (path, SCE_O_RDONLY, 0);
	if (fd < 0)
		return NULL;
	buf = file_buffer ((size_t) st.st_size);
	while (buf && done < (size_t) st.st_size) {
		int n = sceIoRead (fd, buf + done, (SceSize) ((size_t) st.st_size - done > (1u << 20) ? (1u << 20) : (size_t) st.st_size - done));
		if (n <= 0) {
			file_buffer_free (buf);
			buf = NULL;
			break;
		}
		done += (size_t) n;
	}
	sceIoClose (fd);
	*out_size = (size_t) st.st_size;
	return buf;
}

static int
load_one (const char *dir, const char *assembly)
{
	char path[256], info_name[128];
	aot_obj_t o;
	unsigned counts[64] = { 0 };
	uint64_t t0 = sceKernelGetProcessTimeWide ();
	size_t off = 0, doff = 0;
	uint32_t info = 0;
	int rc = -1;

	memset (&o, 0, sizeof (o));
	o.tag = assembly;
	snprintf (path, sizeof (path), "%s/%s.o", dir, assembly);
	o.file = read_file (path, &o.file_size);
#ifndef VITA_AOT_HOST_TEST
	if (!o.file) {
		/* Images that contain no game code (the port's own assemblies) ship in
		 * the VPK; one built on the player's PC in the data directory wins. */
		snprintf (path, sizeof (path), "app0:aot/%s.o", assembly);
		o.file = read_file (path, &o.file_size);
	}
#endif
	if (!o.file)
		return 0;   /* no image: this assembly is JIT-compiled as before */

	o.eh = (const Elf32_Ehdr *) o.file;
	if (o.file_size < sizeof (Elf32_Ehdr) || memcmp (o.eh->e_ident, "\177ELF", 4) || o.eh->e_ident[4] != 1
	    || o.eh->e_type != 1 || o.eh->e_machine != 40 || o.eh->e_shentsize != sizeof (Elf32_Shdr)
	    || o.eh->e_shoff + (size_t) o.eh->e_shnum * sizeof (Elf32_Shdr) > o.file_size) {
		monovita_logf ("aot: %s: not an ARM ELF relocatable object", path);
		goto done;
	}
	o.sh = (const Elf32_Shdr *) (o.file + o.eh->e_shoff);
	o.shstr = (const char *) (o.file + o.sh[o.eh->e_shstrndx].sh_offset);
	o.sec_addr = calloc (o.eh->e_shnum, sizeof (uint32_t));
	for (unsigned i = 0; i < o.eh->e_shnum; i++) {
		if (o.sh[i].sh_type == SHT_SYMTAB) {
			o.syms = (const Elf32_Sym *) (o.file + o.sh[i].sh_offset);
			o.nsyms = o.sh[i].sh_size / sizeof (Elf32_Sym);
			o.strtab = (const char *) (o.file + o.sh[o.sh[i].sh_link].sh_offset);
		}
		if (load_section (&o, i)) {
			size_t align = o.sh[i].sh_addralign > 1 ? o.sh[i].sh_addralign : 1;
			size_t *cursor = writable_section (&o.sh[i]) ? &doff : &off;
			*cursor = (*cursor + align - 1) & ~(align - 1);
			*cursor += o.sh[i].sh_size;
		}
	}
	if (!o.syms || !o.sec_addr) {
		monovita_logf ("aot: %s: no symbol table", path);
		goto done;
	}
	off = (off + 15) & ~(size_t) 15;
	o.image_size = off + MAX_VENEERS * 8;
	o.data_size = (doff + 15) & ~(size_t) 15;
	o.data = AOT_DATA_ALLOC (o.data_size ? o.data_size : 16);
	if (!o.data) {
		monovita_logf ("aot: %s: no memory for %uK of image data", assembly, (unsigned) (o.data_size >> 10));
		goto done;
	}
	o.dbase = AOT_DATA_VBASE (o.data);
	o.image = vita_codeman_alloc_image (o.image_size, assembly);
	if (!o.image)
		goto done;
	o.vbase = AOT_IMAGE_VBASE (o.image);

	vita_codeman_begin_write ();
	off = doff = 0;
	for (unsigned i = 0; i < o.eh->e_shnum; i++) {
		if (!load_section (&o, i))
			continue;
		size_t align = o.sh[i].sh_addralign > 1 ? o.sh[i].sh_addralign : 1;
		int w = writable_section (&o.sh[i]);
		size_t *cursor = w ? &doff : &off;
		unsigned char *dst;
		*cursor = (*cursor + align - 1) & ~(align - 1);
		dst = (w ? o.data : o.image) + *cursor;
		o.sec_addr[i] = VA (&o, dst);
		if (o.sh[i].sh_type == SHT_NOBITS)
			memset (dst, 0, o.sh[i].sh_size);
		else
			memcpy (dst, o.file + o.sh[i].sh_offset, o.sh[i].sh_size);
		*cursor += o.sh[i].sh_size;
	}
	off = (off + 15) & ~(size_t) 15;
	o.veneers = (uint32_t *) (o.image + off);
	rc = apply_relocations (&o, counts);
	vita_codeman_end_write ();
	if (rc < 0)
		goto done;
	vita_codeman_flush_icache (o.image, o.image_size);

	/* Mono mangles the assembly name into the symbol: "System.Core" ->
	 * mono_aot_module_System_Core_info. */
	snprintf (info_name, sizeof (info_name), "mono_aot_module_%s_info", assembly);
	for (char *c = info_name + strlen ("mono_aot_module_"); *c; c++)
		if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '_'))
			*c = '_';
	for (unsigned i = 0; i < o.nsyms; i++) {
		int thumb;
		if (o.syms[i].st_shndx != SHN_UNDEF && !strcmp (o.strtab + o.syms[i].st_name, info_name)) {
			if (symbol_value (&o, i, &info, &thumb) < 0)
				info = 0;
			break;
		}
	}
	if (!info) {
		monovita_logf ("aot: %s: %s not found", path, info_name);
		rc = -1;
		goto done;
	}
	/* The symbol is a pointer to the MonoAotFileInfo (static-AOT embedders declare
	 * it `extern void *` and pass its value). Check the format version here, where
	 * a mismatch can be reported, instead of in Mono's assertion. */
	info = *(uint32_t *) HOSTPTR (&o, info);
	if (((info < o.vbase || info >= o.vbase + o.image_size) && (info < o.dbase || info >= o.dbase + o.data_size))
	    || *(uint32_t *) HOSTPTR (&o, info) != AOT_FILE_VERSION) {
		monovita_logf ("aot: %s: image info at 0x%08x is not AOT format %d; rebuild the images",
		               path, (unsigned) info, AOT_FILE_VERSION);
		rc = -1;
		goto done;
	}
#ifdef VITA_AOT_HOST_TEST
	aot_test_obj = &o;
#endif
	mono_aot_register_module ((void **) HOSTPTR (&o, info));
	o.data = NULL;   /* owned by the registered module from here on */
	monovita_logf ("aot: %s: %uK code at %p, %uK data, %u relocations (call %u jump %u abs %u movw/t %u rel %u), %u veneers, %ums",
	               assembly, (unsigned) (o.image_size >> 10), o.image, (unsigned) (o.data_size >> 10),
	               counts[R_ARM_CALL] + counts[R_ARM_JUMP24] + counts[R_ARM_ABS32] + counts[R_ARM_MOVW_ABS_NC]
	               + counts[R_ARM_MOVT_ABS] + counts[R_ARM_REL32] + counts[R_ARM_PREL31],
	               counts[R_ARM_CALL], counts[R_ARM_JUMP24], counts[R_ARM_ABS32],
	               counts[R_ARM_MOVW_ABS_NC] + counts[R_ARM_MOVT_ABS], counts[R_ARM_REL32], o.nveneers,
	               (unsigned) ((sceKernelGetProcessTimeWide () - t0) / 1000));
	rc = 1;
done:
	/* A failed image's VM block stays reserved (codeman blocks are never freed
	 * individually); the assembly falls back to the JIT. */
	if (o.data)
		AOT_DATA_FREE (o.data);
	free (o.sec_addr);
	if (o.file)
		file_buffer_free (o.file);
	return rc;
}

/* Called before mono_jit_init: registering a module only records it, and Mono
 * looks static modules up by assembly name when each assembly loads. */
void
vita_aot_load_all (const char *data_root)
{
	static const char *const assemblies[] = { "Celeste", "FNA", "mscorlib", "System", "System.Core", "CelesteVitaContent", "CelesteVitaFast" };
	char dir[200], marker[220];
	SceUID fd;
	snprintf (marker, sizeof (marker), "%s/no-aot.txt", data_root);
	fd = sceIoOpen (marker, SCE_O_RDONLY, 0);
	if (fd >= 0) {
		sceIoClose (fd);
		monovita_logf ("aot: no-aot.txt present; every assembly is JIT-compiled");
		return;
	}
	char skip[256] = { 0 };
	int celeste_loaded = 0;
	snprintf (marker, sizeof (marker), "%s/aot-skip.txt", data_root);
	fd = sceIoOpen (marker, SCE_O_RDONLY, 0);
	if (fd >= 0) {
		sceIoRead (fd, skip, sizeof (skip) - 1);
		sceIoClose (fd);
	}
	snprintf (dir, sizeof (dir), "%s/aot", data_root);
	for (size_t i = 0; i < sizeof (assemblies) / sizeof (assemblies[0]); i++) {
		size_t len = strlen (assemblies[i]);
		const char *hit = skip;
		while ((hit = strstr (hit, assemblies[i])) != NULL &&
		       !((hit == skip || strchr (" ,\r\n", hit[-1])) && strchr (" ,\r\n", hit[len])))
			hit += len;
		if (hit) {
			monovita_logf ("aot: %s skipped (aot-skip.txt)", assemblies[i]);
			continue;
		}
		/* Precompiled BCL images are only safe alongside a precompiled game:
		 * JIT-compiled game code calling LLVM-compiled shared generic BCL code
		 * (List<T>.Enumerator) misbehaved -- MapData.GetAt found no level and
		 * Session's constructor dereferenced null (2026-10-01). */
		if (!celeste_loaded && (!strcmp (assemblies[i], "mscorlib") || !strcmp (assemblies[i], "System") ||
		                        !strcmp (assemblies[i], "System.Core"))) {
			monovita_logf ("aot: %s image not loaded: only used with a precompiled Celeste image", assemblies[i]);
			continue;
		}
		int loaded = load_one (dir, assemblies[i]);   /* 1 loaded, 0 no image, <0 rejected */
		if (loaded < 0)
			monovita_logf ("aot: %s image rejected; it will be JIT-compiled", assemblies[i]);
		else if (loaded > 0 && !strcmp (assemblies[i], "Celeste"))
			celeste_loaded = 1;
		if (monovita_host_log_flush != NULL)
			monovita_host_log_flush ();
	}
}
