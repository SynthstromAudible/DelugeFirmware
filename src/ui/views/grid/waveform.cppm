export module deluge.ui.views.grid.waveform;
import std.compat;
import deluge.ui.gfx.color;
import deluge.ui.widgets.grid.frame;
import deluge.ui.widgets.grid.waveform;

/// @file
/// @brief A sample's full-height waveform on the main pads, one bar per column.

export namespace deluge::ui::views::grid {

/// @brief `waveform_full(f, cols, brightness, colour)` over @p f's main columns: its first `cols.size()` columns, so a
///        root frame keeps its sidebar and a region of the main pads is painted whole.
/// @param f          The frame: the root frame, or a region over the main pads.
/// @param cols       One peak per main column; an invalid one paints its column black.
/// @param brightness `kWaveformBarBrightnessMono` with no @p colour, `kWaveformBarBrightnessColoured` with one
///                   (`waveform_full`'s precondition).
/// @param colour     The bars' colour, or none for monochrome bars.
void waveform(widgets::grid::GridFrame& f, std::span<const widgets::grid::PeakCol> cols, int32_t brightness,
              std::optional<gfx::Color> colour);

} // namespace deluge::ui::views::grid
