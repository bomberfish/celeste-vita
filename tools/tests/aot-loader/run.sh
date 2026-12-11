#!/usr/bin/env bash
# Verify src/monovita/vita_aot_loader.c against GNU ld on a real AOT object:
#   run.sh <dir-with-Assembly.o> <Assembly>
# Both link at the same virtual base, with externals at the same in-range ARM
# addresses, so every relocated byte must match.
set -euo pipefail
DIR="$1"; ASM="$2"
T=$(mktemp -d)
VBASE=0x90000000
DBASE=0xA0000000
cd "$(dirname "$0")"
sed 's/(0x81000001u + i \* 0x100u)/(0x91000000u + i * 0x100u)/' aot_loader_test.c > "$T/test.c"
cp aot_loader_host.h "$T/"
sed -i '' "s#../../../src/monovita/vita_aot_loader.c#$PWD/../../../src/monovita/vita_aot_loader.c#" "$T/test.c"
cc -O1 -I"$T" -o "$T/aotlt" "$T/test.c"
AOT_EXTERNALS=$(arm-vita-eabi-nm -u "$DIR/$ASM.o" | awk '{print $2}' | grep -v "^__aeabi_unwind_cpp_pr" | paste -sd, -) \
  "$T/aotlt" "$DIR" "$ASM" $VBASE $DBASE "$T/mine.bin"
defs=""
i=0
for n in $(arm-vita-eabi-nm -u "$DIR/$ASM.o" | awk '{print $2}' | grep -v "^__aeabi_unwind_cpp_pr"); do
  defs="$defs --defsym=$n=$(printf '0x%x' $((0x91000000 + i * 0x100)))"; i=$((i + 1))
done
cat > "$T/link.ld" <<LD
SECTIONS {
  . = $VBASE;
  .text : { *(.text) }
  .rodata : { *(.rodata) }
  . = $DBASE;
  .data : { *(.data) }
  .bss : { *(.bss) }
  /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.ARM.attributes) *(.note*) *(.debug*) }
}
LD
arm-vita-eabi-ld -T "$T/link.ld" $defs --no-warn-mismatch -o "$T/ref.elf" "$DIR/$ASM.o" 2>&1 | grep -v "missing .note.GNU-stack\|NOTE: This behaviour" || true
arm-vita-eabi-objcopy -O binary --only-section=.text --only-section=.rodata "$T/ref.elf" "$T/ref.bin"
arm-vita-eabi-objcopy -O binary --only-section=.data "$T/ref.elf" "$T/ref.data"
python3 - "$T/mine.bin" "$T/ref.bin" "$T/mine.bin.data" "$T/ref.data" <<PY
import sys
bad=0
for mine, ref, base in ((sys.argv[1], sys.argv[2], 0x90000000), (sys.argv[3], sys.argv[4], 0xA0000000)):
    a=open(mine,'rb').read(); b=open(ref,'rb').read()
    n=len(b); diff=[i for i in range(0,n,4) if a[i:i+4]!=b[i:i+4]]
    print(f"{hex(base)}: compared {n} bytes: {len(diff)} differing words")
    for i in diff[:10]: print(hex(base+i), a[i:i+4].hex(), b[i:i+4].hex())
    bad += len(diff)
sys.exit(1 if bad else 0)
PY
