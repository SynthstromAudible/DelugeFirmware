SECTIONS {
  .rodata 0x20002000 : { *(.rodata) }
  .sdram_init 0x0c000000 : AT(0x20010000) { *(.sdram_init) }
  .sdram_exidx : AT(0x20010014) { *(.ARM.exidx*) }
}
