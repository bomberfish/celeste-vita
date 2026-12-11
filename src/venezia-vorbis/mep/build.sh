#!/bin/sh
set -eu

# Defaults match the toolchain container. A Linux host can supply MEPSDK and
# an output directory as the first argument instead.
source_dir=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
default_output=/work/decoder-mep
if [ "${VV_MEP_IVC2:-0}" = 1 ]; then
    default_output=/work/decoder-mep-ivc2
fi
if [ "${VV_MEP_TRACE:-0}" = 1 ]; then
    default_output=$default_output-trace
fi
if [ "${VV_MEP_PRIVATE:-0}" = 1 ]; then
    default_output=$default_output-private
fi
if [ "${VV_MEP_STACK:-0}" = 1 ]; then
    default_output=$default_output-stack
fi
output_dir=${1:-$default_output}
sdk=${MEPSDK:-/work/mep-toolchain}
mkdir -p "$output_dir"
cd "$output_dir"

flags="-O3 -std=c99 -ffreestanding -fno-builtin -fwrapv -fno-stack-protector"
flags="$flags -mlibrary -mel -mtf"
flags="$flags -ffunction-sections -fdata-sections -fno-optimize-sibling-calls"
flags="$flags -ml -mc=far -mabsdiff -maverage -mbitops -mclip -mdiv -mleadz"
flags="$flags -mminmax -mmult -mrepeat -msatur -mno-cop"
flags="$flags -D__MEP_CONFIG_CP_DATA_BUS_WIDTH=64 -DHAVE_ALLOCA_H=1"
flags="$flags -DBYTE_ORDER=1234 -DLITTLE_ENDIAN=1234 -DBIG_ENDIAN=4321"
job_streams=${VV_MEP_STREAMS:-8}
case "$job_streams" in
    ''|0*|*[!0-9]*|????*)
        echo 'VV_MEP_STREAMS must be an integer between 1 and 255.' >&2
        exit 1
        ;;
esac
if [ "$job_streams" -lt 1 ] || [ "$job_streams" -gt 255 ]; then
    echo 'VV_MEP_STREAMS must be between 1 and 255.' >&2
    exit 1
fi
flags="$flags -DVV_JOB_STREAMS=$job_streams"
if [ "${VV_MEP_BATCH:-0}" = 1 ]; then
    if [ "${VV_MEP_SERVICE:-0}" != 1 ] || [ "${VV_MEP_PRIVATE:-0}" != 1 ] || [ "${VV_MEP_STACK:-0}" != 1 ]; then
        echo 'Packet batches require SERVICE, PRIVATE and STACK.' >&2
        exit 1
    fi
    flags="$flags -DVV_ENABLE_PACKET_BATCH=1"
fi
if [ "${VV_MEP_TRACE:-0}" = 1 ]; then
    flags="$flags -DVV_ENABLE_TRACE=1"
fi
if [ "${VV_MEP_PRIVATE:-0}" = 1 ]; then
    flags="$flags -DVV_ENABLE_PRIVATE_WORKSPACE=1"
fi
if [ "${VV_MEP_STACK:-0}" = 1 ]; then
    flags="$flags -DVV_ENABLE_OWN_STACK=1"
fi
if [ "${VV_MEP_JOBS:-0}" = 1 ]; then
    flags="$flags -DVV_ENABLE_JOB_FIXTURE=1"
fi
if [ "${VV_MEP_SERVICE:-0}" = 1 ]; then
    if [ "${VV_MEP_JOBS:-0}" = 1 ]; then
        echo 'Select the job fixture or service, not both.' >&2
        exit 1
    fi
    flags="$flags -DVV_ENABLE_JOB_SERVICE=1"
fi
if [ "${VV_MEP_COMPACT:-0}" = 1 ]; then
    if [ "${VV_MEP_SERVICE:-0}" != 1 ] || [ "${VV_MEP_PRIVATE:-0}" != 1 ] || [ "${VV_MEP_STACK:-0}" != 1 ]; then
        echo 'The compact layout requires SERVICE, PRIVATE and STACK.' >&2
        exit 1
    fi
    flags="$flags -DVV_COMPACT_SERVICE=1"
fi
if [ "${VV_MEP_FAST_CODEBOOK:-0}" = 1 ]; then
    flags="$flags -DVV_ENABLE_FAST_CODEBOOK=1"
fi
if [ "${VV_MEP_PACKED_CODEBOOK:-0}" = 1 ]; then
    flags="$flags -DVV_ENABLE_PACKED_CODEBOOK=1"
fi
if [ "${VV_MEP_FAST_STEREO_RESIDUE:-0}" = 1 ]; then
    flags="$flags -DVV_ENABLE_FAST_STEREO_RESIDUE=1"
fi
if [ "${VV_MEP_SHARED_LOOKUPS:-0}" = 1 ]; then
    flags="$flags -DVV_ENABLE_SHARED_LOOKUPS=1"
fi
# GCC 6's scalar reload can emit an invalid coprocessor-to-$lo move.
# Compile vector kernels separately with their coprocessor registers enabled.
for register in $(seq 0 31); do
    flags="$flags -ffixed-\$c$register"
done
includes="-I$source_dir/mep/compat -I$source_dir/include"
includes="$includes -I$source_dir/vendor/tremor -I$source_dir/vendor/ogg/include"
includes="$includes -I$source_dir/mep"
objects=""
if [ "${VV_MEP_STACK:-0}" = 1 ]; then
    "$sdk/bin/mep-elf-gcc" $flags -c "$source_dir/mep/entry.S" -o entry.o
    objects="entry.o"
