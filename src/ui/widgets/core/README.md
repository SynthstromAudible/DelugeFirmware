# deluge_ui_widgets_core

The toolkit's shared core: the input snapshot, the frame context and its claims, the LED frame, style, metrics, the
POD widget state and the repaint gate. Each header is its own module, imported as `deluge.ui.widgets.core.<header>`.

Rules (`scripts/layers.toml`, library `ui-widgets-core`):
- Import only `deluge.ui.gfx.oled.*` (types only) and the standard library.
- No mutable globals and no heap.

The catalogue, the input-consumption contract and how to add a widget are in `../README.md`.
