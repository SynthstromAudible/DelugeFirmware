//! USB0's role (`libdeluge/usb.h`): a host for the MIDI devices plugged into the Deluge, or a device on a computer.
//!
//! [`usb_task`] waits for the app's start, then runs one session at a time, in the role the app asked for:
//! - **a host**: the SDK's supervisor enumerates what is plugged in, and the hosted MIDI slots
//!   ([`usb_host`](super::usb_host)) serve the app;
//! - **Auto's window**: a host that, if nothing connects within [`HOST_WINDOW`], stops and becomes the device; a
//!   connection within the window keeps the host role until the role changes;
//! - **the device**: the Deluge enumerates as a class-compliant USB-MIDI 1.0 device and, when the app started it with
//!   audio, a USB Audio Class 2.0 one. The app reaches the computer's USB-MIDI stream through
//!   [`midi`](super::midi), port 1, and the audio streams through [`usb_audio`](super::usb_audio).
//!
//! A role change (`deluge_usb_set_role`) ends the session as an unplug would: a host's supervisor shuts down, every
//! hosted device's task ending; the device drops off the bus, its MIDI and audio sessions ended. The next session
//! then brings the port up in the new role. A change to the role the session serves does nothing; Auto decides again.

use core::mem::MaybeUninit;
use core::ptr::addr_of_mut;
use core::sync::atomic::{AtomicBool, AtomicU8, Ordering};

use deluge_bsp::board::{ScuxFfd0Dma, ScuxFfu0Dma};
use deluge_bsp::usb::host::{StopOutcome, SupervisorStop};
use embassy_futures::select::{Either, select};
use embassy_sync::blocking_mutex::raw::CriticalSectionRawMutex;
use embassy_sync::signal::Signal;
use embassy_usb::{Builder, Config};
use rza1_hal::usb::{Rusb1Driver, init_device_mode, init_host_mode};
use usb_classes::midi::{self, MidiClassHandler, MidiPort};

use super::usb_audio::{self, AudioHandler};
use super::usb_computer::{self, COMPUTER, ComputerHandler};
use super::usb_role::{Session, plan_first_session, role_from_c, session_for};

/// The USB-MIDI ports a computer sees, one per cable: port 1 for MIDI, port 2 for MPE (an MPE zone's member channels
/// kept clear of ordinary per-channel MIDI), port 3 for tools (SysEx only, so one can reach the Deluge while a DAW holds
/// the others). As many as the libdeluge ABI says, or this does not compile.
const _: () =
    assert!(usb_computer::PORT_NAMES.len() == crate::sys::DELUGE_USB_MIDI_DEVICE_PORTS as usize);
