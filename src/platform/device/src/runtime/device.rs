//! Device bring-up: the executors, their SGI handlers, and the boot tasks.

use core::mem::MaybeUninit;
use core::panic::PanicInfo;

use deluge_bsp::heap as allocator;
use embassy_executor::{Executor, InterruptExecutor, Spawner};
use rza1_hal::interrupt::{Interrupt, Priority, typelevel};

use crate::channel::{audio_loader, file_bytes, file_directory, file_prefix, file_stream};
use crate::peripherals::{board, control, cv_gate, display, signals, usb};
use crate::storage::{sd, streaming_loader};
use crate::{boot, boot_mem, sys};

/// The Rust global allocator, which `embedded-fatfs`'s `alloc` feature needs.
///
/// A TLSF heap of its own, distinct from `deluge_storage_resource`'s. [`app_task`] gives it its arena
/// before the mount; until then an allocation returns null.
#[global_allocator]
static FS_ALLOCATOR: fs_alloc::DelugeGlobalAlloc = fs_alloc::DelugeGlobalAlloc::new();

/// Set while a panic's message is written: a panic raised by writing it (a message whose formatting panics) is not
/// written, or the handler would recurse until the stack ran out.
static REPORTING: core::sync::atomic::AtomicBool = core::sync::atomic::AtomicBool::new(false);

#[panic_handler]
fn panic(_info: &PanicInfo) -> ! {
    // Where the panic machinery was entered from, and the stack to walk for the rest of the chain.
    let lr: u32;
    let sp: u32;
    // SAFETY: only reads two registers.
    unsafe {
        core::arch::asm!("mov {}, lr", out(reg) lr, options(nomem, nostack, preserves_flags));
        core::arch::asm!("mov {}, sp", out(reg) sp, options(nomem, nostack, preserves_flags));
    }
    // Never unwind across the `extern "C"` boundary. Write the message as a panic frame: before the MMU is on it is
    // dropped and counted.
    if !REPORTING.swap(true, core::sync::atomic::Ordering::Relaxed) {
        crate::trace::panic(_info);
        // Then the call chain, unwound through the image's tables from here.
        // SAFETY: walks this context's own stack and writes a frame; it allocates nothing.
        unsafe { sys::deluge_contract_emit_backtrace() };
        REPORTING.store(false, core::sync::atomic::Ordering::Relaxed);
    }
    // Then the halt every violation takes: the app's hook fades the audio, draws the pad report (the commit orange, for
    // the panic site) and shows the halt screen, and the core stops. A panic raised inside the hook halts at once.
    let halt = sys::DelugeContractHalt {
        site: sys::DELUGE_EVENTS_SITE_PANIC as u32,
        lr,
        sp,
        context: crate::tier::current() as u8,
    };
    // SAFETY: `halt` lives across the call, which does not return.
    unsafe { sys::deluge_contract_halt(&halt) }
}

static mut EXECUTOR: MaybeUninit<Executor> = MaybeUninit::uninit();

/// The preemptive executor for audio: it runs [`crate::audio::render::render_task`].
///
/// It runs in a GIC SGI handler above thread mode, so a thread-mode storage spin cannot starve
/// audio, and below the hard-RT ISRs (OSTM, MTU2 gate, MIDI), which preempt it.
static AUDIO_EXEC: InterruptExecutor = InterruptExecutor::new();

/// The GIC software-generated interrupt (0..=15) driving [`AUDIO_EXEC`]. The board is
/// single-core, so SGIs are otherwise unused.
const AUDIO_SGI: u8 = 8;
/// The audio SGI's GIC priority (lower is more urgent): less urgent than the hard-RT IRQs
/// (OSTM 14, DMAC 13, UART/MIDI 10), so they preempt the render, and below PMR (31), so it is
/// forwarded.
const AUDIO_SGI_PRIORITY: Priority = Priority::P20;

