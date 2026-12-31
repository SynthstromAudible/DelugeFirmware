# deluge_ui_widgets_grid

`GridFrame` and the pad components, in namespace `deluge::ui::widgets::grid`. Each header is its own module, imported
as `deluge.ui.widgets.grid.<header>`.

Rules (`scripts/layers.toml`, library `ui-widgets-grid`):
- Import only `deluge.ui.widgets.core.*`, the gfx grid, colour and palette modules, and the standard library.
- Never the OLED widgets (`ui-grid-no-oled`).

The catalogue, the input-consumption contract and how to add a component are in `../README.md`.
