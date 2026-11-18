/*
 * The app's vector table and header (core/layout.h), at 0.
 *
 * The chip's 43 vectors first, as jmps: the reset vector goes to the core
 * (a jump to 0 is a crash, and the core, finding no reset reason, will not
 * start the app again); every other one to the app's ISR() if it has one,
 * or to a reti. Then, at APP_HDR, the jmps the core calls through, and what
 * it checks before running any of it.
 *
 * The app is linked with no C runtime of its own -- the core already set up
 * the stack and r1 -- so APP_SETUP runs the .init sections by hand: whatever
 * copies .data and clears .bss lands in .init4, and .init9 hands over to
 * app_setup(). libgcc's copy loop uses r17, which the core's C code expects
 * kept, hence the push and the pop around it. (As DigiMacro's app/apphdr.S.)
 */
#include "layout.h"

    .section .vectors,"ax",@progbits
    .global __vectors
__vectors:
    jmp     CORE_START          /* reset: only a crash comes here */
#define VEC(n) .weak __vector_##n $ .set __vector_##n, __app_reti $ jmp __vector_##n $
    VEC(1)  VEC(2)  VEC(3)  VEC(4)  VEC(5)  VEC(6)  VEC(7)  VEC(8)  VEC(9)  VEC(10)
    VEC(11) VEC(12) VEC(13) VEC(14) VEC(15) VEC(16) VEC(17) VEC(18) VEC(19) VEC(20)
    VEC(21) VEC(22) VEC(23) VEC(24) VEC(25) VEC(26) VEC(27) VEC(28) VEC(29) VEC(30)
    VEC(31) VEC(32) VEC(33) VEC(34) VEC(35) VEC(36) VEC(37) VEC(38) VEC(39) VEC(40)
    VEC(41) VEC(42)
    .if (. - __vectors) != APP_HDR - APP_START
    .error "the vector table does not end at APP_HDR"
    .endif
    jmp     __app_init          /* APP_SETUP */
    jmp     app_loop            /* APP_LOOP */
    jmp     app_request         /* APP_REQUEST */
    .if (. - __vectors) != APP_MAGIC - APP_START
    .error "the header's table does not match APP_SLOTS"
    .endif
    .byte   APP_MAGIC0, APP_MAGIC1
    .word   __data_load_end - APP_START /* the CRC goes here, after the build */
    .byte   APP_VER, CORE_API

__app_reti:
    reti

    .section .init0,"ax",@progbits
__app_init:
    push    r17

    .section .init9,"ax",@progbits
    pop     r17
    jmp     app_setup