static USB_MIDI_PORTS: [MidiPort; crate::sys::DELUGE_USB_MIDI_DEVICE_PORTS as usize] = [
    MidiPort::named(usb_computer::PORT_NAMES[0]),
    MidiPort::named(usb_computer::PORT_NAMES[1]),
    MidiPort::named(usb_computer::PORT_NAMES[2]),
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
static mut COMPUTER_HANDLER: ComputerHandler = ComputerHandler;

// A development USB identity, not a product ID. TODO: replace with an owned VID/PID before
// distribution (see `deluge_bsp::usb::ids`).
const USB_VID: u16 = 0x16D0;
const USB_PID: u16 = 0x0EDA;

/// How long Auto's window keeps the port a host with nothing connected before it becomes the device.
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

/// Which configuration the app started the port with; set once.
static STARTED: AtomicU8 = AtomicU8::new(NOT_STARTED);
/// Whether the app started the port with the USB audio function, whatever role it is in now.
pub(crate) fn started_with_audio() -> bool {
    STARTED.load(Ordering::Acquire) == STARTED_WITH_AUDIO
}

/// Wakes [`usb_task`] once [`STARTED`] is set.
static START: Signal<CriticalSectionRawMutex, ()> = Signal::new();
/// The role the start asked for, as its C value.
static START_ROLE: AtomicU8 = AtomicU8::new(0);
/// A role set before the start ([`NO_ROLE`] for none): newer than the start's, so it wins.
static EARLY_ROLE: AtomicU8 = AtomicU8::new(NO_ROLE);
const NO_ROLE: u8 = u8::MAX;
/// A role set after the start, as its C value: the session running ends unless it serves it. Only the latest waits.
static ROLE_CHANGED: Signal<CriticalSectionRawMutex, u8> = Signal::new();

/// Whether the port is a host: while a host session (Auto's window included) runs.
static HOST: AtomicBool = AtomicBool::new(false);
/// Controls the host supervisor's runs: Auto's window stop and a role change's shutdown.
static SUPERVISOR_STOP: SupervisorStop = SupervisorStop::new();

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
    let config = if with_audio {
        STARTED_WITH_AUDIO
    } else {
        STARTED_MIDI
    };
    START_ROLE.store(role, Ordering::Release);
    if STARTED
        .compare_exchange(NOT_STARTED, config, Ordering::AcqRel, Ordering::Acquire)
        .is_ok()
    {
        START.signal(());
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn deluge_usb_set_role(role: crate::sys::DelugeUsbRole) {
    // The app makes both calls from its one task, so the start can't slip between the check and the store.
    if STARTED.load(Ordering::Acquire) == NOT_STARTED {
        EARLY_ROLE.store(role, Ordering::Release);
    } else {
        ROLE_CHANGED.signal(role);
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn deluge_usb_is_host() -> bool {
    is_host()
}

abi_pin!(deluge_usb_start, deluge_usb_set_role, deluge_usb_is_host);

/// The DMA channels USB audio's streams take, a device session at a time.
pub struct AudioChannels {
    pub to_host: rza1_hal::Peri<'static, ScuxFfd0Dma>,
    pub from_host: rza1_hal::Peri<'static, ScuxFfu0Dma>,
}

/// Background task: waits for the app's start, then runs the sessions the role asks for, one at a time.
#[embassy_executor::task]
pub async fn usb_task(
    mut usb0: rza1_hal::Peri<'static, rza1_hal::peripherals::USB0>,
    spawner: embassy_executor::Spawner,
    mut audio: AudioChannels,
) {
    START.wait().await;
    let with_audio = STARTED.load(Ordering::Acquire) == STARTED_WITH_AUDIO;
    let early = EARLY_ROLE.load(Ordering::Acquire);
    let mut session = plan_first_session(
        role_from_c(START_ROLE.load(Ordering::Acquire)),
        (early != NO_ROLE).then(|| role_from_c(early)),
    );
    loop {
        session = match session {
            Session::Window => run_host(&mut usb0, spawner, true).await,
            Session::Host => run_host(&mut usb0, spawner, false).await,
            Session::Device => run_device(&mut usb0, &mut audio, with_audio).await,
        };
    }
}

/// A host session, with Auto's window first when `window`: runs the SDK's supervisor until the role changes to one
/// it doesn't serve, or, in the window, until it gives the port up with nothing connected. Returns the next session.
async fn run_host(
    usb0: &mut rza1_hal::Peri<'static, rza1_hal::peripherals::USB0>,
    spawner: embassy_executor::Spawner,
    mut window: bool,
) -> Session {
    // SAFETY: the host driver holds this copy until the supervisor returns (it drops the driver then), and the session
    // ends only after that ([`SupervisorStop::ended`]); no other copy is in use meanwhile.
    let (_port, host_driver) = init_host_mode(unsafe { usb0.clone_unchecked() }, UsbIrqs);
    bind_metered();
    match deluge_bsp::usb::host::usb_host_supervisor(host_driver, spawner, &SUPERVISOR_STOP) {
        Ok(token) => spawner.spawn(token),
        Err(_) => {
            log::error!("usb: no room for the host supervisor; the port serves a computer");
            return Session::Device;
        }
    }
    HOST.store(true, Ordering::Release);
    let next = loop {
        let change = if window {
            match select(embassy_time::Timer::after(HOST_WINDOW), ROLE_CHANGED.wait()).await {
                Either::First(()) => {
                    window = false;
                    SUPERVISOR_STOP.request();
                    if SUPERVISOR_STOP.outcome().await == StopOutcome::HostKept {
                        log::info!("usb: a device connected, the port stays a host");
                        continue;
                    }
                    // The supervisor gave the port up by itself.
                    SUPERVISOR_STOP.ended().await;
                    HOST.store(false, Ordering::Release);
                    return Session::Device;
                }
                Either::Second(role) => role,
            }
        } else {
            ROLE_CHANGED.wait().await
        };
        match session_for(role_from_c(change)) {
            // Devices: the port is a host already; a window still running is over.
            Session::Host => window = false,
            next => break next,
        }
    };
    SUPERVISOR_STOP.shut_down();
    SUPERVISOR_STOP.ended().await;
    HOST.store(false, Ordering::Release);
    log::info!("usb: host role ended");
    next
}

/// A device session: builds the device the start asked for, then runs the embassy-usb device state machine (enumeration,
/// control requests) and the two MIDI 1.0 endpoint pumps until the role changes to another. The audio streams need no
/// task: a DMA channel each moves their packets. Returns the next session.
async fn run_device(
    usb0: &mut rza1_hal::Peri<'static, rza1_hal::peripherals::USB0>,
    audio: &mut AudioChannels,
    with_audio: bool,
) -> Session {
    // SAFETY: the device driver holds this copy for the session, which drops it (with the device) before it ends.
    let (_port, driver) = init_device_mode(unsafe { usb0.clone_unchecked() }, UsbIrqs);
    bind_metered();

    let mut config = Config::new(USB_VID, USB_PID);
    config.manufacturer = Some("Synthstrom Audible");
    config.product = Some("Deluge");
    // The configuration's descriptors, which hosts cache by this: the MIDI-only device's differ from the audio one's.
    // 0x0024/0x0025 from the third ("Deluge SysEx") MIDI port, so a host that cached the two-port descriptors reads
    // them again (0x0022/0x0023 were MIDI phase 3c's two named ports).
    config.device_release = if with_audio { 0x0024 } else { 0x0025 };
    config.self_powered = false;
    config.max_power = 250; // 500 mA

    let next = {
        // SAFETY: one session at a time uses the buffers and handler homes, and the last one's device, which held
        // them, was dropped when it ended.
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
            // SAFETY: the last session's streams, the only users of these channels, were dropped in its
            // `usb_audio::end_session`.
            let (to_host, from_host) = unsafe {
                (
                    rza1_hal::dmac::Dma::new_without_interrupt(audio.to_host.clone_unchecked()),
                    rza1_hal::dmac::Dma::new_without_interrupt(audio.from_host.clone_unchecked()),
                )
            };
            let handler = usb_audio::build(&mut builder, to_host, from_host);
            // SAFETY: as above; the builder holds the only reference from now on.
            let handler_ref = unsafe { (*addr_of_mut!(AUDIO_HANDLER)).write(handler) };
            builder.handler(handler_ref);
        }

        // The app speaks whole USB-MIDI event packets (SysEx included), so the class passes them
        // through instead of decoding them; selected before the endpoint pumps run.
        midi::use_packets();
        // MIDI 1.0 alone: only its endpoints are served, and a host that supports MIDI 2.0 (Linux) would otherwise
        // pick the MIDI 2.0 alternate and get nothing. RUSB1 runs the bus at high speed: 512-byte bulk packets.
        let (handler, eps) = midi::build_midi1(&mut builder, midi::BusSpeed::High, &USB_MIDI_PORTS);
        // SAFETY: as above.
        let handler_ref = unsafe { (*addr_of_mut!(MIDI_HANDLER)).write(handler) };
        builder.handler(handler_ref);
        // Numbers each connection to a computer, for the app's endpoint. SAFETY: as above.
        builder.handler(unsafe { &mut *addr_of_mut!(COMPUTER_HANDLER) });

        let mut device = builder.build();
        log::info!(
            "usb: device started ({})",
            if with_audio { "MIDI + audio" } else { "MIDI" }
        );
        let serving = core::pin::pin!(embassy_futures::join::join3(
            device.run(),
            // MIDI 1.0 OUT endpoint (computer → Deluge) into the class RX packet queue.
            midi::run_rx_midi1::<Rusb1Driver<'static>>(eps.ep_out_midi1),
            // The class TX packet queue out the MIDI 1.0 IN endpoint (Deluge → computer).
            midi::run_tx_midi1::<Rusb1Driver<'static>>(eps.ep_in_midi1),
        ));
        let mut serving = serving;
        loop {
            match select(serving.as_mut(), ROLE_CHANGED.wait()).await {
                // The device runs until it is dropped.
                Either::First(_) => break Session::Device,
                Either::Second(role) => match session_for(role_from_c(role)) {
                    Session::Device => {}
                    next => break next,
                },
            }
        }
        // The device, its endpoints and pumps drop here.
    };
    // As an unplug: the computer's MIDI reads disconnected with its queues empty, the audio streams idle.
    midi::DEFAULT_STATE.end_session();
    COMPUTER.end();
    if with_audio {
        usb_audio::end_session();
    }
    rza1_hal::usb::disconnect(usb0.reborrow());
    log::info!("usb: device role ended");
    next
}
