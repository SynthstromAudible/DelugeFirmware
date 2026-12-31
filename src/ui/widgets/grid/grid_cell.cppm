export module deluge.ui.widgets.grid.grid_cell;
import std.compat;
import deluge.ui.gfx.color;

export namespace deluge::ui::widgets::grid {

/// @brief One clip's pad in the session's grid layout, as its colour rules read it.
struct GridCell {
	int16_t track_hue = 0;            ///< the track's hue (0 is drawn as hue 0: the view assigns hues, not the cell)
	bool active = false;              ///< plays when nothing solos
	bool soloing = false;             ///< solos, or is armed to
	bool armed = false;               ///< armed to launch or stop
	bool arm_flash_on = false;        ///< the arm flash is in its off (black) phase
	bool arming_view = false;         ///< the record-arming view is up
	bool armed_for_recording = false; ///< record-armed
	bool blink_on = false;            ///< the arming view's blink is on
	bool wants_linear_record = false; ///< would begin a linear recording
	bool overdub_clone = false;       ///< an audio clip whose overdubs clone its track (purple, not red)
	bool any_soloing = false;         ///< some clip solos: the rest grey out
	/// MIDI learn's flash is in its on phase.
	bool learn_flash = false;
	bool learning_from_menu = false;  ///< learn came from the song menu: clips learn their launch, not their input
	bool mute_learned = false;        ///< menu learn: a command is learned to this clip's launch
	bool mute_being_learned = false;  ///< menu learn: this clip's launch is being learned
	bool input_learnable = false;     ///< held learn: the track has a MIDI input to learn (not audio)
	bool input_learned = false;       ///< held learn: the track's input is learned
	bool input_being_learned = false; ///< held learn: the track's input is being learned
	std::optional<gfx::Color> pulse;  ///< the selected clip's pulse colour, while it pulses
	bool macros = false;              ///< the macros mode shows a selected macro
	bool macro_target = false;        ///< the selected macro acts on this clip
};

/// @brief A grid cell's colour, in legacy's order: the arming view's red or purple (dull if it cannot record yet),
///        learn's flashes, the arm flash's black, the pulse, white for a macro's target, the track's hue dimmed when
///        stopped, greyed while the arming view is up or another clip solos.
[[nodiscard]] gfx::Color grid_cell_colour(const GridCell& c);

} // namespace deluge::ui::widgets::grid
