export module deluge.ui.widgets.grid.section_pad;
import std.compat;
import deluge.ui.gfx.color;
export import deluge.ui.widgets.grid.frame;

export namespace deluge::ui::widgets::grid {

/// @brief A section's pad: the session's section column, and the grid layout's.
struct SectionPad {
	gfx::Color colour;        ///< the section's own colour
	bool learn_flash = false; ///< MIDI learn's flash is in its on phase (where the view shows learn at all)
	bool learned = false;     ///< a MIDI command is learned to the section's launch
	bool learning = false;    ///< the section is the one being learned
};

/// @brief A section pad's colour: during learn's on phase, the MIDI-command colour if learned, half brightness if
///        being learned; otherwise the section's colour.
[[nodiscard]] gfx::Color section_colour(const SectionPad& p);

/// @brief Paint a section pad at (@p x, @p y).
void section_pad(GridFrame& f, int32_t x, int32_t y, const SectionPad& p);

} // namespace deluge::ui::widgets::grid
