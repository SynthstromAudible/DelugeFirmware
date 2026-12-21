# deluge_base_text

Text the firmware writes: `deluge.base.text.number_format` — integers, fixed decimals and slot names on
`std::to_chars`, NUL-terminated into the caller's buffer, for saves, names, the debug log and the screens. The string
family's pure-text pieces join it as they are rewritten.

Rules:
- Imports the contract and the standard library only (`scripts/layers.toml`, row `base-text`); every library may
  import it, the widget toolkit and the OLED views included.
- Namespace `deluge::base::text`, spelled out at each use.
- No allocation but `int_text`'s `std::string`. A buffer without room is a precondition, never a truncation.
- No `std::format`: its argument scanner links float formatting and the locale into the device image.
