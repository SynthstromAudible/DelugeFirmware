export module deluge.ui.views.oled.engine_turns;
import std.compat;
import deluge.ui.widgets.oled.cycles;
import deluge.ui.widgets.oled.fields;
import deluge.ui.widgets.oled.frame;
import deluge.ui.widgets.oled.marks;
import deluge.ui.widgets.oled.objects;

/// @file
/// @brief The while-turned screens: what a turned engine parameter does, drawn under the gold-knob strip
///        (`notification`'s "name: value", as a mod encoder's popup draws it) rather than under a title. Each is a
///        composition of widgets from plain data an engine's drawing function made; no view computes a sample.

export namespace deluge::ui::views::oled {

/// @brief A cycle over its reference: a warp's depth, an oscillator's shape.
struct TurnedCycle {
	std::string_view name;
	std::string_view value;
	std::span<const float> live;
	std::span<const float> reference;
};
void turned_cycle(widgets::oled::OledFrame& f, const TurnedCycle& d);

/// @brief A table with its read: a position, an angle.
struct TurnedTable {
	std::string_view name;
	std::string_view value;
	widgets::oled::TableFrames table;
	std::span<const widgets::oled::ReadPoint> read;
};
void turned_table(widgets::oled::OledFrame& f, const TurnedTable& d);

/// @brief An object at its shape: a modal resonator's STRUCTURE, PHYSICAL's shape.
struct TurnedObject {
	std::string_view name;
	std::string_view value;
	widgets::oled::ObjectPose pose;
};
void turned_object(widgets::oled::OledFrame& f, const TurnedObject& d);

/// @brief A resonator's modes: brightness, damping, anything that moves their levels or ratios.
struct TurnedModes {
	std::string_view name;
	std::string_view value;
	std::span<const widgets::oled::ModeLine> modes;
};
void turned_modes(widgets::oled::OledFrame& f, const TurnedModes& d);

/// @brief A decay: the amplitude falling, its −60 dB point dotted.
struct TurnedDecay {
	std::string_view name;
	std::string_view value;
	float sixty_db; ///< 0..1 across (clamped): where the decay reaches −60 dB.
};
void turned_decay(widgets::oled::OledFrame& f, const TurnedDecay& d);

/// @brief A signed amount: a bar from the centre, left for negative.
struct TurnedSignedDepth {
	std::string_view name;
	std::string_view value;
	float depth; ///< −1..1 (clamped).
};
void turned_signed_depth(widgets::oled::OledFrame& f, const TurnedSignedDepth& d);

/// @brief A string with its ends: where it is struck, heard, bowed.
struct TurnedString {
	std::string_view name;
	std::string_view value;
	std::span<const float> displacement;
	widgets::oled::StringEnds ends;
};
void turned_string(widgets::oled::OledFrame& f, const TurnedString& d);

} // namespace deluge::ui::views::oled
