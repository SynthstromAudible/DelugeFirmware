export module deluge.ui.views.oled.menu_output_source;
import std;
import deluge.ui.widgets.core.response;
import deluge.ui.widgets.oled.frame;

/// @file
/// @brief The audio track's record-source page: the track it records from, as its type over its name, or the empty
/// line.
///        `SpecificSourceOutputSelector::drawPixelsForOled`
///        (`origin/main:src/deluge/gui/menu_item/audio_clip/specific_output_source_selector.h`); the present member
///        (`nodes/output_items.h`'s `SpecificOutputItem::present`) picks the track and reads its words.

export namespace deluge::ui::views::oled {

/// @brief What the record-source page shows.
struct MenuOutputSource {
	std::string_view title;
	/// False: the cursor names no track the audio track can record from, and the page shows @ref empty alone.
	bool has_track = false;
	std::string_view empty;
	std::string_view type; ///< the track's kind, in the row face
	std::string_view name; ///< the track's name, in the title face
};

/// @brief The title, then the type and name rows (or the empty line) at legacy's own offsets; a select press is
///        `entered`.
widgets::core::Response menu_output_source(widgets::oled::OledFrame& f, const MenuOutputSource& m);

} // namespace deluge::ui::views::oled
