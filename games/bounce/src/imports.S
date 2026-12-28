@ Imports whose results or arguments are not plain C calls. The compare
@ functions answer in the CPU flags and must leave r0-r3 alone.
    .syntax unified
    .arch armv6
    .fpu vfp
    .text
    .arm
.macro F name
    .global bb_i_\name
    .balign 4
bb_i_\name:
.endm

F cfcmpeq
F cfcmple
    vmov s0, r0
    vmov s1, r1
    vcmp.f32 s0, s1
    vmrs APSR_nzcv, fpscr
    bx lr
F cfrcmple
    vmov s0, r1
    vmov s1, r0
    vcmp.f32 s0, s1
    vmrs APSR_nzcv, fpscr
    bx lr
F cdcmpeq
F cdcmple
    vmov d0, r0, r1
    vmov d1, r2, r3
    vcmp.f64 d0, d1
    vmrs APSR_nzcv, fpscr
    bx lr
F cdrcmple
    vmov d0, r2, r3
    vmov d1, r0, r1
    vcmp.f64 d0, d1
    vmrs APSR_nzcv, fpscr
    bx lr

.macro FOP name, op, a, b
F \name
    vmov s0, \a
    vmov s1, \b
    \op s0, s0, s1
    vmov r0, s0
    bx lr
.endm
    FOP fadd, vadd.f32, r0, r1
    FOP fsub, vsub.f32, r0, r1
    FOP frsub, vsub.f32, r1, r0
    FOP fmul, vmul.f32, r0, r1
    FOP fdiv, vdiv.f32, r0, r1
.macro DOP name, op
F \name
    vmov d0, r0, r1
    vmov d1, r2, r3
    \op d0, d0, d1
    vmov r0, r1, d0
    bx lr
.endm
    DOP dadd, vadd.f64
    DOP dmul, vmul.f64
.macro CONV name, op
F \name
    vmov s0, r0
    \op s0, s0
    vmov r0, s0
    bx lr
.endm
    CONV f2iz, vcvt.s32.f32
    CONV f2uiz, vcvt.u32.f32
    CONV i2f, vcvt.f32.s32
    CONV ui2f, vcvt.f32.u32
F sqrtf
    vmov s0, r0
    vsqrt.f32 s0, s0
    vmov r0, s0
    bx lr
F fabsf
    bic r0, r0, #0x80000000
    bx lr
F f2d
    vmov s0, r0
    vcvt.f64.f32 d1, s0
    vmov r0, r1, d1
    bx lr
F d2f
    vmov d1, r0, r1
    vcvt.f32.f64 s0, d1
    vmov r0, s0
    bx lr
F d2iz
    vmov d1, r0, r1
    vcvt.s32.f64 s0, d1
    vmov r0, s0
    bx lr
F i2d
    vmov s0, r0
    vcvt.f64.s32 d1, s0
    vmov r0, r1, d1
    bx lr
F ui2d
    vmov s0, r0
    vcvt.f64.u32 d1, s0
    vmov r0, r1, d1
    bx lr

@ quotient in r0, remainder in r1; x/0 is 0
F idivmod
    cmp r1, #0
    moveq r0, #0
    bxeq lr
    b __aeabi_idivmod
F uidivmod
    cmp r1, #0
    moveq r0, #0
    bxeq lr
    b __aeabi_uidivmod
F ldivmod
    orrs ip, r2, r3
    moveq r0, #0
    moveq r1, #0
    bxeq lr
    b __aeabi_ldivmod

@ Thumb switch: lr points at a count byte and byte offsets, r3 is the index
F arm_switch8
    ldrb ip, [lr, #-1]
    cmp r3, ip
    ldrblo r3, [lr, r3]
    ldrbhs r3, [lr, ip]
    add ip, lr, r3, lsl #1
    bx ip
F ll_neg
    rsbs r0, r0, #0
    rsc r1, r1, #0
    bx lr

F zero
    mov r0, #0
F ident
    bx lr
F minus1
    mvn r0, #0
    bx lr

@ hook at 0x3DB38 in the game's sprite function: what it worked out is in its
@ registers and on its stack. sprite_add() says 1 when the GPU takes it, then
@ the function returns at once instead of drawing in software.
    .global hook_sprite_stub
hook_sprite_stub:
    push {r0, lr}
    add r0, sp, #8
    mov r1, r4
    bl sprite_add
    cmp r0, #0
    popeq {r0, lr}
    beq bb_i_f2iz
    add sp, sp, #8+0xcc
    pop {r4-r11, pc}

@ void bb_switch(void **save_sp, void *new_sp): to the game's stack and back
    .global bb_switch
bb_switch:
    push {r4-r11, lr}
    vpush {d8-d15}
    str sp, [r0]
    mov sp, r1
    vpop {d8-d15}
    pop {r4-r11, pc}
