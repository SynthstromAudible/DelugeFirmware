/* Supplementary linker fragment, added to rza1-rt's link.x by its own -T: places the Deluge
 * application's custom memory sections and the C++ .init_array, and defines the boundary symbols
 * the boot (boot_mem.rs) and the memory regions (services.rs) read:
 *
 *   SDRAM heap   = [__sdram_static_end, RUST_SDRAM_BASE)                  -- region 0
 *   internal_sml = [__frunk_bss_end,    __frunk_slack_end)                -- SRAM (frunk)
 *
 * The SRAM heap (region 1) is rza1-rt's link.x's [__sram_heap_start, __sram_heap_end).
 *
 * Initialised SDRAM content (.sdram_init, .sdram_exidx) is ordinary loadable content at its SDRAM
 * address: the app-loader places every segment of the image before it branches, and a probe loads
 * through the loader. NOLOAD bss is zeroed by the boot.
 *
 * An input section goes to the FIRST output section whose pattern matches it, in command-line
 * script order and before the INSERTs are applied. rza1-rt's link.x's `.bss` takes every `.bss.*` and its
 * `.data` every `.data.*`, so this fragment is passed before rza1-rt's link.x (build/device.rs) for its
 * patterns that move statics to SDRAM to win. The INSERTs then place the sections: `.sdram_bss`
 * before `.bss`, `.frunk_bss` after it, and the boot-only tail after `.ARM.exidx`.
 */

