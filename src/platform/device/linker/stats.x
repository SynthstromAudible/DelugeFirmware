/* Stat records (deluge.base.profile's device form): loaded and written, so the heartbeat task finds every stat to
   report. */
SECTIONS {
    .deluge.stats : ALIGN(8) {
        __deluge_stats_start = .;
        KEEP(*(.deluge.stats))
        __deluge_stats_end = .;
    } > RAM
} INSERT AFTER .rodata;
