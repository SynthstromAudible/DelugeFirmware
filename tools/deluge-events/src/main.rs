//! deluge-events' command line.

use std::io::{self, IsTerminal};

use clap::Parser;
use deluge_events::{Args, run};

fn main() {
    let args = Args::parse();
    let stdout = io::stdout().lock();
    let stderr = io::stderr();
    let status = match args.input.as_deref() {
        Some(p) if p.as_os_str() != "-" => match std::fs::File::open(p) {
            Ok(f) => run(&args, f, stdout, stderr),
            Err(e) => {
                eprintln!("deluge-events: {}: {e}", p.display());
                2
            }
        },
        _ => {
            if io::stdin().is_terminal() {
                eprintln!("deluge-events: reading the stream from standard input");
            }
            run(&args, io::stdin().lock(), stdout, stderr)
        }
    };
    std::process::exit(status);
}