/* ---- External (SDRAM), zero-initialised ---- */
SECTIONS {
    /* SDRAM zero-init region (NOLOAD).
     *
     * The boundary symbols are defined unconditionally, NOT with PROVIDE. PROVIDE
     * emits a symbol only if something still references it, which made the symbol
     * table mirror the optimiser instead of describing the layout: when the boot's
     * zeroing loop was silently optimised away (see boot_mem.rs's `zero`), the
     * `_start` symbols simply vanished from the ELF and nothing failed. Defining
     * them outright means they always describe the region, so `nm` can be trusted
     * and a future disappearance of the zeroing shows up as dead code rather than
     * as a missing symbol nobody looks for. */
    /* Not NOLOAD: an object with a non-zero initial value (a constructor the compiler evaluated) then
     * makes the section PROGBITS, which the build's post-link check (scripts/tasks/zero_sections.py)
     * rejects, naming it; NOLOAD would drop the value silently and the object would start as zeros. */
    .sdram_bss : {
        __sdram_bss_start = .;
        *(.sdram_bss .sdram_bss*)
        /* The storage channels' state (request queues, results, and the embassy task pools,
         * which `#[embassy_executor::task]` generates with no way to place them) and the efatfs
         * mount's tables. Only the storage tasks and their C-ABI entry points touch them, and
         * none is a DMA target: SD transfers go through SD_DMA_BUF. Matched by the static's
         * v0-mangled module path. A rename of either module silently returns its statics to
         * SRAM, which shows as lost headroom, never as a fault. */
        *(.bss._RNv*22deluge_platform_device7channel*)
        *(.bss._RNv*22deluge_platform_device7storage6efatfs6device*)
        /* The USB and OLED tasks' futures (the embassy task pools of the USB host's supervisor, hub and MIDI device
         * tasks, the USB session task and the OLED render task). Only the task itself reads or writes its future's
         * state, on the thread-mode executor; the audio and streaming tiers never do. A waker (the USB interrupt, the
         * time driver's alarm, another executor) writes only the pool's task header, which is fine in cached SDRAM on
         * this single core, as for the storage channels' pools above. None is a DMA target: the USB host receives by
         * FIFO reads (rza1-hal's DMA receive bounces through its static RX_BOUNCE), isochronous audio goes through
         * its static IN_SCRATCH and OUT_SCRATCH, bulk MIDI by FIFO reads, the OLED through an uncached staging copy.
         * Matched by the task's v0-mangled path; the ASSERTs below fail the link if a rename stops a pattern
         * matching. */
        __sdram_usb_host_supervisor_pool_start = .;
        *(.bss._RNv*10deluge_bsp3usb4host7runtime19usb_host_supervisor4POOL)
        __sdram_usb_host_supervisor_pool_end = .;
        __sdram_usb_hub_pool_start = .;
        *(.bss._RNv*10deluge_bsp3usb4host7runtime8hub_task4POOL)
        __sdram_usb_hub_pool_end = .;
        __sdram_usb_midi_device_pool_start = .;
        *(.bss._RNv*10deluge_bsp3usb4host7runtime16midi_device_task4POOL)
        __sdram_usb_midi_device_pool_end = .;
        __sdram_usb_task_pool_start = .;
        *(.bss._RNv*22deluge_platform_device11peripherals3usb8usb_task4POOL)
        __sdram_usb_task_pool_end = .;
        __sdram_oled_render_pool_start = .;
        *(.bss._RNv*22deluge_platform_device11peripherals7display11oled_render4POOL)
        __sdram_oled_render_pool_end = .;
        /* The libraries scripts/layers.toml's [[placement]] table places in SDRAM: their zero-initialised data,
         * which their own tier touches after the boot has zeroed this region. */
        /* BEGIN placement bss */
        __placement_note_devices_arp_bss_start = .;
        *(.bss.*6deluge12note_devices3arp6params*)
        __placement_note_devices_arp_bss_end = .;
        __placement_commands_bss_start = .;
        *(.bss.*_ZN6deluge8commands* .bss.*_ZZN6deluge8commands* .bss.*_ZZNK6deluge8commands* .bss.*_ZGVN6deluge8commands* .bss.*_ZGVZN6deluge8commands* .bss.*_ZGVZNK6deluge8commands*)
        __placement_commands_bss_end = .;
        __placement_ui_bss_start = .;
        *(.bss.*6deluge2ui*)
        __placement_ui_bss_end = .;
        __placement_app_bss_start = .;
        *(.bss.*_ZN6deluge3app* .bss.*_ZZN6deluge3app* .bss.*_ZZNK6deluge3app* .bss.*_ZGVN6deluge3app* .bss.*_ZGVZN6deluge3app* .bss.*_ZGVZNK6deluge3app*)
        __placement_app_bss_end = .;
        __placement_base_text_bss_start = .;
        *(.bss.*_ZN6deluge4base4text* .bss.*_ZZN6deluge4base4text* .bss.*_ZZNK6deluge4base4text* .bss.*_ZGVN6deluge4base4text* .bss.*_ZGVZN6deluge4base4text* .bss.*_ZGVZNK6deluge4base4text*)
        __placement_base_text_bss_end = .;
        __placement_serialization_bss_start = .;
        *(.bss.*_ZN6deluge13serialization* .bss.*_ZZN6deluge13serialization* .bss.*_ZZNK6deluge13serialization* .bss.*_ZGVN6deluge13serialization* .bss.*_ZGVZN6deluge13serialization* .bss.*_ZGVZNK6deluge13serialization*)
        __placement_serialization_bss_end = .;
        __placement_project_schema_bss_start = .;
        *(.bss.*_ZN6deluge7project6schema* .bss.*_ZZN6deluge7project6schema* .bss.*_ZZNK6deluge7project6schema* .bss.*_ZGVN6deluge7project6schema* .bss.*_ZGVZN6deluge7project6schema* .bss.*_ZGVZNK6deluge7project6schema*)
        __placement_project_schema_bss_end = .;
        __placement_effects_schema_bss_start = .;
        *(.bss.*_ZN6deluge7effects6schema* .bss.*_ZZN6deluge7effects6schema* .bss.*_ZZNK6deluge7effects6schema* .bss.*_ZGVN6deluge7effects6schema* .bss.*_ZGVZN6deluge7effects6schema* .bss.*_ZGVZNK6deluge7effects6schema*)
        __placement_effects_schema_bss_end = .;
        __placement_instruments_modern_drawing_bss_start = .;
        *(.bss.*6deluge11instruments6modern7drawing*)
        __placement_instruments_modern_drawing_bss_end = .;
        __placement_instruments_classic_drawing_bss_start = .;
        *(.bss.*6deluge11instruments7classic7drawing*)
        __placement_instruments_classic_drawing_bss_end = .;
        __placement_instruments_classic_schema_bss_start = .;
        *(.bss.*_ZN6deluge11instruments7classic6schema* .bss.*_ZZN6deluge11instruments7classic6schema* .bss.*_ZZNK6deluge11instruments7classic6schema* .bss.*_ZGVN6deluge11instruments7classic6schema* .bss.*_ZGVZN6deluge11instruments7classic6schema* .bss.*_ZGVZNK6deluge11instruments7classic6schema*)
        __placement_instruments_classic_schema_bss_end = .;
        /* END placement bss */
        __sdram_bss_end = .;
    } > SDRAM
} INSERT BEFORE .bss;

