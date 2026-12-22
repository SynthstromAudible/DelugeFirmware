//! dlog's site macros. Each call site gets a record — kind, level, channel, format, its arguments' type codes, file
//! and line — and its frame carries the record's id and the arguments' bytes. On the device the record is written into
//! `.deluge.sites` by the site's `asm!` (the id is its offset there, as C++'s `deluge.base.site`); on a host it is a
//! static, filled on first use, whose address is the id.

mod format;
mod site;

use proc_macro::TokenStream;
use syn::parse_macro_input;

use site::{Record, SiteArgs, log_site};

/// `DELUGE_EVENTS_KIND_LOG`.
const KIND_LOG: u8 = 1;

macro_rules! log_macro {
    ($name:ident, $level:literal, $level_name:literal) => {
        #[doc = concat!("A log site at ", $level_name, ": `", stringify!($name), "!(\"channel\", \"format {}\", args…)`.")]
        #[proc_macro]
        pub fn $name(input: TokenStream) -> TokenStream {
            let input = parse_macro_input!(input as SiteArgs);
            let record = Record {
                kind: KIND_LOG,
                level: $level,
                level_name: $level_name,
            };
            log_site(&record, input)
                .unwrap_or_else(syn::Error::into_compile_error)
                .into()
        }
    };
}

log_macro!(trace, 0, "Trace");
log_macro!(debug, 1, "Debug");
log_macro!(info, 2, "Info");
log_macro!(warn, 3, "Warn");
log_macro!(error, 4, "Error");
