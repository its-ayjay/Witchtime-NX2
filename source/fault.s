// SPDX-License-Identifier: GPL-3.0-or-later
// wt_probe_store(p, v): the one instruction that is meant to fault.
    .section .text.wt_probe_store, "ax", %progbits
    .global wt_probe_store
    .type wt_probe_store, %function
wt_probe_store:
    str x1, [x0]
    ret

// wt_resume(ctx): back to ctx->pc with the registers of the dump. x16 and x17 are not restored,
// which is fine for wt_probe_store only. The real port needs a full-context resume.
    .section .text.wt_resume, "ax", %progbits
    .global wt_resume
    .type wt_resume, %function
wt_resume:
    mov x16, x0
    ldr x17, [x16, #264]        // sp
    mov sp, x17
    ldp x2, x3,   [x16, #32]
    ldp x4, x5,   [x16, #48]
    ldp x6, x7,   [x16, #64]
    ldp x8, x9,   [x16, #80]
    ldp x10, x11, [x16, #96]
    ldp x12, x13, [x16, #112]
    ldp x14, x15, [x16, #128]
    ldr x18,      [x16, #160]
    ldp x19, x20, [x16, #168]
    ldp x21, x22, [x16, #184]
    ldp x23, x24, [x16, #200]
    ldp x25, x26, [x16, #216]
    ldp x27, x28, [x16, #232]
    ldp x29, x30, [x16, #248]
    ldr x17, [x16, #272]        // pc
    ldp x0, x1,   [x16, #16]
    br x17