/// Drives [`AUDIO_EXEC`] from [`AUDIO_SGI`]. The HAL dispatch acks and EOIs around it, with IRQs
/// re-enabled for nesting.
struct AudioSgi;

impl rza1_hal::interrupt::Handler<rza1_hal::interrupt::typelevel::SGI8> for AudioSgi {
    unsafe fn on_interrupt() {
        // Mark the audio context for `deluge_in_audio_context()`, which the resource manager's
        // asymmetric critical section keys off. It must wrap the whole poll, or the manager masks
        // on the one path that must not.
        let prev = crate::services::audio_context_enter();
        // SAFETY: only called from the SGI handler, after AUDIO_EXEC.start().
        unsafe { AUDIO_EXEC.on_interrupt() };
        crate::services::audio_context_exit(prev);
    }
}

/// The preemptive executor for the storage tasks, between audio and thread mode in priority.
///
/// Thread-mode storage waits are non-yielding spins, and the tasks here hold the filesystem mutex
/// across their SD awaits, so they must be able to preempt thread mode to release it.
static STREAM_EXEC: InterruptExecutor = InterruptExecutor::new();

/// The GIC software-generated interrupt driving [`STREAM_EXEC`].
const STREAM_SGI: u8 = 9;
/// The storage SGI's GIC priority: less urgent than [`AUDIO_SGI_PRIORITY`], so audio preempts
/// it, and below PMR (31), so it is forwarded.
const STREAM_SGI_PRIORITY: Priority = Priority::P24;
// The event stream runs these interrupts as their tiers, not as interrupt contexts of their own.
const _: () = assert!(
    crate::trace::irq::TIER_SGIS[0] == AUDIO_SGI as u16
        && crate::trace::irq::TIER_SGIS[1] == STREAM_SGI as u16
);

/// Drives [`STREAM_EXEC`] from [`STREAM_SGI`]. The HAL dispatch acks and EOIs around it.
///
/// Unlike [`AudioSgi`] it does not mark the audio context: audio preempts this context,
/// so its resource-manager accesses must keep masking.
struct StreamSgi;

impl rza1_hal::interrupt::Handler<rza1_hal::interrupt::typelevel::SGI9> for StreamSgi {
    unsafe fn on_interrupt() {
        // Mark the storage tier for `tier::current()` across the poll. The CPU mode cannot tell:
        // the shared IRQ entry has already switched to SYS mode, the mode thread code runs in.
        let _storage = crate::tier::storage_isr();
        // SAFETY: only called from the SGI handler, after STREAM_EXEC.start().
        unsafe { STREAM_EXEC.on_interrupt() };
    }
}

rza1_hal::bind_interrupts!(struct SgiIrqs {
    SGI8 => AudioSgi;
    SGI9 => StreamSgi;
});

// The SGI numbers the executors start on are the ones `SgiIrqs` binds.
const _: () = assert!(
    AUDIO_SGI as u16
        == <rza1_hal::interrupt::typelevel::SGI8 as rza1_hal::interrupt::Interrupt>::ID
        && STREAM_SGI as u16
            == <rza1_hal::interrupt::typelevel::SGI9 as rza1_hal::interrupt::Interrupt>::ID
);

/// Spawns the storage tasks onto [`STREAM_EXEC`] from inside it.
///
/// `InterruptExecutor::start` hands out a `SendSpawner`, but the fill task's future holds a raw
/// `DelugeResource*` and is not `Send`; this `Send` task gets the executor's own `Spawner`.
///
/// Every task here holds the filesystem mutex across an SD await, so none may share an executor
/// with a thread-mode caller's non-yielding `sim_block::block_on` spin: that would deadlock.
#[embassy_executor::task]
async fn stream_bootstrap() {
    // SAFETY: this task only ever runs on STREAM_EXEC (it is spawned onto it and nowhere
    // else), so the Spawner yielded here belongs to STREAM_EXEC, and the non-Send task
    // spawned with it never leaves the executor it was created on.
    let spawner = unsafe { Spawner::for_current_executor() }.await;
    spawner.spawn(streaming_loader::streaming_fill_task().unwrap());
    spawner.spawn(audio_loader::audio_load_task().unwrap());
    spawner.spawn(file_prefix::file_prefix_task().unwrap());
    spawner.spawn(file_directory::file_directory_task().unwrap());
    spawner.spawn(file_bytes::file_bytes_task().unwrap());
    spawner.spawn(file_stream::file_stream_task().unwrap());
}

