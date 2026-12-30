/* Where all stubs of functions of the application go. A stub is a function like any other for the
 * firmware. It has made a frame of 64 bytes and left its number in a8. */
    .text
    .align 4
    .literal_position
    .global stub_common
    .type stub_common, @function
stub_common:
    s32i a2, a1, 0
    s32i a3, a1, 4
    s32i a4, a1, 8
    s32i a5, a1, 12
    s32i a6, a1, 16
    s32i a7, a1, 20
    mov a10, a8
    mov a11, a1
    addi a12, a1, 64
    call8 bridge_enter
    mov a2, a10
    mov a3, a11
    mov a4, a12
    mov a5, a13
    retw
    .size stub_common, . - stub_common
