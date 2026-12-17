        .syntax unified
        .thumb
        .section .rodata,"a",%progbits
        .global kRo
kRo:    .word 0x11111111
        .size kRo, 4
        .section .sdram_init,"awx",%progbits
        .global g
        .type g,%function
g:      .fnstart
        bx lr
        .cantunwind
        .fnend
        .short 0
        .ascii "sdram text here!"