/// Brings up the platform and runs the executors; never returns.
///
/// Called from the binary's `main`, which the HAL reset handler enters with the caches and MMU
/// off and the stacks set up.
pub fn start() -> ! {
    // The event ring's channel first: its writer drops frames until `trace::ready()`. The ring buffer + control block
    // live in uncached SRAM (.rtt_buffer / rza1-rt's link_rtt.x).
    #[cfg(all(feature = "rtt", not(feature = "rig-harness")))]
    {
        // Down 0 takes the host's level lines (`L <hash> <level>`). The two buffers total the rig harness image's
        // 16,320 bytes, which the RTT region holds with one up and one down channel.
        let channels = rtt_target::rtt_init! {
            up: { 0: { size: 16288, name: "deluge-events", section: ".rtt_buffer" } }
            down: { 0: { size: 32, name: "Terminal", section: ".rtt_buffer" } }
            section_cb: ".rtt_buffer"
        };
        crate::trace::init(channels.up.0);
        crate::trace::channels::set_input_channel(channels.down.0);
    }
    // The rig harness takes the host's script gestures and level lines on down channel 0. Its up channel is
    // 1 KB and a cache line smaller than the default's, so both channels fit the RTT region sized to
    // the default's one buffer (`linker/memory_rtt.x`).
    #[cfg(feature = "rig-harness")]
    {
        let channels = rtt_target::rtt_init! {
            up: { 0: { size: 15296, name: "deluge-events", section: ".rtt_buffer" } }
            down: { 0: { size: 1024, name: "Terminal", section: ".rtt_buffer" } }
            section_cb: ".rtt_buffer"
        };
        crate::trace::init(channels.up.0);
        crate::peripherals::rig_harness::set_input_channel(channels.down.0);
    }

    // No Rust SRAM heap: any static pool would come out of the C++ app's fast on-chip heap, which
    // starts at the image end. `deluge_bsp::heap::SRAM` stays uninitialised, so an allocation from it
    // fails; give it an arena before anything needs one.

    // The chip (CPG/PLL, module clocks, GIC, the embassy-time OSTM driver), then the board (MMU,
    // L1+L2 caches, SDRAM controller). The board's peripherals and pins come back by role.
    let board = deluge_bsp::Board::new(rza1_hal::init(deluge_bsp::system::BOARD_CONFIG));
    let pins = board.pins;
    // SAFETY: once, straight after the MMU and caches came up, before anything reads the flash.
    unsafe { crate::peripherals::flash::seal_xip_window() };
    // The cycle counter the app measures its render with, before anything reads it.
    crate::services::enable_cycle_counter();
    // The event ring writes from now on: the MMU is on (until then an unaligned copy faults) and embassy-time, its
    // clock, runs (`rza1_hal::init` started it).
    #[cfg(feature = "rtt")]
    crate::trace::ready();

    // The logger only now, with the MMU on. Until then all memory is strongly ordered and an
    // unaligned access faults, and formatting may read unaligned: built for size, LLVM lowers
    // `core::fmt`'s template reads to `__aeabi_uread4`, a plain `ldr`. With no logger set, the
    // `log` macros return before formatting, so the HAL's own pre-MMU lines are dropped, not run.
    crate::trace::log_backend::install();
    crate::trace::dlog_sink::install();
    dlog::info!(
        "platform",
        "deluge-rust: boot — Rust/Embassy BSP for RZ/A1L"
    );
    dlog::info!("platform", "deluge-rust: clocks/MMU/cache/SDRAM/GIC up");

    // Zero the app's SDRAM .bss: the loader placed its SDRAM content.
    unsafe { boot_mem::init_sdram_memory() };
    // Timed output's service lives there: written once, before anything (an interrupt included) reaches it.
    crate::timed_output::init();

    // The Rust SDRAM allocator gets the reserved top slice; the app's heap runs
    // `__heap_start..RUST_SDRAM_BASE`.
    unsafe {
        allocator::SDRAM.init(
            boot_mem::RUST_SDRAM_BASE as *mut u8,
            boot_mem::RUST_SDRAM_RESERVE,
        )
    };
    dlog::info!("platform", "deluge-rust: SDRAM memory image ready");

    // Run C++ global constructors before any application code touches globals.
    unsafe { boot_mem::run_init_array() };
    dlog::info!("platform", "deluge-rust: C++ global constructors done");

    // Clocks, caches, SDRAM and the static constructors are up, and IRQs are still masked.
    // Only a `DELUGE_DSP_BENCH` tree has a bench to run, so a normal image carries neither the call
    // nor the `bench_park` task.
    // SAFETY: C ABI with no arguments; called once, before `deluge_app_init`.
    #[cfg(dsp_bench)]
    let bench_ran = unsafe { sys::deluge_app_bench() };
    #[cfg(not(dsp_bench))]
    let bench_ran = false;

    // GIC source registration, before the global interrupt enable below. The PIC UART starts at
    // 31250 bps; `control::pic_pump` runs the handshake up to 200000 bps.
    deluge_bsp::uart::init_pic(
        board.pic_uart,
        pins.pic,
        board.dma.pic_rx,
        board.dma.pic_tx,
        31_250,
    );
    // DIN receives on RXI, so each byte is stamped as it arrives; its DMA channel goes unused. The
    // ring is in SDRAM (`.sdram_bss`, zeroed at boot) to spare internal SRAM.
    #[unsafe(link_section = ".sdram_bss")]
    static mut MIDI_RX: [u8; 256] = [0; 256];
    #[unsafe(link_section = ".sdram_bss")]
    static mut MIDI_RX_TICKS: [u64; 256] = [0; 256];
    // SAFETY: start runs once, so the buffers are lent to the one receiver.
    let (rx, ticks) = unsafe {
        (
            &mut *core::ptr::addr_of_mut!(MIDI_RX),
            &mut *core::ptr::addr_of_mut!(MIDI_RX_TICKS),
        )
    };
    deluge_bsp::uart::init_midi_stamped(board.midi_uart, pins.midi, 31_250, rx, ticks);
    // The SD slot's controller, once; `sd::init` identifies the card when it is needed.
    deluge_bsp::sd::init_hw(board.sd_card, pins.sd, board.dma.sd_tx, board.dma.sd_rx);
    // The encoders' A-pin interrupts, and their 1 ms pin poll on MTU2 ch3.
    unsafe { deluge_bsp::encoder::irq_init(board.encoder_poll_timer, pins.encoders) };
    // The plain GPIO signals: the jack detects and the speaker enable (amplifier off), the SYNC and
    // battery LEDs (off), and the battery-voltage sense input muxed to the ADC.
    deluge_bsp::jacks::init(pins.jacks);
    signals::leds_init(pins.sync_led, pins.battery_led);
    deluge_bsp::battery::init(pins.volt_sense);
    // The sample-accurate MIDI/gate one-shot timer (MTU2 ch2), which the timed output service arms.
    signals::gate_timer_setup(board.gate_timer);
    // RSPI0, shared by the OLED and the CV DAC, then the DAC's linearity sequence on it. Both run
    // before the executor: `display::oled_render` draws as soon as the PIC is ready, and the DAC
    // bring-up must not find RSPI0 mid-frame.
    deluge_bsp::bus::init(board.shared_spi, pins.spi, board.dma.oled);
    // Once, at startup, with interrupts masked and the time driver running (the DAC's settle delay
    // polls OSTM0).
    deluge_bsp::cv_gate::init(pins.cv_gate);
    // Trigger clock in: P1_14 → IRQ6 on the falling edge (an on-board transistor inverts the
    // input). The app's handler runs from the cooperative `trigger_clock_task`, between app ticks.
    // SAFETY: once, at startup, with interrupts masked.
    unsafe { deluge_bsp::trigger_clock::irq_init(pins.trigger) };
    // USB0: `usb::usb_task` brings it up, a host first.
    let usb0 = board.usb0;
    // A DMA channel each for USB audio's streams, taken by each device session; the sample rate converter's, which is
    // not used.
    let usb_audio_channels = usb::AudioChannels {
        to_host: board.dma.scux_ffd0,
        from_host: board.dma.scux_ffu0,
    };
    // SSI0 waits for the C++ init sequence's `deluge_board_init_audio`.
    board::stash_audio(
        board.audio_ssi,
        pins.audio,
        board.dma.ssi_tx,
        board.dma.ssi_rx,
    );

    // Each SGI line is enabled only after its executor has started, below, so a handler never
    // runs before the executor it drives exists.
    rza1_hal::interrupt::bind::<typelevel::SGI8, AudioSgi>(SgiIrqs);
    typelevel::SGI8::set_priority(AUDIO_SGI_PRIORITY);
    rza1_hal::interrupt::bind::<typelevel::SGI9, StreamSgi>(SgiIrqs);
    typelevel::SGI9::set_priority(STREAM_SGI_PRIORITY);

    // Unmask IRQs so the time driver and peripheral ISRs fire.
    unsafe { cortex_ar::interrupt::enable() };

    // The SGI pender otherwise derives the GIC Distributor from CBAR, which is only valid on MPCore
    // parts; here it would write GICD_SGIR to a bogus address and audio would never run. Must
    // precede any use of the interrupt executors.
    embassy_executor::set_gicd_base(0xE820_1000);

    // A bench image runs the bench at boot and parks: it starts none of the app's tasks, so its link
    // carries none of the app they reach, and the room goes to the bench's cases.
    #[cfg(not(dsp_bench))]
    {
        // The render task waits for boot to finish before its first tick.
        AUDIO_EXEC
            .start(AUDIO_SGI)
            .spawn(crate::audio::render::render_task().unwrap());
        // SAFETY: the audio executor it drives has started.
        unsafe { typelevel::SGI8::enable() };

        STREAM_EXEC
            .start(STREAM_SGI)
            .spawn(stream_bootstrap().unwrap());
        // SAFETY: the stream executor it drives has started.
        unsafe { typelevel::SGI9::enable() };
    }

    let executor: &'static mut Executor = unsafe {
        let p = core::ptr::addr_of_mut!(EXECUTOR);
        (*p).write(Executor::new());
        (*p).assume_init_mut()
    };
    executor.run(move |spawner: Spawner| {
        // Decodes pad and button input.
        spawner.spawn(control::pic_pump().unwrap());
        // The sole PIC transmitter: drains the LED/pad output queue.
        spawner.spawn(control::pad_render().unwrap());
        // Streams the panel to the probe for scripted runs on the rig.
        #[cfg(feature = "rig-harness")]
        spawner.spawn(crate::peripherals::rig_harness::stream_task().unwrap());
        // Applies the host's script gestures on the rig.
        #[cfg(feature = "rig-harness")]
        spawner.spawn(crate::peripherals::rig_harness::input_task().unwrap());
        // The event stream's heartbeat.
        #[cfg(feature = "rtt")]
        spawner.spawn(heartbeat_task().unwrap());
        // The host's level lines on down 0 (the rig harness's input task reads them in its images).
        #[cfg(all(feature = "rtt", not(feature = "rig-harness")))]
        spawner.spawn(crate::trace::channels::level_task().unwrap());
        // A bench image never starts the app (the bench always runs in one): this task blanks the
        // panel and the pads, then parks. It owns the panel, so `oled_render` is not spawned, and
        // no task that reaches the app is.
        #[cfg(dsp_bench)]
        {
            let _ = (bench_ran, usb0, usb_audio_channels);
            spawner.spawn(bench_park().unwrap());
        }
        #[cfg(not(dsp_bench))]
        {
            let _ = bench_ran;
            // Calls the app's clock-in handler once per captured edge.
            spawner.spawn(cv_gate::trigger_clock_task().unwrap());
            // USB0: once the app starts it, a host for MIDI devices or the computer's device (MIDI port 1), as the
            // app's role asks.
            spawner.spawn(usb::usb_task(usb0, spawner, usb_audio_channels).unwrap());
            // SSD1309 init and frame streaming over RSPI0.
            spawner.spawn(display::oled_render().unwrap());
            spawner.spawn(app_task().unwrap());
            // Runs the app's jobs once boot has finished.
            spawner.spawn(crate::app_loop::app_loop().unwrap());
            // Re-identifies the card after a swap. Its own task because `sd::init()` needs
            // embassy-time timers, which a blocking storage call cannot run.
            spawner.spawn(sd::card_service().unwrap());
        }
    });
}

