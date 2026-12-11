//! USB0's role: a host for the MIDI devices plugged into the Deluge, or a device on a computer.
//!
//! At power-up the port is a host ([`usb_task`]): the SDK's supervisor enumerates what is plugged
//! in, and the hosted MIDI slots ([`usb_host`](super::usb_host)) serve the app. If nothing connects
//! within [`HOST_WINDOW`], the supervisor stops and the port becomes the device: the Deluge
//! enumerates as a class-compliant USB-MIDI 1.0 device and, when the app started it with audio
//! (`libdeluge/usb.h`'s `deluge_usb_start`), a USB Audio Class 2.0 one. A connection
//! within the window keeps the host role until power-off, and the app's start is recorded and
//! unused. The app reaches the computer's USB-MIDI stream through [`midi`](super::midi), port 1,
//! and the audio streams through [`usb_audio`](super::usb_audio).

use core::mem::MaybeUninit;
use core::ptr::addr_of_mut;
use core::sync::atomic::{AtomicBool, AtomicU8, Ordering};

use deluge_bsp::usb::host::{StopOutcome, SupervisorStop};
use embassy_sync::blocking_mutex::raw::CriticalSectionRawMutex;
use embassy_sync::signal::Signal;
use embassy_usb::{Builder, Config};
use rza1_hal::usb::{Rusb1Driver, init_device_mode, init_host_mode};
use usb_classes::midi::{self, MidiClassHandler, MidiPort};

use super::usb_audio::{self, AudioHandler};

/// The USB-MIDI ports a computer sees, one per cable: port 1 for MIDI, port 2 for MPE (an MPE zone's member channels
/// kept clear of ordinary per-channel MIDI). As many as the libdeluge ABI says, or this does not compile.
static USB_MIDI_PORTS: [MidiPort; crate::sys::DELUGE_USB_MIDI_DEVICE_PORTS as usize] = [
    MidiPort::named("Deluge MIDI"),
    MidiPort::named("Deluge MPE"),
];

// Descriptor and control buffers for the embassy-usb builder. The configuration descriptor holds
// USB-MIDI and the UAC2 function's AudioControl and two streaming interfaces, with room to spare.
static mut CONFIG_DESC: [u8; 768] = [0; 768];
static mut BOS_DESC: [u8; 64] = [0; 64];
static mut MSOS_DESC: [u8; 0] = [];
static mut CONTROL_BUF: [u8; 64] = [0; 64];
/// The class handlers' `'static` homes (`Builder::handler` takes a `'static` reference).
static mut MIDI_HANDLER: MaybeUninit<MidiClassHandler> = MaybeUninit::uninit();
static mut AUDIO_HANDLER: MaybeUninit<AudioHandler> = MaybeUninit::uninit();

// A development USB identity, not a product ID. TODO: replace with an owned VID/PID before
// distribution (see `deluge_bsp::usb::ids`).
const USB_VID: u16 = 0x16D0;
const USB_PID: u16 = 0x0EDA;

/// How long the port stays a host at power-up with nothing connected before it becomes the device.
pub const HOST_WINDOW: embassy_time::Duration = embassy_time::Duration::from_millis(2_000);

rza1_hal::bind_interrupts!(struct UsbIrqs {
    USB0 => rza1_hal::usb::DualRoleInterruptHandler<rza1_hal::peripherals::USB0>;
});

/// USB0's interrupt in either role, with its time metered: it carries control requests and MIDI, inside whatever it
/// interrupts.
struct MeteredUsbInterrupt;

impl rza1_hal::interrupt::Handler<rza1_hal::interrupt::typelevel::USB0> for MeteredUsbInterrupt {
    unsafe fn on_interrupt() {
        let began = crate::services::deluge_cycle_count();
        // SAFETY: the caller's contract: this is USB0's interrupt.
        unsafe {
            <rza1_hal::usb::DualRoleInterruptHandler<rza1_hal::peripherals::USB0> as rza1_hal::interrupt::Handler<
                rza1_hal::interrupt::typelevel::USB0,
            >>::on_interrupt()
        };
        crate::work_cycles::add_interrupt(
            crate::services::deluge_cycle_count().wrapping_sub(began),
        );
    }
}

rza1_hal::bind_interrupts!(struct MeteredUsbIrqs {
    USB0 => MeteredUsbInterrupt;
});

/// [`STARTED`]'s states: not started, started with USB-MIDI only, started with audio as well.
const NOT_STARTED: u8 = 0;
const STARTED_MIDI: u8 = 1;
const STARTED_WITH_AUDIO: u8 = 2;

/// Which configuration the app started the device with; set once.
static STARTED: AtomicU8 = AtomicU8::new(NOT_STARTED);
/// Wakes [`usb_task`] once [`STARTED`] is set.
static START: Signal<CriticalSectionRawMutex, ()> = Signal::new();

/// Whether the port is a host: from power-up until it becomes the device (never, if something
/// connected within [`HOST_WINDOW`]).
static HOST: AtomicBool = AtomicBool::new(true);
/// Asks the host supervisor to give the port up at the window's end.
static SUPERVISOR_STOP: SupervisorStop = SupervisorStop::new();

/// The role the app asked for, as its C value: the start's, or a later `deluge_usb_set_role`'s.
static ROLE: AtomicU8 = AtomicU8::new(0);

/// Whether USB0 is a host (`deluge_usb_is_host`).
pub fn is_host() -> bool {
    HOST.load(Ordering::Acquire)
}

/// Binds USB0's interrupt to the metered handler, after an `init_*_mode` bound its own.
fn bind_metered() {
    rza1_hal::interrupt::bind::<rza1_hal::interrupt::typelevel::USB0, MeteredUsbInterrupt>(
        MeteredUsbIrqs,
    );
}

