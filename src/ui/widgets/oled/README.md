# deluge_ui_widgets_oled

`OledFrame` and the OLED widgets, in namespace `deluge::ui::widgets::oled`. Each header is its own module, imported
as `deluge.ui.widgets.oled.<header>`.

Rules (`scripts/layers.toml`, library `ui-widgets-oled`):
- Import only `deluge.ui.widgets.core.*`, `deluge.ui.gfx.oled.*`, `deluge.base.text.*` and the standard library.
- Never the grid widgets (`ui-oled-no-grid`).

The catalogue, the input-consumption contract, the legacy quirks kept on purpose and how to add a widget are in
`../README.md`.