/// Boots the C++ app, then parks.
///
/// Once `deluge_app_init` returns, the render task and the app loop drive the app.
#[embassy_executor::task]
async fn app_task() {
    // SD comes up before `deluge_app_init`, so the boot settings read finds the card. First wait
    // for the PIC's baud-rate handshake: `sd::init()` racing it garbles the pads. Async, because
    // `sd::init`'s timers cannot run under `block_on`.
    deluge_bsp::pic::wait_ready().await;
    crate::storage::sd::boot_init().await;

    // Give `FS_ALLOCATOR` its arena and mount the filesystem before `deluge_app_init`, for the
    // first sample load. A failed mount does not stop boot, but streamed samples then won't load.
    {
        // For LFN scan scratch and handle-table strings. In SDRAM (`.sdram_bss`, zeroed at boot before
        // any task runs): the file system's metadata work runs on the loader tier, never in a render, and
        // never as a DMA target, so it does not need on-chip SRAM, which the image fills.
        const EFATFS_ARENA_SIZE: usize = 96 * 1024;
        #[unsafe(link_section = ".sdram_bss")]
        static mut EFATFS_ARENA: [u8; EFATFS_ARENA_SIZE] = [0; EFATFS_ARENA_SIZE];

        // SAFETY: only this block touches the function-local `EFATFS_ARENA`, and `app_task` runs
        // once. `addr_of_mut!` avoids a reference to the `static mut`.
        let (base, size) = unsafe {
            let p = core::ptr::addr_of_mut!(EFATFS_ARENA);
            (p.cast::<u8>(), core::mem::size_of_val(&*p))
        };
        // SAFETY: `base`/`size` describe that exclusively owned `'static` arena, and
        // `deluge_heap_create` writes only within it.
        let handle = unsafe { fs_alloc::deluge_heap_create(base, size) };
        assert!(
            !handle.is_null(),
            "efatfs: {EFATFS_ARENA_SIZE}-byte arena too small for a DelugeHeap control block"
        );
        FS_ALLOCATOR.init(handle);
        dlog::info!(
            "platform",
            "efatfs: FS_ALLOCATOR initialised over a {} KiB arena",
            EFATFS_ARENA_SIZE / 1024
        );

        match crate::storage::efatfs::device::mount().await {
            Ok(()) => dlog::info!("platform", "efatfs: mounted"),
            Err(status) => {
                dlog::warn!(
                    "platform",
                    "efatfs: mount failed ({status}) — streamed samples will not load",
                    status
                )
            }
        }
    }

    dlog::info!(
        "platform",
        "deluge-rust: deluge_app_init() (registers the app's jobs)"
    );
    unsafe { sys::deluge_app_init(board::deluge_board()) };
    boot::mark_finished();
    dlog::info!("platform", "deluge-rust: boot finished");

    core::future::pending::<()>().await
}

