//! The `deluge-events` decoder's command line (deluge-sdk's `deluge-events-tool`).

fn main() {
    std::process::exit(deluge_events_tool::cli_main());
}