#[unsafe(no_mangle)]
pub extern "C" fn deluge_usb_start(with_audio: bool, role: crate::sys::DelugeUsbRole) {
    ROLE.store(role, Ordering::Release);
    let config = if with_audio {
        STARTED_WITH_AUDIO
    } else {
        STARTED_MIDI
    };
    if STARTED
        .compare_exchange(NOT_STARTED, config, Ordering::AcqRel, Ordering::Acquire)
        .is_ok()
    {
        START.signal(());
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn deluge_usb_set_role(role: crate::sys::DelugeUsbRole) {
    ROLE.store(role, Ordering::Release);
}

#[unsafe(no_mangle)]
pub extern "C" fn deluge_usb_is_host() -> bool {
    is_host()
}

abi_pin!(deluge_usb_start, deluge_usb_set_role, deluge_usb_is_host);

/// Background task: brings USB0 up as a host and runs the SDK's supervisor; with nothing
/// connected within [`HOST_WINDOW`], stops it and serves the device ([`run_device`]).
#[embassy_executor::task]
pub async fn usb_task(
    usb0: rza1_hal::Peri<'static, rza1_hal::peripherals::USB0>,
    spawner: embassy_executor::Spawner,
    to_host_dma: rza1_hal::dmac::Dma<'static>,
    from_host_dma: rza1_hal::dmac::Dma<'static>,
) {
    // SAFETY: the host driver holds this copy until the supervisor returns it (it drops the driver
    // when it stops), and the device driver takes `usb0` only after that.
    let (_port, host_driver) = init_host_mode(unsafe { usb0.clone_unchecked() }, UsbIrqs);
    bind_metered();
    match deluge_bsp::usb::host::usb_host_supervisor(host_driver, spawner, &SUPERVISOR_STOP) {
        Ok(token) => spawner.spawn(token),
        Err(_) => {
            log::error!("usb: no room for the host supervisor");
            return;
        }
    }
    embassy_time::Timer::after(HOST_WINDOW).await;
    SUPERVISOR_STOP.request();
    if SUPERVISOR_STOP.outcome().await == StopOutcome::HostKept {
        log::info!("usb: a device connected, the port stays a host");
        return;
    }
    HOST.store(false, Ordering::Release);
    let (_port, driver) = init_device_mode(usb0, UsbIrqs);
    bind_metered();
    run_device(driver, to_host_dma, from_host_dma).await;
}

/// Waits for [`deluge_usb_start`], builds the device it asked for, then runs the
/// embassy-usb device state machine (enumeration, control requests) and the two MIDI 1.0 endpoint
/// pumps. The audio streams need no task: a DMA channel each moves their packets.
async fn run_device(
    driver: Rusb1Driver<'static>,
    to_host_dma: rza1_hal::dmac::Dma<'static>,
    from_host_dma: rza1_hal::dmac::Dma<'static>,
) {
    START.wait().await;
    let with_audio = STARTED.load(Ordering::Acquire) == STARTED_WITH_AUDIO;

    let mut config = Config::new(USB_VID, USB_PID);
    config.manufacturer = Some("Synthstrom Audible");
    config.product = Some("Deluge");
    // The configuration's descriptors, which hosts cache by this: the MIDI-only device's differ from the audio one's.
    // 0x0022/0x0023 from MIDI phase 3c's two named MIDI ports, so a host that cached the one-port descriptors reads
    // them again.
    config.device_release = if with_audio { 0x0022 } else { 0x0023 };
    config.self_powered = false;
    config.max_power = 250; // 500 mA

    // SAFETY: this runs once, so the buffers and handler homes have no other user.
    let mut builder = unsafe {
        Builder::new(
            driver,
            config,
            &mut *addr_of_mut!(CONFIG_DESC),
            &mut *addr_of_mut!(BOS_DESC),
            &mut *addr_of_mut!(MSOS_DESC),
            &mut *addr_of_mut!(CONTROL_BUF),
        )
    };

    // The audio function goes first: its interface numbers are fixed from 0.
    if with_audio {
        let handler = usb_audio::build(&mut builder, to_host_dma, from_host_dma);
        // SAFETY: written once, here; the builder holds the only reference from now on.
        let handler_ref = unsafe { (*addr_of_mut!(AUDIO_HANDLER)).write(handler) };
        builder.handler(handler_ref);
    }

    // The app speaks whole USB-MIDI event packets (SysEx included), so the class passes them
    // through instead of decoding them; selected before the endpoint pumps run.
    midi::use_packets();
    // MIDI 1.0 alone: only its endpoints are served, and a host that supports MIDI 2.0 (Linux) would otherwise pick the
    // MIDI 2.0 alternate and get nothing. RUSB1 runs the bus at high speed: 512-byte bulk packets.
    let (handler, eps) = midi::build_midi1(&mut builder, midi::BusSpeed::High, &USB_MIDI_PORTS);
    // SAFETY: as above.
    let handler_ref = unsafe { (*addr_of_mut!(MIDI_HANDLER)).write(handler) };
    builder.handler(handler_ref);

    let mut device = builder.build();
    log::info!(
        "usb: device started ({})",
        if with_audio { "MIDI + audio" } else { "MIDI" }
    );
    embassy_futures::join::join3(
        device.run(),
        // MIDI 1.0 OUT endpoint (computer → Deluge) into the class RX packet queue.
        midi::run_rx_midi1::<Rusb1Driver<'static>>(eps.ep_out_midi1),
        // The class TX packet queue out the MIDI 1.0 IN endpoint (Deluge → computer).
        midi::run_tx_midi1::<Rusb1Driver<'static>>(eps.ep_in_midi1),
    )
    .await;
}