/// Every 4 s, a heartbeat: a late reader checks its ELF and re-anchors its clock, and a quiet stream still reports
/// drops. Then the interrupt contexts' names and the stats' reports.
#[cfg(feature = "rtt")]
#[embassy_executor::task]
async fn heartbeat_task() {
    loop {
        embassy_time::Timer::after_secs(4).await;
        crate::trace::heartbeat();
        crate::trace::irq::announce();
        crate::trace::stats::heartbeat();
    }
}

/// Turns off everything a bench image would otherwise leave lit, then parks without starting the
/// app.
///
/// The PIC (pads, button LEDs, gold-knob rings) and the OLED controller keep their state across a
/// CPU reset, so after a bench boot they would hold whatever the previous boot left, for as long
/// as the device stays powered. This task blanks them all. It is the panel's sole owner in a bench
/// image ([`display::oled_render`] is not spawned), so its OLED commands cannot interleave with a
/// frame.
#[cfg(dsp_bench)]
#[embassy_executor::task]
async fn bench_park() {
    use deluge_bsp::{oled, pic, rgb};

    /// Column pairs the PIC drives: the 16 main columns, then the sidebar as pair 8.
    const COLUMN_PAIRS: u8 = (rgb::COLS / 2) as u8;
    /// Button LEDs: `NUM_LED_COLS` × `NUM_LED_ROWS` (`board_config.h`), ids 0–35.
    const BUTTON_LEDS: u8 = 9 * 4;
    /// Gold knobs with an indicator ring: `NUM_LEVEL_INDICATORS` (`board_config.h`).
    const GOLD_KNOBS: u8 = 2;

    // A command sent mid-handshake would go out at the wrong baud rate.
    pic::wait_ready().await;

    let black = [[0u8; 3]; 16];
    for pair in 0..COLUMN_PAIRS {
        pic::set_column_pair_rgb(pair, &black).await;
    }
    pic::done_sending_rows().await;
    for id in 0..BUTTON_LEDS {
        pic::led_off(id).await;
    }
    for knob in 0..GOLD_KNOBS {
        pic::set_gold_knob_indicators(knob, [0; 4]).await;
    }

    // `init` powers and configures the panel and clears its RAM. The blank frame leaves the
    // visible window dark should anything turn the display back on, then the panel goes off.
    oled::init().await;
    let mut fb = oled::FrameBuffer::new();
    fb.fill(0x00);
    oled::send_frame(&fb).await;
    oled_display_off().await;

    // tools/dsp_bench.py waits for this event (by its first word) before the probe detaches.
    log::info!(target: "bench", "BENCH-PARKED pads, LEDs and OLED off");
    core::future::pending::<()>().await
}

/// Sends the SSD1309 DISPLAY OFF command, which puts the panel to sleep with every pixel dark.
///
/// Follows `oled::send_frame`'s bus discipline: RSPI0 is held from before the PIC asserts the
/// OLED's chip-select until it confirms the deselect, so no CV write can clock into the panel.
/// DC goes low for the command and back high, the data mode `oled::send_frame` expects.
#[cfg(dsp_bench)]
async fn oled_display_off() {
    use deluge_bsp::{bus, pic};

    /// SSD1309 DISPLAY OFF (sleep mode).
    const SSD1309_DISPLAY_OFF: u8 = 0xAE;

    let mut bus = bus::lock_rspi0().await;
    bus.reconfigure_8bit();
    // The PIC handles its commands in order, so the select echo also confirms DC is low.
    pic::oled_dc_low().await;
    pic::oled_select().await;
    pic::wait_oled_selected().await;
    bus.send8(SSD1309_DISPLAY_OFF);
    bus.wait_end();
    pic::oled_dc_high().await;
    pic::oled_deselect().await;
    pic::wait_oled_deselected().await;
}
