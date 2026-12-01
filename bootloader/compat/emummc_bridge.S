/* USB Cart Mounter startup bridge. The official emuMMC module is not modified.
 * Runs in FS text padding, outside the prefix whose permissions it changes. */
.macro save_args
    sub sp, sp, #0x110
    stp x0, x1, [sp, #0x00]
    stp x2, x3, [sp, #0x10]
    stp x4, x5, [sp, #0x20]
    stp x6, x7, [sp, #0x30]
    stp x8, x9, [sp, #0x40]
    stp x10, x11, [sp, #0x50]
    stp x12, x13, [sp, #0x60]
    stp x14, x15, [sp, #0x70]
    stp x16, x17, [sp, #0x80]
    stp x18, x19, [sp, #0x90]
    stp x20, x21, [sp, #0xa0]
    stp x22, x23, [sp, #0xb0]
    stp x24, x25, [sp, #0xc0]
    stp x26, x27, [sp, #0xd0]
    stp x28, x29, [sp, #0xe0]
    mrs x0, nzcv
    stp x30, x0, [sp, #0xf0]
.endm
.macro restore_args
    ldp x30, x0, [sp, #0xf0]
    msr nzcv, x0
    ldp x28, x29, [sp, #0xe0]
    ldp x26, x27, [sp, #0xd0]
    ldp x24, x25, [sp, #0xc0]
    ldp x22, x23, [sp, #0xb0]
    ldp x20, x21, [sp, #0xa0]
    ldp x18, x19, [sp, #0x90]
    ldp x16, x17, [sp, #0x80]
    ldp x14, x15, [sp, #0x70]
    ldp x12, x13, [sp, #0x60]
    ldp x10, x11, [sp, #0x50]
    ldp x8, x9, [sp, #0x40]
    ldp x6, x7, [sp, #0x30]
    ldp x4, x5, [sp, #0x20]
    ldp x2, x3, [sp, #0x10]
    ldp x0, x1, [sp, #0x00]
    add sp, sp, #0x110
.endm
.macro prefix_permission permission
    mov w0, #0xffff8001
    adrp x1, __usbcart_base
    add x1, x1, #:lo12:__usbcart_base
    mov x2, #0x10000
    mov x3, #\permission
    svc #0x73
    cbnz w0, bridge_failed
.endm
.section .text.bridge,"ax",%progbits
.global usbcart_emummc_enter
usbcart_emummc_enter:
    save_args
    /* A read-only prefix separates emuMMC's executable mapping from ours.
     * Its normal QueryMemory(_start) now returns its actual base. */
    prefix_permission 1
    restore_args
    b __emummc_entry
.global usbcart_emummc_resume
usbcart_emummc_resume:
    save_args
    prefix_permission 5
    restore_args
    /* Replay the instruction replaced by hekate's entry branch. */
    sub sp, sp, #0x110
    b __usbcart_resume
bridge_failed:
    /* A permission error must never continue with incorrect NAND hooks. */
    svc #7
    b bridge_failed
