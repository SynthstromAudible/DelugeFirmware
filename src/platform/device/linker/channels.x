/* Channel records (deluge.base.log's device form and the Rust log backend's): loaded, so a host's level command finds
   every channel by its name's hash. */
SECTIONS {
    .deluge.channels : ALIGN(4) {
        __deluge_channels_start = .;
        KEEP(*(.deluge.channels))
        __deluge_channels_end = .;
    } > RAM
} INSERT AFTER .rodata;
