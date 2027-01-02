module;
/// @file
/// @brief The keyboard view's pads: what its layout and its sidebar columns light, each pad's colour finished by the
/// scene.

export module deluge.ui.views.grid.note_keyboard;
import std;
import deluge.ui.gfx.color;
import deluge.ui.widgets.grid.frame;

export namespace deluge::ui::views::grid {

/// @brief Every pad's colour, the main sixteen columns then the sidebar's two, rows from the bottom.
struct NoteKeyboardPads {
	std::array<std::array<gfx::Color, 8>, 18> colour{};
};

/// @brief Each pad of @p frame lit as @p d says.
void note_keyboard_pads(widgets::grid::GridFrame& frame, const NoteKeyboardPads& d);

} // namespace deluge::ui::views::grid
