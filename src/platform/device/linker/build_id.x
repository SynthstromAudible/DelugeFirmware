/* The linker's build id (--build-id=sha1), loaded, so the event stream's heartbeat can send it. A NOTE section of its
   own: image comparisons read PROGBITS, and the id differs on every build. */
SECTIONS {
    .note.gnu.build-id : ALIGN(4) { __deluge_build_id_note = .; KEEP(*(.note.gnu.build-id)) } > RAM
} INSERT AFTER .rodata;