/* ---- Internal (SRAM), zero-initialised ---- */
SECTIONS {
    /* The app's small-alloc "frunk" arena (PLACE_INTERNAL_FRUNK): the allocator
     * metadata arrays live in .frunk_bss; the trailing slack is the
     * "small internal" allocation heap [__frunk_bss_end, __frunk_slack_end). */
    .frunk_bss : ALIGN(16) { /* not NOLOAD, as .sdram_bss above */
        __frunk_bss_start = .; /* unconditional, as for .sdram_bss above */
        *(.frunk_bss .frunk_bss*)
        __frunk_bss_end = .;
        . += 0x8000; /* 32 KB small-internal heap */
        __frunk_slack_end = .;
    } > RAM
} INSERT AFTER .bss;

/* ---- The image's tail: what only the boot reads ----
 *
 * The C++ constructor list ends the image, after .ARM.exidx. The boot reads it (boot_mem.rs) while
 * the constructors run, and a constructor creates the SRAM heap, so the heap starts after the list
 * (`__sram_heap_base`, which rza1-rt's link.x honours). */
SECTIONS {
    /* Initialised SDRAM content, loaded at its SDRAM address. */
    .sdram_init : ALIGN(16) {
        PROVIDE(__sdram_init_start = .);
        /* The code run from SDRAM, which the crash reporter counts as code (peripherals/fault.rs). */
        __sdram_text_start = .;
        /* The libraries scripts/layers.toml's [[placement]] table places in SDRAM, by namespace. */
        /* BEGIN placement text */
        /* deluge::note_devices::arp::params: the arp's param table, read when an arp's set is made, loaded or saved; the engine reads the set's words. Only its params namespace: the arp's runtime stays in SRAM when it joins this directory */
        __placement_note_devices_arp_text_start = .;
        *(.text.*6deluge12note_devices3arp6params*)
        __placement_note_devices_arp_text_end = .;
        /* deluge::commands: the undo history's API, at gesture rate on the UI tier */
        __placement_commands_text_start = .;
        *(.text.*_ZN6deluge8commands* .text.*_ZNK6deluge8commands* .text.*_ZZN6deluge8commands* .text.*_ZZNK6deluge8commands*)
        __placement_commands_text_end = .;
        /* deluge::ui: the UI tier, at menu and input rate; it reaches the audio tier only through base/notify queues */
        __placement_ui_text_start = .;
        *(.text.*6deluge2ui*)
        __placement_ui_text_end = .;
        /* deluge::app: the application object and its composition, built at boot and used at input rate */
        __placement_app_text_start = .;
        *(.text.*_ZN6deluge3app* .text.*_ZNK6deluge3app* .text.*_ZZN6deluge3app* .text.*_ZZNK6deluge3app*)
        __placement_app_text_end = .;
        /* deluge::base::text: numbers as text, for saves, names and the screens: never per sample */
        __placement_base_text_text_start = .;
        *(.text.*_ZN6deluge4base4text* .text.*_ZNK6deluge4base4text* .text.*_ZZN6deluge4base4text* .text.*_ZZNK6deluge4base4text*)
        __placement_base_text_text_end = .;
        /* deluge::serialization: the documents' parse, write and schema walk, run when a song, preset or setting is loaded or saved */
        __placement_serialization_text_start = .;
        *(.text.*_ZN6deluge13serialization* .text.*_ZNK6deluge13serialization* .text.*_ZZN6deluge13serialization* .text.*_ZZNK6deluge13serialization*)
        __placement_serialization_text_end = .;
        /* deluge::project::schema: the clean format's and the settings documents' descriptors, read by the schema walk alone */
        __placement_project_schema_text_start = .;
        *(.text.*_ZN6deluge7project6schema* .text.*_ZNK6deluge7project6schema* .text.*_ZZN6deluge7project6schema* .text.*_ZZNK6deluge7project6schema*)
        __placement_project_schema_text_end = .;
        /* deluge::effects::schema: an effect chain's node descriptors, read by the schema walk alone */
        __placement_effects_schema_text_start = .;
        *(.text.*_ZN6deluge7effects6schema* .text.*_ZNK6deluge7effects6schema* .text.*_ZZN6deluge7effects6schema* .text.*_ZZNK6deluge7effects6schema*)
        __placement_effects_schema_text_end = .;
        /* deluge::instruments::modern::drawing: drawing data, computed on the UI task */
        __placement_instruments_modern_drawing_text_start = .;
        *(.text.*6deluge11instruments6modern7drawing*)
        __placement_instruments_modern_drawing_text_end = .;
        /* deluge::instruments::classic::drawing: drawing data, computed on the UI task */
        __placement_instruments_classic_drawing_text_start = .;
        *(.text.*6deluge11instruments7classic7drawing*)
        __placement_instruments_classic_drawing_text_end = .;
        /* deluge::instruments::classic::schema: a classic sound's node descriptors, read by the schema walk alone */
        __placement_instruments_classic_schema_text_start = .;
        *(.text.*_ZN6deluge11instruments7classic6schema* .text.*_ZNK6deluge11instruments7classic6schema* .text.*_ZZN6deluge11instruments7classic6schema* .text.*_ZZNK6deluge11instruments7classic6schema*)
        __placement_instruments_classic_schema_text_end = .;
        /* END placement text */
        *(.sdram_text .sdram_text*)
        /* The code of the sources src/deluge/sdram_sources.txt lists: the GUI and the
         * interaction-tier engines (build/device.rs archives them apart, built without LTO so
         * their objects survive to the link). An inline or template function they share with
         * other code comes here too when the link keeps their copy. */
        *libdeluge_app_gui.a:*(.text .text.*)
        /* The UI's strings library, deluge.ui.l10n (src/ui/l10n), built without LTO for the same reason. */
        *libdeluge_ui_l10n.a:*(.text .text.*)
        /* The C++ library's float to text and back (Ryu's and fast_float's or llvm-libc's tables among them,
         * ~150 KB), which only the settings and project documents' load and save reach, through the schema
         * walk's real scalars. libstdc++'s (DELUGE_RUNTIMES=gnu), then libc++'s (llvm). libc++'s charconv.cpp
         * also holds the integer to-text that std::to_string reaches from the audio tier: only its float
         * parts and their tables move. */
        *libstdc++.a:floating_to_chars.o(.text .text.* .rodata .rodata.*)
        *libstdc++.a:floating_from_chars.o(.text .text.* .rodata .rodata.*)
        *libc++.a:charconv.cpp.obj(.text.*_chars* .text.*__llvm_libc_common_utils* .text.*__parse_exponent*)
        *libc++.a:charconv.cpp.obj(.rodata.*__llvm_libc_common_utils* .rodata.*_General_precision_tables*)
        *libc++.a:d2s.cpp.obj(.text .text.* .rodata .rodata.*)
        *libc++.a:d2fixed.cpp.obj(.text .text.* .rodata .rodata.*)
        *libc++.a:f2s.cpp.obj(.text .text.* .rodata .rodata.*)
        __sdram_text_end = .;
        /* The placed libraries' read-only and initialised data, their vtables among them. */
        /* BEGIN placement data */
        __placement_note_devices_arp_data_start = .;
        *(.rodata.*6deluge12note_devices3arp6params* .data.*6deluge12note_devices3arp6params*)
        __placement_note_devices_arp_data_end = .;
        __placement_commands_data_start = .;
        *(.rodata.*_ZN6deluge8commands* .rodata.*_ZNK6deluge8commands* .rodata.*_ZZN6deluge8commands* .rodata.*_ZZNK6deluge8commands* .rodata.*_ZTVN6deluge8commands* .rodata.*_ZTIN6deluge8commands* .rodata.*_ZTSN6deluge8commands* .data.*_ZN6deluge8commands* .data.*_ZNK6deluge8commands* .data.*_ZZN6deluge8commands* .data.*_ZZNK6deluge8commands* .data.*_ZTVN6deluge8commands* .data.*_ZTIN6deluge8commands* .data.*_ZTSN6deluge8commands*)
        __placement_commands_data_end = .;
        __placement_ui_data_start = .;
        *(.rodata.*6deluge2ui* .data.*6deluge2ui*)
        __placement_ui_data_end = .;
        __placement_app_data_start = .;
        *(.rodata.*_ZN6deluge3app* .rodata.*_ZNK6deluge3app* .rodata.*_ZZN6deluge3app* .rodata.*_ZZNK6deluge3app* .rodata.*_ZTVN6deluge3app* .rodata.*_ZTIN6deluge3app* .rodata.*_ZTSN6deluge3app* .data.*_ZN6deluge3app* .data.*_ZNK6deluge3app* .data.*_ZZN6deluge3app* .data.*_ZZNK6deluge3app* .data.*_ZTVN6deluge3app* .data.*_ZTIN6deluge3app* .data.*_ZTSN6deluge3app*)
        __placement_app_data_end = .;
        __placement_base_text_data_start = .;
        *(.rodata.*_ZN6deluge4base4text* .rodata.*_ZNK6deluge4base4text* .rodata.*_ZZN6deluge4base4text* .rodata.*_ZZNK6deluge4base4text* .rodata.*_ZTVN6deluge4base4text* .rodata.*_ZTIN6deluge4base4text* .rodata.*_ZTSN6deluge4base4text* .data.*_ZN6deluge4base4text* .data.*_ZNK6deluge4base4text* .data.*_ZZN6deluge4base4text* .data.*_ZZNK6deluge4base4text* .data.*_ZTVN6deluge4base4text* .data.*_ZTIN6deluge4base4text* .data.*_ZTSN6deluge4base4text*)
        __placement_base_text_data_end = .;
        __placement_serialization_data_start = .;
        *(.rodata.*_ZN6deluge13serialization* .rodata.*_ZNK6deluge13serialization* .rodata.*_ZZN6deluge13serialization* .rodata.*_ZZNK6deluge13serialization* .rodata.*_ZTVN6deluge13serialization* .rodata.*_ZTIN6deluge13serialization* .rodata.*_ZTSN6deluge13serialization* .data.*_ZN6deluge13serialization* .data.*_ZNK6deluge13serialization* .data.*_ZZN6deluge13serialization* .data.*_ZZNK6deluge13serialization* .data.*_ZTVN6deluge13serialization* .data.*_ZTIN6deluge13serialization* .data.*_ZTSN6deluge13serialization*)
        __placement_serialization_data_end = .;
        __placement_project_schema_data_start = .;
        *(.rodata.*_ZN6deluge7project6schema* .rodata.*_ZNK6deluge7project6schema* .rodata.*_ZZN6deluge7project6schema* .rodata.*_ZZNK6deluge7project6schema* .rodata.*_ZTVN6deluge7project6schema* .rodata.*_ZTIN6deluge7project6schema* .rodata.*_ZTSN6deluge7project6schema* .data.*_ZN6deluge7project6schema* .data.*_ZNK6deluge7project6schema* .data.*_ZZN6deluge7project6schema* .data.*_ZZNK6deluge7project6schema* .data.*_ZTVN6deluge7project6schema* .data.*_ZTIN6deluge7project6schema* .data.*_ZTSN6deluge7project6schema*)
        __placement_project_schema_data_end = .;
        __placement_effects_schema_data_start = .;
        *(.rodata.*_ZN6deluge7effects6schema* .rodata.*_ZNK6deluge7effects6schema* .rodata.*_ZZN6deluge7effects6schema* .rodata.*_ZZNK6deluge7effects6schema* .rodata.*_ZTVN6deluge7effects6schema* .rodata.*_ZTIN6deluge7effects6schema* .rodata.*_ZTSN6deluge7effects6schema* .data.*_ZN6deluge7effects6schema* .data.*_ZNK6deluge7effects6schema* .data.*_ZZN6deluge7effects6schema* .data.*_ZZNK6deluge7effects6schema* .data.*_ZTVN6deluge7effects6schema* .data.*_ZTIN6deluge7effects6schema* .data.*_ZTSN6deluge7effects6schema*)
        __placement_effects_schema_data_end = .;
        __placement_instruments_modern_drawing_data_start = .;
        *(.rodata.*6deluge11instruments6modern7drawing* .data.*6deluge11instruments6modern7drawing*)
        __placement_instruments_modern_drawing_data_end = .;
        __placement_instruments_classic_drawing_data_start = .;
        *(.rodata.*6deluge11instruments7classic7drawing* .data.*6deluge11instruments7classic7drawing*)
        __placement_instruments_classic_drawing_data_end = .;
        __placement_instruments_classic_schema_data_start = .;
        *(.rodata.*_ZN6deluge11instruments7classic6schema* .rodata.*_ZNK6deluge11instruments7classic6schema* .rodata.*_ZZN6deluge11instruments7classic6schema* .rodata.*_ZZNK6deluge11instruments7classic6schema* .rodata.*_ZTVN6deluge11instruments7classic6schema* .rodata.*_ZTIN6deluge11instruments7classic6schema* .rodata.*_ZTSN6deluge11instruments7classic6schema* .data.*_ZN6deluge11instruments7classic6schema* .data.*_ZNK6deluge11instruments7classic6schema* .data.*_ZZN6deluge11instruments7classic6schema* .data.*_ZZNK6deluge11instruments7classic6schema* .data.*_ZTVN6deluge11instruments7classic6schema* .data.*_ZTIN6deluge11instruments7classic6schema* .data.*_ZTSN6deluge11instruments7classic6schema*)
        __placement_instruments_classic_schema_data_end = .;
        /* END placement data */
        *(.sdram_data .sdram_data*)
        *(.sdram_rodata .sdram_rodata*)
        /* The efatfs mount's initialised tables (open handles, the mounted volume); as above. */
        *(.data._RNv*22deluge_platform_device7storage6efatfs6device*)
        /* The open streams' slot table (deluge_storage_stream's registry, about 12 KB of .data: an empty slot is not
         * zero). Open, close and the setters run on the main and load tiers, and the streaming fill looks a handle up
         * once per read, as it does the efatfs tables above; never the audio interrupt, and no DMA reads it. */
        __sdram_stream_registry_start = .;
        *(.data._RNv*21deluge_storage_stream8registry8REGISTRY)
        __sdram_stream_registry_end = .;
        /* The setting descriptor and name tables, with their extras and conditions: every C++
         * `menu_tables` namespace's read-only data. A menu or an Edit reads them, never the audio
         * tier or an interrupt. Matched by the namespace in the mangled name, so a rename returns
         * them to SRAM, as for the storage statics above. */
        __menu_tables_start = .;
        *(.rodata.*11menu_tables*)
        __menu_tables_end = .;
        /* The DEVICE rows' path handles (`deluge::project::device_path`'s constants), which the scenes and
         * the host's device port read; their text is `menu_tables` data, above. Matched by the struct's
         * name in the mangled name, so a rename returns them to SRAM. */
        *(.rodata.*6deluge7project11device_path*)
        /* The host's port objects and their vtables (`deluge::ports`), the waveforms port's
         * column caches among them (its object is `constinit`, so `.data`), which only the
         * scenes and the GUI's own code, already here, call through. */
        *(.data.*6deluge5ports* .rodata.*6deluge5ports*)
        /* The C++ unwind tables' entries, which rza1-rt's link.x would place in SRAM; the index is
         * .sdram_exidx below. */
        . = ALIGN(4);
        *(.ARM.extab* .gnu.linkonce.armextab.*)
    } > SDRAM

    /* The C++ unwind index. Only a throw reads it and the tables above, rarely, so they live in
     * SDRAM rather than SRAM. Their entries are prel31
     * offsets, which reach the SRAM code from here (+-1 GB). Its own output section because lld
     * puts SHT_ARM_EXIDX in no PROGBITS one. */
    .sdram_exidx : ALIGN(4) {
        __sdram_exidx_start = .;
        *(.ARM.exidx* .gnu.linkonce.armexidx.*)
        __sdram_exidx_end = .;
    } > SDRAM
    __sdram_init_end = __sdram_exidx_end;
    /* The unwinder reads only .sdram_exidx (build/device.rs points __exidx_start/__exidx_end at it),
     * so an entry left in link.x's .ARM.exidx would make every throw through it terminate. */
    ASSERT(SIZEOF(.ARM.exidx) == 0 && __sdram_exidx_end > __sdram_exidx_start,
           "sdram_sections.x: the unwind index is not all in .sdram_exidx")

    /* The end of all static SDRAM content, where the SDRAM heap starts. `.sdram_bss` precedes
     * `.sdram_init` in the region, but neither the boot nor the heap relies on which comes first. */
    __sdram_static_end = MAX(__sdram_bss_end, __sdram_init_end);

    /* C++ global constructors, iterated by the Rust boot. Last, and `> RAM`, so the location
     * counter leaves this block tracking SRAM rather than the SDRAM VMA: rza1-rt's link.x takes the
     * image's end from it. */
    .init_array : ALIGN(4) {
        PROVIDE(__init_array_start = .);
        KEEP(*(SORT(.init_array.*)))
        KEEP(*(.init_array))
        PROVIDE(__init_array_end = .);
    } > RAM

    __sram_heap_base = ALIGN(__init_array_end, 16);
    ASSERT(__sram_heap_base >= ADDR(.init_array) + SIZEOF(.init_array),
           "sdram_sections.x: the SRAM heap starts inside the constructor list")

    /* The heap runs from just after the constructor list to __sram_heap_end, so every zero-init
     * section must lie below the list's end: one above it would be inside the heap. */
    ASSERT(__bss_end__ <= __sram_heap_base && __frunk_slack_end <= __sram_heap_base && ttb_mmu1_end <= __sram_heap_base,
           "sdram_sections.x: zero-init data lies above the constructor list, inside the SRAM heap")

    /* The setting tables are about 16 KB: far less here means the pattern above no longer
     * matches them and they sit in SRAM's .rodata. */
    ASSERT(__menu_tables_end - __menu_tables_start > 8192,
           "sdram_sections.x: the setting tables fell back to SRAM (no menu_tables data in .sdram_init)")
    /* The Rust statics moved to SDRAM by path, each ASSERTed at half its size: far less means a rename stopped its
     * pattern matching and it sits in SRAM again. A DSP bench image spawns neither the USB nor the OLED task, so the
     * link drops their pools; build/device.rs defines __sdram_app_tasks_absent for it. */
    ASSERT(__sdram_stream_registry_end - __sdram_stream_registry_start > 6144,
           "sdram_sections.x: deluge_storage_stream's REGISTRY fell back to SRAM (its .data pattern matches nothing)")
    ASSERT(DEFINED(__sdram_app_tasks_absent) || __sdram_usb_host_supervisor_pool_end - __sdram_usb_host_supervisor_pool_start > 1616,
           "sdram_sections.x: the USB host supervisor's task pool fell back to SRAM (its .bss pattern matches nothing)")
    ASSERT(DEFINED(__sdram_app_tasks_absent) || __sdram_usb_hub_pool_end - __sdram_usb_hub_pool_start > 1672,
           "sdram_sections.x: the USB hub task's pool fell back to SRAM (its .bss pattern matches nothing)")
    ASSERT(DEFINED(__sdram_app_tasks_absent) || __sdram_usb_midi_device_pool_end - __sdram_usb_midi_device_pool_start > 1760,
           "sdram_sections.x: the USB MIDI device task's pool fell back to SRAM (its .bss pattern matches nothing)")
    ASSERT(DEFINED(__sdram_app_tasks_absent) || __sdram_usb_task_pool_end - __sdram_usb_task_pool_start > 724,
           "sdram_sections.x: the USB session task's pool fell back to SRAM (its .bss pattern matches nothing)")
    ASSERT(DEFINED(__sdram_app_tasks_absent) || __sdram_oled_render_pool_end - __sdram_oled_render_pool_start > 488,
           "sdram_sections.x: the OLED render task's pool fell back to SRAM (its .bss pattern matches nothing)")

    /* The placed libraries' minimum sizes (scripts/layers.toml [[placement]]): far less means a rename stopped a
     * pattern matching and the library sits in SRAM. */
    /* BEGIN placement asserts */
    ASSERT(__placement_note_devices_arp_data_end - __placement_note_devices_arp_data_start > 512,
           "sdram_sections.x: deluge::note_devices::arp::params's data fell back to SRAM (scripts/layers.toml [[placement]])")
    ASSERT(__placement_commands_text_end - __placement_commands_text_start > 512,
           "sdram_sections.x: deluge::commands's code fell back to SRAM (scripts/layers.toml [[placement]])")
    ASSERT(__placement_ui_text_end - __placement_ui_text_start > 153600,
           "sdram_sections.x: deluge::ui's code fell back to SRAM (scripts/layers.toml [[placement]])")
    ASSERT(__placement_ui_data_end - __placement_ui_data_start > 65536,
           "sdram_sections.x: deluge::ui's data fell back to SRAM (scripts/layers.toml [[placement]])")
    ASSERT(__placement_ui_bss_end - __placement_ui_bss_start > 8192,
           "sdram_sections.x: deluge::ui's zero-initialised data fell back to SRAM (scripts/layers.toml [[placement]])")
    /* END placement asserts */

    /* The SRAM heap's floor: the on-chip memory left between the image and the RTT reserve. rza1-rt's
     * link.x refuses an image that leaves none; this refuses one that leaves less than the floor. The
     * heap is filled at boot whatever its size (alloc_fast falls back to SDRAM), so a smaller one
     * costs speed rather than memory, but each SRAM-resident addition comes out of it. An image that
     * is never shipped (the rig harness, the benches, the measurement features) passes a lower floor
     * as __sram_heap_floor_test (build/device.rs). */
    __sram_heap_floor = DEFINED(__sram_heap_floor_test) ? __sram_heap_floor_test : 100 * 1024;
    ASSERT(__sram_heap_base <= __sram_heap_end && __sram_heap_end - __sram_heap_base >= __sram_heap_floor,
           "sdram_sections.x: the SRAM heap is below its floor (__sram_heap_floor): the image grew into it")
} INSERT AFTER .ARM.exidx;
