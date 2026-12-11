/* Called only after the stack mapping is open. All firmware memory/cache
 * operations stay on the firmware stack, outside this decoder-only interval. */
    .section .text.vnzent,"ax"
    .balign 4
    .global vv_fixture_with_stack
    .type vv_fixture_with_stack, @function
vv_fixture_with_stack:
    /* Arguments: result words, workspace, top of the open 64 KiB stack. */
    mov $0, $sp
    mov $sp, $3
    add $sp, -16
    sw $0, 0($sp)
    ldc $0, $lp
    sw $0, 4($sp)
    sw $1, 8($sp)
#ifdef VV_ENABLE_PACKET_BATCH
    sw $2, 12($sp)
    lw $1, 0($sp)
    bsr vv_batch_set_firmware_stack
    lw $1, 8($sp)
    lw $2, 12($sp)
#endif

    /* Fill unused stack space to measure the deepest write after return. */
    mov $9, $sp
    movu $10, 0xfff0
    sub $9, $10
    mov $10, $sp
    movh $11, 0x5653
    or3 $11, $11, 0x544b
/* Both endpoints are 16-byte aligned. Cover the identical watermark
     * range with four stores per branch, including its final 16 bytes. */
.Lfill:
    sw $11, 0($9)
    sw $11, 4($9)
    sw $11, 8($9)
    sw $11, 12($9)
    add $9, 16
    sltu3 $0, $9, $10
    bnez $0, .Lfill

    bsr vv_fixture_decode
    mov $9, $sp
    movu $10, 0xfff0
    sub $9, $10
    mov $10, $sp
    movh $11, 0x5653
    or3 $11, $11, 0x544b
.Lscan:
    lw $12, 0($9)
    bne $12, $11, .Lmeasured
    lw $12, 4($9)
    bne $12, $11, .Lmeasured4
    lw $12, 8($9)
    bne $12, $11, .Lmeasured8
    lw $12, 12($9)
    bne $12, $11, .Lmeasured12
    add $9, 16
    sltu3 $0, $9, $10
    bnez $0, .Lscan
    bra .Lmeasured
.Lmeasured4:
    add $9, 4
    bra .Lmeasured
.Lmeasured8:
    add $9, 8
    bra .Lmeasured
.Lmeasured12:
    add $9, 12
.Lmeasured:
    add3 $10, $sp, 16
    sub $10, $9
    lw $9, 8($sp)
    lw $11, 0($sp)
    /* result starts at comm[3]; these are comm[11] and comm[12]. */
    sw $11, 32($9)
    sw $10, 36($9)
    lw $1, 4($sp)
    stc $1, $lp
    lw $sp, 0($sp)
    ret
    .size vv_fixture_with_stack, .-vv_fixture_with_stack

#ifdef VV_ENABLE_PACKET_BATCH
    .balign 4
    .global vv_batch_on_firmware
    .type vv_batch_on_firmware, @function
vv_batch_on_firmware:
    /* Arguments: count, saved firmware stack. Parent frames remain mapped. */
    mov $0, $sp
    mov $sp, $2
    add $sp, -16
    sw $0, 0($sp)
    ldc $2, $lp
    sw $2, 4($sp)
    bsr vv_batch_dispatch
    lw $1, 4($sp)
    stc $1, $lp
    lw $sp, 0($sp)
    ret
    .size vv_batch_on_firmware, .-vv_batch_on_firmware

    .balign 4
    .global vv_batch_child_with_stack
    .type vv_batch_child_with_stack, @function
vv_batch_child_with_stack:
    /* Arguments: private task header, top of its already-mapped stack. */
    mov $0, $sp
    mov $sp, $2
    add $sp, -16
    sw $0, 0($sp)
    ldc $2, $lp
    sw $2, 4($sp)
    bsr vv_batch_child_decode
    lw $1, 4($sp)
    stc $1, $lp
    lw $sp, 0($sp)
    ret
    .size vv_batch_child_with_stack, .-vv_batch_child_with_stack
#endif
