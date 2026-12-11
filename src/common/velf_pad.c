/* Padding so vita-elf-create has room for its SCE metadata.
 *
 * vita-elf-create appends ~4216 bytes of SCE module metadata at the end of the
 * first LOAD segment. The linker places the RW segment at the next alignment
 * boundary after the end of the read-only segment, so the available slack is
 * whatever is left in that last page -- which is pure luck with respect to code
 * size. When it runs short the conversion aborts with:
 *
 *   vita-elf-create: Cannot allocate 4216 bytes for SCE data at end of
 *   segment 0; segment 1 overlaps
 *
 * This project hit exactly that after a ~1KB source change: the slack had been
 * 4216-and-a-bit bytes and silently dropped to 4192. Raising max-page-size does
 * not fix it (the slack is still align - (textEnd mod align), so it can be
 * small at any alignment) and raising it far enough made the linker merge the
 * two segments, which vita-elf-create rejects differently.
 *
 * Padding the read-only segment past the boundary is what actually makes it
 * deterministic: the RW segment then starts a whole boundary later, leaving
 * nearly a full page of slack regardless of code size.
 *
 * scripts/check-velf-gap.py verifies the result, so if a future code size lands
 * unluckily again the build says so in plain words instead of aborting.
 */

__attribute__((used, section(".rodata")))
/* 12288 -> 28976 when the official-FMOD stub was actually linked for the first time.
 *
 * The 478 weak FMOD imports raise vita-elf-create's SCE-data requirement from 4216
 * to 8828 bytes, and the slack at the time was 304. Note the counter-intuitive
 * arithmetic: slack is (round_up(seg0_end, 64K) - seg0_end), so growing this pad
 * moves seg0_end FORWARD and a LARGER target slack therefore needs a SMALLER pad.
 * Solving 0x10000 - (X - 0x130) = 48K for the growth X gives 16688, hence 28976.
 * That leaves ~48 KiB of slack against an 8828-byte need -- room for the import
 * table to grow without another round of this.
 *
 * The size has to cross an alignment boundary to help: adding an exact multiple of
 * the alignment shifts the end without changing the remainder, and so changes
 * nothing. scripts/check-velf-gap.py reports the slack, so the next occurrence says
 * so instead of aborting inside vita-elf-create. */
const unsigned char celeste_vita_velf_pad[28976] = { 0 };
