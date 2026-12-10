/* Board memory layout for the Synthstrom Deluge (RZ/A1L) — RTT disabled.
 * INCLUDE'd by rza1-rt's link.x. Matches deluge-sdk's deluge-bsp/memory.x. */

MEMORY {
    /* 2.875 MB on-chip SRAM (pages 0-4, non-retention banks).
       0x20000000-0x2001FFFF is data-retention RAM; the app SRAM range
       (cargo-deluge, deluge-image) starts at 0x20020000, above it. */
    RAM (rwx) : ORIGIN = 0x20020000, LENGTH = 0x002E0000

    /* 64 MB external SDRAM (CS3) */
    SDRAM (rwx) : ORIGIN = 0x0C000000, LENGTH = 0x04000000
}

/* Stack sizes */
PROGRAM_STACK_SIZE = 0x8000;   /* 32 KB - application / SYS mode */
IRQ_STACK_SIZE     = 0x2000;   /*  8 KB */
FIQ_STACK_SIZE     = 0x2000;   /*  8 KB */
SVC_STACK_SIZE     = 0x2000;   /*  8 KB */
ABT_STACK_SIZE     = 0x2000;   /*  8 KB */

/* Top byte address of on-chip SRAM (anchors stack sections) */
INTERNAL_RAM_END = 0x20300000;

/* `code_end`, the boot header's +0x24 word (deluge-bsp boot_header.rs): the image's end as one flat
 * SRAM copy, rounded to 64 KB. Only flat-image paths read it (the app-loader's store of an
 * SRAM-only ELF, `cargo deluge uf2` of a .bin); the app-loader places this image from its DAPP
 * segment table instead. The header still needs a value. */
__metadata_code_end = ALIGN(__image_end, 0x10000);
