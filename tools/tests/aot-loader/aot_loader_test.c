/* Links an AOT object with the Vita loader at a fixed virtual base and writes the
 * resulting image, so it can be compared with GNU ld's link of the same object at
 * the same address (see run.sh). */
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#define VITA_AOT_HOST_TEST 1
uint32_t aot_test_vbase, aot_test_dbase;
void *aot_test_obj;
static unsigned char *g_image; static size_t g_size;
static const char *g_out;
void monovita_logf (const char *fmt, ...) { va_list ap; va_start (ap, fmt); vfprintf (stderr, fmt, ap); va_end (ap); fputc ('\n', stderr); }
void *vita_codeman_alloc_image (size_t size, const char *tag) { (void) tag; g_size = size; g_image = calloc (1, size); return g_image; }
/* Externals: name -> fake address, in the order run.sh lists them (AOT_EXTERNALS,
 * comma separated, from nm -u) so GNU ld can be given the same --defsym values. */
void *find_external (const char *name) {
	const char *list = getenv ("AOT_EXTERNALS");
	int i = 0;
	size_t n = strlen (name);
	while (list && *list) {
		const char *end = strchr (list, ',');
		size_t len = end ? (size_t) (end - list) : strlen (list);
		if (len == n && !strncmp (list, name, n))
			return (void *) (uintptr_t) (0x81000001u + i * 0x100u);
		i++;
		list = end ? end + 1 : list + len;
	}
	return NULL;
}
#include "../../../src/monovita/vita_aot_loader.c"
void mono_aot_register_module (void **info) {
	char path[512];
	FILE *f = fopen (g_out, "wb"); fwrite (g_image, 1, g_size, f); fclose (f);
	snprintf (path, sizeof path, "%s.data", g_out);
	f = fopen (path, "wb"); fwrite (((aot_obj_t *) aot_test_obj)->data, 1, ((aot_obj_t *) aot_test_obj)->data_size, f); fclose (f);
	fprintf (stderr, "registered info at va 0x%08x\n", VA ((aot_obj_t *) aot_test_obj, info));
}
int main (int argc, char **argv) {
	if (argc != 6) { fprintf (stderr, "usage: %s dir assembly vbase dbase out\n", argv[0]); return 2; }
	aot_test_vbase = (uint32_t) strtoul (argv[3], NULL, 0);
	aot_test_dbase = (uint32_t) strtoul (argv[4], NULL, 0);
	g_out = argv[5];
	return load_one (argv[1], argv[2]) == 1 ? 0 : 1;
}
