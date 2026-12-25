.text
.align 4

/*
 * Objective-C message dispatch
 *
 * Frame layout (224 bytes, 16-byte aligned):
 *   [sp, #0..15]    x29, x30
 *   [sp, #16..31]   x0, x1
 *   [sp, #32..47]   x2, x3
 *   [sp, #48..63]   x4, x5
 *   [sp, #64..79]   x6, x7
 *   [sp, #80..95]   x8 (+8 byte pad)
 *   [sp, #96..127]  q0, q1
 *   [sp, #128..159] q2, q3
 *   [sp, #160..191] q4, q5
 *   [sp, #192..223] q6, q7
 */

.global oh2_objc_msgSend
.type oh2_objc_msgSend, %function
oh2_objc_msgSend:
    cbz  x0, .Loh2_nil_recv
    cbz  x1, .Loh2_msg_slow
    ldr  x9, [x0]
    tbnz x9, #0, .Loh2_msg_slow
    cmp  x9, #0x10000
    b.lo .Loh2_msg_slow
    lsr  x10, x9, #4
    eor  x10, x10, x1, lsr #2
    eor  x10, x10, x1, lsr #11
    and  x10, x10, #0x3fff
    adrp x11, g_objc_fast_cache
    add  x11, x11, :lo12:g_objc_fast_cache
    add  x11, x11, x10, lsl #5
    add  x15, x11, #16
    ldar x16, [x15]
    cbz  x16, .Loh2_msg_slow
    ldp  x12, x13, [x11]
    ldr  x14, [x11, #24]
    adrp x15, g_objc_fast_cache_epoch
    ldr  x15, [x15, :lo12:g_objc_fast_cache_epoch]
    cmp  x12, x9
    ccmp x13, x1, #0, eq
    ccmp x14, x15, #0, eq
    b.ne .Loh2_msg_slow
    br   x16
.Loh2_msg_slow:
    stp x29, x30, [sp, #-224]!
    mov x29, sp
    stp x0, x1, [sp, #16]
    stp x2, x3, [sp, #32]
    stp x4, x5, [sp, #48]
    stp x6, x7, [sp, #64]
    str x8,     [sp, #80]
    stp q0, q1, [sp, #96]
    stp q2, q3, [sp, #128]
    stp q4, q5, [sp, #160]
    stp q6, q7, [sp, #192]
    bl  oh2_objc_lookup_imp
    mov x16, x0
    ldp x0, x1, [sp, #16]
    ldp x2, x3, [sp, #32]
    ldp x4, x5, [sp, #48]
    ldp x6, x7, [sp, #64]
    ldr x8,     [sp, #80]
    ldp q0, q1, [sp, #96]
    ldp q2, q3, [sp, #128]
    ldp q4, q5, [sp, #160]
    ldp q6, q7, [sp, #192]
    ldp x29, x30, [sp], #224
    br  x16
.size oh2_objc_msgSend, . - oh2_objc_msgSend

.global oh2_objc_msgSendSuper2
.type oh2_objc_msgSendSuper2, %function
oh2_objc_msgSendSuper2:
    cbz x0, .Loh2_nil_recv
    stp x29, x30, [sp, #-224]!
    mov x29, sp
    stp x0, x1, [sp, #16]
    stp x2, x3, [sp, #32]
    stp x4, x5, [sp, #48]
    stp x6, x7, [sp, #64]
    str x8,     [sp, #80]
    stp q0, q1, [sp, #96]
    stp q2, q3, [sp, #128]
    stp q4, q5, [sp, #160]
    stp q6, q7, [sp, #192]
    bl  oh2_objc_lookup_super2_imp
    mov x16, x0
    ldp x0, x1, [sp, #16]
    ldr x0, [x0]            /* x0 = objc_super->receiver */
    ldp x2, x3, [sp, #32]
    ldp x4, x5, [sp, #48]
    ldp x6, x7, [sp, #64]
    ldr x8,     [sp, #80]
    ldp q0, q1, [sp, #96]
    ldp q2, q3, [sp, #128]
    ldp q4, q5, [sp, #160]
    ldp q6, q7, [sp, #192]
    ldp x29, x30, [sp], #224
    cbz x0, .Loh2_nil_recv
    br  x16
.size oh2_objc_msgSendSuper2, . - oh2_objc_msgSendSuper2

.global oh2_objc_msgSend_stret
.type oh2_objc_msgSend_stret, %function
oh2_objc_msgSend_stret:
    b oh2_objc_msgSend
.size oh2_objc_msgSend_stret, . - oh2_objc_msgSend_stret

.Loh2_nil_recv:
    mov  x0, #0
    mov  x1, #0
    mov  x2, #0
    mov  x3, #0
    movi v0.2d, #0
    movi v1.2d, #0
    movi v2.2d, #0
    movi v3.2d, #0
    ret

