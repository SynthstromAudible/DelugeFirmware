//! The timed output service on the host. Stamps count the render cursor, and the play position is
//! the latest block's start plus the Embassy clock's time since it began: the render driver fires
//! the service after each block, and it sends what that clock has reached. A submit only queues,
//! so specs that take output without rendering flush first (`deluge_host_out_flush`). MIDI goes through
//! the host's port links ([`midi_ports`](crate::peripherals::midi_ports)): DIN where the host's DIN writes
//! always went (the simulator, or kept for specs), USB to the host's stand-ins; CV and gate writes are
//! kept as text for specs (`deluge_host_out_take`).

use std::sync::{LazyLock, Mutex};

use super::core::{
    Clock, Config, HOSTED_HELD, HOSTED_PACKETS, HOSTED_PACKETS_PER_FIRE, Outputs, Service,
    USB_HELD, USB_PACKETS, USB_PACKETS_PER_FIRE,
};
use crate::peripherals::midi_ports::{ComputerPort, DinPort, HostedPort};

const CONFIG: Config = Config {
    max_ahead_frames: crate::audio::capture_stamp::INPUT_LATENCY_FRAMES,
    cv_lead_micros: 50,
    tolerance_micros: 22,
};

/// [`CONFIG`] with no stamp in the future: everything queued is due.
const FLUSH: Config = Config {
    max_ahead_frames: 0,
    ..CONFIG
};

/// The host's service: DIN, the computer and each hosted slot's writer, over the host's stand-ins.
type HostService = Service<DinPort, ComputerPort, HostedPort>;

static SERVICE: LazyLock<Mutex<HostService>> = LazyLock::new(|| {
    Mutex::new(Service::new(
        DinPort,
        ComputerPort,
        core::array::from_fn(|slot| HostedPort::writer(slot as u8)),
    ))
});
/// CV and gate writes, one per line, oldest first.
static LOG: Mutex<String> = Mutex::new(String::new());

struct Host;

impl Outputs for Host {
    fn gate_set(&mut self, channel: u8, level: bool) {
        use core::fmt::Write;
        let mut log = LOG.lock().unwrap_or_else(|e| e.into_inner());
        let _ = writeln!(log, "gate{channel}={}", level as u8);
    }
    fn cv_write(&mut self, channel: u8, value: u16) -> bool {
        use core::fmt::Write;
        let mut log = LOG.lock().unwrap_or_else(|e| e.into_inner());
        let _ = writeln!(log, "cv{channel}={value}");
        true
    }
}

fn clock() -> Clock {
    Clock {
        frame: crate::audio::host::play_frame(),
        micros: 0,
    }
}

/// Run `f` on the service. What it queues goes out at the next [`fire`].
pub(crate) fn service<R>(f: impl FnOnce(&mut HostService) -> R) -> R {
    f(&mut SERVICE.lock().unwrap_or_else(|e| e.into_inner()))
}

/// The host's stand-in for the output timer's interrupt, which the render driver calls after each
/// block: send what the codec has reached.
pub(crate) fn fire() {
    let _ = SERVICE
        .lock()
        .unwrap_or_else(|e| e.into_inner())
        .fire(&CONFIG, clock(), &mut Host);
}

/// Send everything queued, due or not, as far as the outputs take it: for specs, which take output
/// without rendering. A fire sends at most a USB port's share of packets ([`USB_PACKETS_PER_FIRE`],
/// [`HOSTED_PACKETS_PER_FIRE`]), so this fires until nothing is left, or as many times as a full
/// queue and the held messages released into it need.
#[unsafe(no_mangle)]
pub extern "C" fn deluge_host_out_flush() {
    let mut service = SERVICE.lock().unwrap_or_else(|e| e.into_inner());
    // The most fires any port's queue and held messages take to go out
    let fires = (USB_PACKETS + USB_HELD)
        .div_ceil(USB_PACKETS_PER_FIRE)
        .max((HOSTED_PACKETS + HOSTED_HELD).div_ceil(HOSTED_PACKETS_PER_FIRE));
    for _ in 0..fires {
        if service.fire(&FLUSH, clock(), &mut Host).is_none() {
            break;
        }
    }
}

/// Moves whole lines of the CV and gate log into `dst` (at most `cap` bytes); returns the bytes
/// moved.
#[unsafe(no_mangle)]
pub extern "C" fn deluge_host_out_take(dst: *mut u8, cap: u32) -> u32 {
    let mut log = LOG.lock().unwrap_or_else(|e| e.into_inner());
    let mut n = 0;
    for line in log.split_inclusive('\n') {
        if n + line.len() > cap as usize {
            break;
        }
        n += line.len();
    }
    // SAFETY: the caller passes `cap` writable bytes; `n` <= cap.
    unsafe { core::ptr::copy_nonoverlapping(log.as_ptr(), dst, n) };
    log.drain(..n);
    n as u32
}
