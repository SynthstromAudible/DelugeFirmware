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
