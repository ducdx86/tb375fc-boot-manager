// SPDX-License-Identifier: BSD-2-Clause-Patent
// AArch64 Image header for LK. The FV follows at +2 MiB, already in place.
.section .text.entry, "ax"

#if TB375FC_SCREEN
// Paint the whole of LK's framebuffer (MMU off, physical) so a
// failure before DXE is visible: blue = trampoline accepted, red = rejected.
.macro band hi, lo
    movz x12, #0xf000
    movk x12, #0xfc16, lsl #16
    movz w13, #\lo
    movk w13, #\hi, lsl #16
    movz x14, #0xa800
    movk x14, #0x52, lsl #16
1:  str w13, [x12], #4
    subs x14, x14, #1
    b.ne 1b
    // Clean the lines too, in case the hypervisor forces cacheable memory.
    movz x12, #0xf000
    movk x12, #0xfc16, lsl #16
    movz x14, #0x52aa
    lsl x14, x14, #4
3:  dc civac, x12
    add x12, x12, #64
    subs x14, x14, #1
    b.ne 3b
    dsb sy
.endm
#else
.macro band hi, lo
.endm
#endif
.global _start
_start:
    b enter_firmware
    .long 0
    .quad 0
#if TB375FC_KERNEL_LOAD
    .quad 0x07c00000
#elif TB375FC_GRUB
    .quad 0x04000000
#else
    .quad 0x01400000
#endif
    .quad 0x2
    .quad 0, 0, 0
    .ascii "ARM\x64"
    .long 0

enter_firmware:
    adr x9, _start
    mov x10, #0x40000000
    cmp x9, x10
    b.ne stop

    // Match the PRC LK handoff recorded on this board, before using fixed RAM.
    mov x10, #0x47c80000
    cmp x0, x10
    b.ne stop
    ldr w10, [x0]
    movz w11, #0x0dd0
    movk w11, #0xedfe, lsl #16
    cmp w10, w11
    b.ne stop
    ldr w10, [x0, #4]
    rev w10, w10
    cmp w10, #0x1, lsl #12
    b.lo stop
    cmp w10, #0x200, lsl #12
    b.hi stop

    mrs x10, CurrentEL
    cmp x10, #4
    b.eq el1
    cmp x10, #8
    b.ne stop
    mrs x10, sctlr_el2
    b check_mmu
el1:
    mrs x10, sctlr_el1
check_mmu:
    tbnz x10, #0, stop
    // Retain LK's original x0 without writing to its DTB. This page is in our Image.
    movz x10, #0xf000
    movk x10, #0x401f, lsl #16
    str x0, [x10]
    dsb sy
    band 0xff20, 0x50ff
    add x9, x9, #0x200, lsl #12
    br x9

stop:
    band 0xffd0, 0x2020
2:  wfi
    b 2b
