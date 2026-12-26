//! The rig harness's down-lines: script gestures from the host, one ASCII line each on RTT down
//! channel 0.
//!
//! | Line | Gesture |
//! |---|---|
//! | `B <x> <y> <0\|1>` | button at matrix (x, y), as the app's button events carry it, up or down |
//! | `P <x> <y> <0\|1> [vel]` | pad at grid (x, y) released or pressed; velocity 255 if omitted |
//! | `E <idx> <edges>` | quadrature edges on the app's encoder ordinal `idx`, signed |
//! | `N` | no presses |
//! | `S` | resend the whole panel, then `@R` |
//! | `L <hash> <level>` | set the runtime level of the log channels whose name hashes to `hash` (hex) |

/// The longest line accepted.
pub const MAX_LINE: usize = 64;

/// Button matrix columns and rows (the PIC's button id is `x + y * 9`).
const BUTTON_COLS: u8 = 9;
const BUTTON_ROWS: u8 = 4;
/// Grid columns (main pads and sidebar) and rows.
const PAD_COLS: u8 = 18;
const PAD_ROWS: u8 = 8;
/// Encoders, by the app's ordinal.
const ENCODERS: u8 = 6;
/// The velocity a PIC press carries.
pub const DEFAULT_VELOCITY: u8 = 255;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Command {
    Button { x: u8, y: u8, down: bool },
    Pad { x: u8, y: u8, down: bool, vel: u8 },
    Encoder { idx: u8, edges: i32 },
    NoPresses,
    Resend,
    Level { hash: u32, level: u8 },
}

/// Why a line was refused.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct ParseError;

fn field<T: core::str::FromStr>(f: Option<&str>) -> Result<T, ParseError> {
    f.ok_or(ParseError)?.parse().map_err(|_| ParseError)
}

fn below(v: u8, limit: u8) -> Result<u8, ParseError> {
    if v < limit { Ok(v) } else { Err(ParseError) }
}

fn flag(f: Option<&str>) -> Result<bool, ParseError> {
    match f {
        Some("1") => Ok(true),
        Some("0") => Ok(false),
        _ => Err(ParseError),
    }
}

pub fn parse(line: &str) -> Result<Command, ParseError> {
    let line = line.trim_end_matches(['\r', '\n']);
    if line.len() > MAX_LINE {
        return Err(ParseError);
    }
    let mut f = line.split(' ');
    let cmd = match f.next() {
        Some("B") => Command::Button {
            x: below(field(f.next())?, BUTTON_COLS)?,
            y: below(field(f.next())?, BUTTON_ROWS)?,
            down: flag(f.next())?,
        },
        Some("P") => Command::Pad {
            x: below(field(f.next())?, PAD_COLS)?,
            y: below(field(f.next())?, PAD_ROWS)?,
            down: flag(f.next())?,
            vel: match f.next() {
                Some(v) => v.parse().map_err(|_| ParseError)?,
                None => DEFAULT_VELOCITY,
            },
        },
        Some("E") => Command::Encoder {
            idx: below(field(f.next())?, ENCODERS)?,
            edges: field(f.next())?,
        },
        Some("N") => Command::NoPresses,
        Some("S") => Command::Resend,
        Some("L") => {
            let (hash, level) = deluge_events::channel::parse_level_line(line).ok_or(ParseError)?;
            return Ok(Command::Level { hash, level });
        }
        _ => return Err(ParseError),
    };
    match f.next() {
        None => Ok(cmd),
        Some(_) => Err(ParseError),
    }
}

/// Spends script encoder turns one quadrature edge per tick, as a turned knob delivers them: the
/// app's acceleration reads how far apart the edges come, so a whole turn applied at once would not
/// be the gesture the script describes.
#[derive(Default)]
pub struct EdgePacer {
    pending: [i32; ENCODERS as usize],
}

impl EdgePacer {
    /// Queues `edges` (signed) on encoder `idx`; edges the other way cancel pending ones first.
    pub fn add(&mut self, idx: u8, edges: i32) {
        if let Some(p) = self.pending.get_mut(idx as usize) {
            *p = p.saturating_add(edges);
        }
    }

    /// The edges to apply this tick: at most one per encoder, in its pending direction.
    pub fn tick(&mut self) -> [i32; ENCODERS as usize] {
        let mut out = [0; ENCODERS as usize];
        for (o, p) in out.iter_mut().zip(&mut self.pending) {
            *o = p.signum();
            *p -= *o;
        }
        out
    }
}
