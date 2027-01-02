export module deluge.ui.views.oled.menu_midi;
import std.compat;
import deluge.ui.widgets.core.response;
import deluge.ui.widgets.core.state;
import deluge.ui.widgets.oled.frame;

/// @file
/// @brief The menu's MIDI command page: which device, channel or MPE zone and message a global command is learned to.
///
/// The page's present member (`nodes/midi_command.h`'s `MidiCommandItem::present`) reads the learned binding, looks up
/// every word and works out the displayed channel; the view lays the rows out where `Command::drawPixelsForOled`
/// (`origin/main:src/deluge/gui/menu_item/midi/command.cpp`) does and formats only the numbers.

export namespace deluge::ui::views::oled {

/// @brief What the MIDI command page shows.
struct MenuMidiCommand {
	std::string_view title;
	/// False: the command is unlearned, and the page shows @ref unassigned alone.
	bool assigned = false;
	std::string_view unassigned;
	/// Row 0: the device's name, side-scrolled when it overflows.
	std::string_view device;
	/// Row 1: the channel word (CHANNEL, or an MPE zone's name) and, for a plain channel, its 1-based number.
	std::string_view channel;
	std::optional<int32_t> channel_number;
	/// Row 2: the message kind ("Note", "CC", "PC") and its note, CC or program number.
	std::string_view kind;
	int32_t number = 0;
};

/// @brief `Command::drawPixelsForOled`: the title, then the unassigned row or the three rows; a select press is
///        `entered`.
/// @param scroll The device row's side-scroll state.
widgets::core::Response menu_midi_command(widgets::oled::OledFrame& f, const MenuMidiCommand& m,
                                          widgets::core::ScrollText& scroll);

} // namespace deluge::ui::views::oled
