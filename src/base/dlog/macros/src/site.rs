//! A call site's expansion: its record (asm into `.deluge.sites` on the device, a once-initialised static on a host),
//! the level gate, and the frame body its arguments fill.

use proc_macro2::{Span, TokenStream};
use quote::{format_ident, quote};
use syn::parse::{Parse, ParseStream};
use syn::punctuated::Punctuated;
use syn::{Expr, Ident, LitStr, Token};

use crate::format::{asm_ascii, placeholders};

/// The most arguments one site takes: the host record's code buffer.
pub const MAX_ARGS: usize = 16;

/// `"channel", "format", args…`.
pub struct SiteArgs {
    pub channel: LitStr,
    pub format: LitStr,
    pub args: Vec<Expr>,
}

impl Parse for SiteArgs {
    fn parse(input: ParseStream) -> syn::Result<Self> {
        let channel: LitStr = input.parse()?;
        input.parse::<Token![,]>()?;
        let format: LitStr = input.parse()?;
        let mut args = Vec::new();
        if input.parse::<Option<Token![,]>>()?.is_some() {
            args = Punctuated::<Expr, Token![,]>::parse_terminated(input)?
                .into_iter()
                .collect();
        }
        Ok(Self {
            channel,
            format,
            args,
        })
    }
}

/// What a site's record holds besides its arguments' types.
pub struct Record {
    pub kind: u8,
    pub level: u8,
    pub level_name: &'static str,
}

