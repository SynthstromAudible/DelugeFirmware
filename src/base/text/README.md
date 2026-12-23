# deluge_base_text

Text the firmware reads and writes, NUL-terminated into the caller's buffer:
- `deluge.base.text.number_format`: integers, scaled decimals and slot names, written without a divide, and fixed
  decimals on `std::to_chars`, for saves, names and the screens;
- `deluge.base.text.hex`: fixed-width hexadecimal fields and their parse;
- `deluge.base.text.ascii`: case folding, caseless equality and prefixes, digit runs;
- `deluge.base.text.utf8`: strict UTF-8 validation.

Rules:
- Imports the contract and the standard library only (`scripts/layers.toml`, row `base-text`); every library may
  import it, the widget toolkit and the OLED views included.
- Namespace `deluge::base::text`, spelled out at each use. The device image places that namespace in SDRAM by name
  (`scripts/layers.toml`'s placement table); `format_int`, which the audio tier's recorders call, is defined in
  `deluge::base::digits` so it stays in SRAM, and `deluge::base::text` re-exports it.
- No allocation but `int_text`'s `std::string`. A buffer without room is a precondition, never a truncation.
- No `std::format`: its argument scanner links float formatting and the locale into the device image.
