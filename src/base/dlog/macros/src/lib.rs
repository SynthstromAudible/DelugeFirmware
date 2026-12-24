//! dlog's site macros. Each call site gets a record — kind, level, channel, format, its arguments' type codes, file
//! and line — and its frame carries the record's id and the arguments' bytes. On the device the record is written into
//! `.deluge.sites` by the site's `asm!` (the id is its offset there, as C++'s `deluge.base.site`); on a host it is a
//! static, filled on first use, whose address is the id.

mod format;
mod site;

use proc_macro::TokenStream;
use syn::parse_macro_input;

use site::{
    Record, SampleArgs, SiteArgs, count_site, log_site, span_closure, span_site_value, stat_site,
};

/// `DELUGE_EVENTS_KIND_*`.
const KIND_LOG: u8 = 1;
const KIND_SPAN: u8 = 3;
const KIND_COUNTER: u8 = 4;
const KIND_STAT: u8 = 5;

fn expand(result: syn::Result<proc_macro2::TokenStream>) -> TokenStream {
    result.unwrap_or_else(syn::Error::into_compile_error).into()
}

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
            expand(log_site(&record, input))
        }
    };
}

log_macro!(trace, 0, "Trace");
log_macro!(debug, 1, "Debug");
log_macro!(info, 2, "Info");
log_macro!(warn, 3, "Warn");
log_macro!(error, 4, "Error");

/// A span at trace around a closure, returning its value: `span!("channel", "format {}", args…, || body)`. A span
/// never crosses an await: for a future, `.instrument(span_site!(…))`.
#[proc_macro]
pub fn span(input: TokenStream) -> TokenStream {
    expand(span_closure(
        KIND_SPAN,
        parse_macro_input!(input as SiteArgs),
    ))
}

/// A span site for an instrumented future, its name fixed: `span_site!("channel", "name")` gives a `dlog::SpanSite`.
#[proc_macro]
pub fn span_site(input: TokenStream) -> TokenStream {
    expand(span_site_value(
        KIND_SPAN,
        parse_macro_input!(input as SiteArgs),
    ))
}

/// One sample of a counter track at trace: `count!("channel", "name", value)`.
#[proc_macro]
pub fn count(input: TokenStream) -> TokenStream {
    expand(count_site(
        KIND_COUNTER,
        parse_macro_input!(input as SampleArgs),
    ))
}

/// Adds a u32 sample to a stat, reported at trace: `stat!("channel", "name", sample)`.
#[proc_macro]
pub fn stat(input: TokenStream) -> TokenStream {
    expand(stat_site(
        KIND_STAT,
        parse_macro_input!(input as SampleArgs),
    ))
}