/// The channel's static: `crate::dlog_channels::<name>`, which `dlog::channel!` declares.
pub fn channel_path(channel: &LitStr) -> syn::Result<TokenStream> {
    let name = channel.value();
    let ident_ok = name
        .chars()
        .next()
        .is_some_and(|c| c.is_ascii_alphabetic() || c == '_')
        && name.chars().all(|c| c.is_ascii_alphanumeric() || c == '_')
        && name.len() <= 32;
    if !ident_ok {
        return Err(syn::Error::new(
            channel.span(),
            "a channel's name is an identifier of at most 32 characters",
        ));
    }
    let ident = Ident::new(&name, channel.span());
    Ok(quote!(crate::dlog_channels::#ident))
}

/// The site's call location: its file as the compiler shows it (after any path remapping) and its line.
fn location() -> (String, u32) {
    let span = proc_macro::Span::call_site();
    (span.file(), span.line() as u32)
}

/// The expression yielding the site's id (u64) for argument references @p refs (`&A0`, …).
pub fn id_expr(record: &Record, channel: &str, format: &str, refs: &[Ident]) -> TokenStream {
    let (file, line) = location();
    let kind = record.kind;
    let level = record.level;
    let n = refs.len();
    let generics: Vec<Ident> = (0..n).map(|i| format_ident!("A{i}")).collect();
    let code_names: Vec<Ident> = (0..n).map(|i| format_ident!("c{i}")).collect();

    // The device record, field for field as DelugeEventsDeviceSite and its tail.
    let mut asm: Vec<String> = vec![
        "2:".into(),
        ".pushsection .deluge.sites,\"\",%progbits".into(),
        ".balign 4".into(),
        "3:".into(),
        ".long 2b".into(),
        format!(".byte {kind}, {level}, {n}, {}", channel.len()),
        format!(".short {}, 1", format.len()),
    ];
    if n > 0 {
        let codes: Vec<String> = code_names.iter().map(|c| format!("{{{c}}}")).collect();
        asm.push(format!(".byte {}", codes.join(", ")));
    }
    asm.extend([
        format!(".ascii \"{}\"", asm_ascii(channel)),
        format!(".ascii \"{}\"", asm_ascii(format)),
        ".balign 2".into(),
        format!(".short {}", file.len()),
        format!(".ascii \"{}\"", asm_ascii(&file)),
        ".balign 4".into(),
        format!(".long {line}"),
        ".popsection".into(),
        "movw {id}, :lower16:3b".into(),
    ]);
    let asm_lines = asm.iter().map(|l| LitStr::new(l, Span::call_site()));

    quote! {{
        #[cfg(target_os = "none")]
        let id: u64 = {
            #[inline(always)]
            fn site<#(#generics: ::dlog::Arg + ?Sized),*>(#(_: &#generics),*) -> u32 {
                let id: u32;
                // SAFETY: the asm writes the site's record into a non-allocated section and loads its offset.
                unsafe {
                    ::core::arch::asm!(
                        #(#asm_lines),*,
                        #(#code_names = const <#generics as ::dlog::Arg>::CODE,)*
                        id = out(reg) id,
                        options(nomem, nostack, preserves_flags, pure),
                    );
                }
                id
            }
            u64::from(site(#(#refs),*))
        };
        #[cfg(not(target_os = "none"))]
        let id: u64 = {
            static SITE: ::dlog::__private::OnceSite = ::dlog::__private::OnceSite::new();
            fn codes<#(#generics: ::dlog::Arg + ?Sized),*>(#(_: &#generics),*) -> [u8; #n] {
                [#(<#generics as ::dlog::Arg>::CODE),*]
            }
            SITE.id(
                ::dlog::__private::SiteText {
                    kind: #kind,
                    level: #level,
                    channel: #channel,
                    format: #format,
                    file: #file,
                    line: #line,
                },
                &codes(#(#refs),*),
            )
        };
        id
    }}
}

/// A log site: gated by the floor and the channel, then its frame.
pub fn log_site(record: &Record, input: SiteArgs) -> syn::Result<TokenStream> {
    let channel = channel_path(&input.channel)?;
    let format = input.format.value();
    let wanted = placeholders(&format).map_err(|e| syn::Error::new(input.format.span(), e))?;
    if wanted != input.args.len() {
        return Err(syn::Error::new(
            input.format.span(),
            format!(
                "the format has {wanted} placeholders and the site {} arguments",
                input.args.len()
            ),
        ));
    }
    if input.args.len() > MAX_ARGS {
        return Err(syn::Error::new(
            input.format.span(),
            format!("at most {MAX_ARGS} arguments"),
        ));
    }
    let refs: Vec<Ident> = (0..input.args.len())
        .map(|i| format_ident!("__dlog_a{i}"))
        .collect();
    let args = &input.args;
    let id = id_expr(record, &input.channel.value(), &format, &refs);
    let level = Ident::new(record.level_name, Span::call_site());
    Ok(quote! {{
        const LEVEL: ::dlog::Level = ::dlog::Level::#level;
        if ::dlog::FLOOR as u8 <= LEVEL as u8 && #channel.admits(LEVEL) {
            #(let #refs = &(#args);)*
            let mut body = ::dlog::Body::new(#id);
            #(::dlog::Arg::put(#refs, &mut body);)*
            if let Some(frame) = body.frame() {
                ::dlog::emit(frame);
            }
        }
    }})
}

/// `"channel", "name", value`: a counter's or a stat's site.
pub struct SampleArgs {
    pub channel: LitStr,
    pub name: LitStr,
    pub value: Expr,
}

impl Parse for SampleArgs {
    fn parse(input: ParseStream) -> syn::Result<Self> {
        let channel: LitStr = input.parse()?;
        input.parse::<Token![,]>()?;
        let name: LitStr = input.parse()?;
        input.parse::<Token![,]>()?;
        let value: Expr = input.parse()?;
        input.parse::<Option<Token![,]>>()?;
        if !input.is_empty() {
            return Err(input.error("one value: the sample"));
        }
        Ok(Self {
            channel,
            name,
            value,
        })
    }
}

const TRACE: Record = Record {
    kind: 0,
    level: 0,
    level_name: "Trace",
};

/// A counter's or a stat's name: no placeholders.
fn sample_name(name: &LitStr, what: &str) -> syn::Result<String> {
    let text = name.value();
    match placeholders(&text) {
        Ok(0) => Ok(text),
        Ok(_) => Err(syn::Error::new(
            name.span(),
            format!("a {what}'s name has no placeholders: its one value is the sample"),
        )),
        Err(e) => Err(syn::Error::new(name.span(), e)),
    }
}

/// A span around a closure: `"channel", "format", args…, || body`.
pub fn span_closure(kind: u8, input: SiteArgs) -> syn::Result<TokenStream> {
    let mut args = input.args;
    let body = match args.pop() {
        Some(Expr::Closure(closure)) if closure.asyncness.is_none() => closure,
        Some(other) => {
            return Err(syn::Error::new_spanned(
                other,
                "a span's last argument is the closure it brackets (`|| …`): a span never crosses an await; \
                 instrument a future with `.instrument(dlog::span_site!(…))`",
            ));
        }
        None => {
            return Err(syn::Error::new(
                input.format.span(),
                "a span's last argument is the closure it brackets",
            ));
        }
    };
    let channel = channel_path(&input.channel)?;
    let format = input.format.value();
    let wanted = placeholders(&format).map_err(|e| syn::Error::new(input.format.span(), e))?;
    if wanted != args.len() || args.len() > MAX_ARGS {
        return Err(syn::Error::new(
            input.format.span(),
            format!(
                "the format has {wanted} placeholders and the span {} arguments (at most {MAX_ARGS})",
                args.len()
            ),
        ));
    }
    let refs: Vec<Ident> = (0..args.len())
        .map(|i| format_ident!("__dlog_a{i}"))
        .collect();
    let id = id_expr(
        &Record { kind, ..TRACE },
        &input.channel.value(),
        &format,
        &refs,
    );
    Ok(quote! {{
        let body = #body;
        if ::dlog::FLOOR as u8 <= ::dlog::Level::Trace as u8 && #channel.admits(::dlog::Level::Trace) {
            #(let #refs = &(#args);)*
            let id: u64 = #id;
            let mut begin = ::dlog::Body::new(id);
            #(::dlog::Arg::put(#refs, &mut begin);)*
            let open = match begin.frame() {
                Some(frame) => {
                    ::dlog::emit_span(frame, false);
                    true
                }
                None => false,
            };
            let out = body();
            if open {
                ::dlog::__private::span_end(id);
            }
            out
        } else {
            body()
        }
    }})
}

/// A span site with no arguments, for an instrumented future: `"channel", "name"`.
pub fn span_site_value(kind: u8, input: SiteArgs) -> syn::Result<TokenStream> {
    if !input.args.is_empty() {
        return Err(syn::Error::new(
            input.format.span(),
            "an instrumented future's span has a fixed name: no arguments",
        ));
    }
    let channel = channel_path(&input.channel)?;
    let name = sample_name(&input.format, "future's span")?;
    let id = id_expr(
        &Record { kind, ..TRACE },
        &input.channel.value(),
        &name,
        &[],
    );
    Ok(quote! {
        if ::dlog::FLOOR as u8 <= ::dlog::Level::Trace as u8 {
            ::dlog::SpanSite::new(#id, &#channel)
        } else {
            ::dlog::SpanSite::off()
        }
    })
}

/// One counter sample.
pub fn count_site(kind: u8, input: SampleArgs) -> syn::Result<TokenStream> {
    let channel = channel_path(&input.channel)?;
    let name = sample_name(&input.name, "counter")?;
    let value = &input.value;
    let refs = [format_ident!("__dlog_a0")];
    let id = id_expr(
        &Record { kind, ..TRACE },
        &input.channel.value(),
        &name,
        &refs,
    );
    Ok(quote! {{
        if ::dlog::FLOOR as u8 <= ::dlog::Level::Trace as u8 && #channel.admits(::dlog::Level::Trace) {
            let __dlog_a0 = &(#value);
            let mut body = ::dlog::Body::new(#id);
            ::dlog::Arg::put(__dlog_a0, &mut body);
            if let Some(frame) = body.frame() {
                ::dlog::emit(frame);
            }
        }
    }})
}

/// One stat sample: its record's frames carry count, min, max (u32) and sum (u64).
pub fn stat_site(kind: u8, input: SampleArgs) -> syn::Result<TokenStream> {
    let channel = channel_path(&input.channel)?;
    let name = sample_name(&input.name, "stat")?;
    let value = &input.value;
    let refs: Vec<Ident> = (0..4).map(|i| format_ident!("__dlog_f{i}")).collect();
    let id = id_expr(
        &Record { kind, ..TRACE },
        &input.channel.value(),
        &name,
        &refs,
    );
    Ok(quote! {{
        // Never called: keeps what the sample reads used below the floor, where the site is nothing.
        let _ = || #value;
        ::dlog::__if_trace! {
            let sample: u32 = #value;
            let (__dlog_f0, __dlog_f1, __dlog_f2, __dlog_f3) = (&0u32, &0u32, &0u32, &0u64);
            let id: u64 = #id;
            #[cfg(target_os = "none")]
            {
                #[used]
                #[unsafe(link_section = ".deluge.stats")]
                static STAT: ::dlog::StatRecord = ::dlog::StatRecord::new(&#channel.level);
                STAT.add(id as usize, sample);
            }
            #[cfg(not(target_os = "none"))]
            {
                static STAT: ::dlog::__private::HostStat = ::dlog::__private::HostStat::new(&#channel);
                STAT.add(id as usize, sample);
            }
        }
    }})
}
