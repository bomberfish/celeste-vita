OUTPUT_FORMAT("elf32-mep-little")
OUTPUT_ARCH(mep)
ENTRY(vnz_start)
PHDRS { image PT_LOAD FILEHDR PHDRS FLAGS(7); }
SECTIONS {
    . = 0x20000000 + SIZEOF_HEADERS;
    .vv_layout 0x20000800 : { KEEP(*(.vv_layout)) } :image
    ASSERT(SIZEOF(.vv_layout) == 0 || SIZEOF(.vv_layout) == 52,
           "Unexpected retained-service descriptor size")
    . = ALIGN(0x1000);
    .text : { *(.text*) *(.ftext*) } :image
    /* MeP rounds VLIW64 branch targets down to eight-byte boundaries. */
    .vtext : ALIGN(8) { *(.vtext*) *(.vftext*) } :image
    .rodata : ALIGN(32) { *(.rodata*) *(.farrodata*) *(.frodata*) } :image
    .data : ALIGN(32) { *(.data*) *(.fdata*) *(.far) *(.far.*) } :image
    .bss : ALIGN(32) { *(.bss*) *(.farbss*) *(COMMON) } :image
    /* The optional RPC trampoline owns [192 KiB,256 KiB) as its stack. */
    ASSERT(. <= 0x20030000, "Decoder image overlaps the reserved stack")
    /DISCARD/ : { *(.comment) *(.note*) }
}