fi
if [ "${VV_MEP_IVC2:-0}" = 1 ]; then
    flags="$flags -mvl64 -mvliw -DVV_ENABLE_IVC2_OVERLAP=1"
    "$sdk/bin/mep-elf-gcc" -O3 -std=c99 -ml -mc=far -mel -mvl64 -mvliw \
        -mcop64 -mivc2 -fwrapv $includes -c "$source_dir/mep/overlap_ivc2.c" \
        -o overlap_ivc2.o
    objects="$objects overlap_ivc2.o"
fi
if [ "${VV_MEP_WINDOW:-0}" = 1 ]; then
    if [ "${VV_MEP_IVC2:-0}" != 1 ]; then
        echo 'The window kernel requires VV_MEP_IVC2=1.' >&2
        exit 1
    fi
    flags="$flags -DVV_ENABLE_IVC2_WINDOW=1"
    "$sdk/bin/mep-elf-gcc" -O3 -std=c99 -ml -mc=far -mel -mvl64 -mvliw \
        -mcop64 -mivc2 -fwrapv $includes -c "$source_dir/mep/window_ivc2.c" \
        -o window_ivc2.o
    objects="$objects window_ivc2.o"
fi
if [ "${VV_MEP_PCM:-0}" = 1 ]; then
    if [ "${VV_MEP_IVC2:-0}" != 1 ]; then
        echo 'The PCM kernel requires VV_MEP_IVC2=1.' >&2
        exit 1
    fi
    flags="$flags -DVV_ENABLE_IVC2_PCM=1"
    "$sdk/bin/mep-elf-gcc" -O3 -std=c99 -ffreestanding -ml -mc=far -mel -mvl64 -mvliw \
        -mcop64 -mivc2 -fwrapv $includes -c "$source_dir/mep/pcm_ivc2.c" \
        -o pcm_ivc2.o
    "$sdk/bin/mep-elf-gcc" $flags $includes -c "$source_dir/mep/pcm_selftest.c" \
        -o pcm_selftest.o
    objects="$objects pcm_ivc2.o pcm_selftest.o"
fi
if [ "${VV_MEP_MDCT32:-0}" = 1 ]; then
    if [ "${VV_MEP_IVC2:-0}" != 1 ]; then
        echo 'The MDCT32 kernel requires VV_MEP_IVC2=1.' >&2
        exit 1
    fi
    flags="$flags -DVV_ENABLE_IVC2_MDCT32=1"
    "$sdk/bin/mep-elf-gcc" -O3 -std=c99 -ml -mc=far -mel -mvl64 -mvliw \
        -mcop64 -mivc2 -fwrapv $includes -c "$source_dir/mep/mdct32_ivc2.c" \
        -o mdct32_ivc2.o
    objects="$objects mdct32_ivc2.o"
fi
if [ "${VV_MEP_MDCT:-0}" = 1 ]; then
    if [ "${VV_MEP_IVC2:-0}" != 1 ]; then
        echo 'The MDCT kernel requires VV_MEP_IVC2=1.' >&2
        exit 1
    fi
    flags="$flags -DVV_ENABLE_IVC2_MDCT=1"
    "$sdk/bin/mep-elf-gcc" -O3 -std=c99 -ml -mc=far -mel -mvl64 -mvliw \
        -mcop64 -mivc2 -fwrapv $includes -c "$source_dir/mep/mdct_ivc2.c" \
        -o mdct_ivc2.o
    objects="$objects mdct_ivc2.o"
fi

for name in mdct block window synthesis info floor1 floor0 res012 mapping0 registry codebook sharedbook; do
    "$sdk/bin/mep-elf-gcc" $flags $includes -c "$source_dir/vendor/tremor/$name.c" -o "$name.o"
    objects="$objects $name.o"
done
for name in decoder mep/runtime mep/fixture_main vendor/ogg/bitwise; do
    object=$(basename "$name")
    "$sdk/bin/mep-elf-gcc" $flags $includes -c "$source_dir/$name.c" -o "$object.o"
    objects="$objects $object.o"
done
if [ "${VV_MEP_JOBS:-0}" = 1 ] || [ "${VV_MEP_SERVICE:-0}" = 1 ]; then
    job_entry=mep/job_fixture
    if [ "${VV_MEP_SERVICE:-0}" = 1 ]; then
        job_entry=mep/job_service
    fi
    for name in jobs "$job_entry"; do
        object=$(basename "$name")
        "$sdk/bin/mep-elf-gcc" $flags $includes -c "$source_dir/$name.c" -o "$object.o"
        objects="$objects $object.o"
    done
fi
if [ "${VV_MEP_BATCH:-0}" = 1 ]; then
    "$sdk/bin/mep-elf-gcc" $flags $includes -c "$source_dir/mep/packet_batch_mep.c" -o packet_batch_mep.o
    objects="$objects packet_batch_mep.o"
fi
"$sdk/bin/mep-elf-gcc" $flags -nostdlib -Wl,-T,"$source_dir/mep/image.ld" \
    -Wl,-Map,decoder.map -o decoder.elf $objects -lgcc
"$sdk/bin/mep-elf-size" decoder.elf
"$sdk/bin/mep-elf-objdump" -dr decoder.elf > decoder.dis
python3 "$source_dir/tools/check-image.py" decoder.elf
