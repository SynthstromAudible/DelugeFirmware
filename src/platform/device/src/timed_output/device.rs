//! The timed output service on the device: its queues in SDRAM, filled under a critical section
//! and sent from there or from the MTU2 one-shot's interrupt.

use core::cell::RefCell;
use core::mem::MaybeUninit;
use core::sync::atomic::{AtomicBool, AtomicU32, Ordering};

use critical_section::Mutex;
use deluge_bsp::cv_gate;

use super::core::{Clock, Config, HOSTED_PORTS, Outputs, Service};
use crate::peripherals::midi_ports::{ComputerPort, DinPort, HostedPort};

pub(crate) const CONFIG: Config = Config {
    max_ahead_frames: crate::audio::capture_stamp::INPUT_LATENCY_FRAMES,
    // The SPI word and the MAX5136's settling, and more than the tolerance plus a frame, so the CV
    // goes on an earlier fire than its gate.
    cv_lead_micros: 50,
    // About a sample.
    tolerance_micros: 22,
};

/// The board's service: DIN, the computer and each hosted slot's writer.
type BoardService = Service<DinPort, ComputerPort, HostedPort>;

// In SDRAM (`.sdram_bss`, zeroed at boot) to spare internal SRAM. Zeroed bytes are no service (a sender's codec state
// is not known to be valid all-zero), so [`init`] writes one at boot, before anything can reach it.
#[unsafe(link_section = ".sdram_bss")]
static SERVICE: Mutex<RefCell<MaybeUninit<BoardService>>> =
    Mutex::new(RefCell::new(MaybeUninit::uninit()));
static READY: AtomicBool = AtomicBool::new(false);
/// The output timer's interrupts, wrapping.
static TIMER_FIRES: AtomicU32 = AtomicU32::new(0);

/// Writes the service in place: once, at boot, after SDRAM's `.bss` is zeroed and before interrupts are unmasked.
pub(crate) fn init() {
    let hosted: [HostedPort; HOSTED_PORTS] =
        core::array::from_fn(|slot| HostedPort::writer(slot as u8));
    critical_section::with(|cs| {
        SERVICE
            .borrow_ref_mut(cs)
            .write(Service::new(DinPort, ComputerPort, hosted));
    });
    READY.store(true, Ordering::Release);
}

struct Hardware;

impl Outputs for Hardware {
    fn gate_set(&mut self, channel: u8, level: bool) {
        if (channel as usize) < cv_gate::NUM_GATE_CHANNELS {
            cv_gate::gate_set(channel, level);
        }
    }
    fn cv_write(&mut self, channel: u8, value: u16) -> bool {
        cv_gate::try_cv_set_now(channel, value)
    }
}

fn clock() -> Clock {
    Clock {
        frame: crate::audio::device::play_timeline_frame(),
        micros: embassy_time::Instant::now().as_micros(),
    }
}

/// Run `f` on the service with its lock held, then send what is due, arm the output timer for the
/// rest and reserve RSPI0 for the next CV write. Every submit and the timer's interrupt come
/// through here.
pub(crate) fn service<R>(f: impl FnOnce(&mut BoardService) -> R) -> R {
    critical_section::with(|cs| {
        assert!(
            READY.load(Ordering::Acquire),
            "timed output used before init"
        );
        let mut cell = SERVICE.borrow_ref_mut(cs);
        // SAFETY: `init` wrote the service at boot, before anything reached this.
        let s = unsafe { cell.assume_init_mut() };
        let result = f(s);
        let now = clock();
        match s.fire(&CONFIG, now, &mut Hardware) {
            Some(at) => crate::peripherals::signals::output_timer_arm_at(at),
            None => crate::peripherals::signals::output_timer_cancel(),
        }
        // The next CV write reserves RSPI0, so a display frame that wouldn't be done by then waits.
        // The Embassy clock counts µs here (tick-hz-1_000_000), so a µs deadline is its tick.
        deluge_bsp::bus::reserve_rspi0(s.next_cv_write(&CONFIG, now));
        result
    })
}

/// The output timer's interrupt: sends what is due and arms the timer for the rest.
pub(crate) fn timer_fire() {
    TIMER_FIRES.fetch_add(1, Ordering::Relaxed);
    service(|_| ());
}

/// The output timer's interrupts since boot, wrapping.
pub(crate) fn timer_fires() -> u32 {
    TIMER_FIRES.load(Ordering::Relaxed)
}

/// The display's share of the counts: frames that waited for a gap between CV writes, and those of
/// them that went without one.
pub(crate) fn display_stats() -> (u32, u32) {
    deluge_bsp::bus::window_stats()
}
