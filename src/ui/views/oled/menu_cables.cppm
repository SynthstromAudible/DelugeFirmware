export module deluge.ui.views.oled.menu_cables;
import std.compat;
import deluge.ui.widgets.core.response;
import deluge.ui.widgets.core.state;
import deluge.ui.widgets.oled.frame;
import deluge.ui.widgets.oled.routing;
import deluge.ui.widgets.oled.values;

/// @file
/// @brief The menu's patch-cable screens beyond its lists: the cable strength page.
///
/// Every word arrives finished (the cable items' present members name the stages and the polarity); a view formats
/// nothing and reads no turn: the strength's turn and cursor are applied by the item before it presents.

export namespace deluge::ui::views::oled {

/// @brief What the cable strength page shows.
struct MenuCableStrength {
	/// The diagram's stages, left to right: the cable's source, an outer cable's source when this cable modulates
	/// another's depth, then the destination param.
	std::array<std::string_view, widgets::oled::kMaxRoutingStages> stages{};
	uint8_t stage_count = 0;
	/// The source has a polarity to switch: the BI/UNI switch, @ref unipolar selecting UNI.
	bool polarised = false;
	bool unipolar = false;
	/// A source with no polarity: its one polarity's word, drawn full width and uninverted.
	std::string_view only_polarity;
	/// The strength in hundredths, after this tick's turn, and the cursor's place.
	int32_t value = 0;
	int8_t edit_pos = 0;
	/// What this tick moved, for the cursor's blink.
	widgets::oled::DecimalTick tick{};
};

/// @brief `PatchCableStrength::renderOLED` (`origin/main:src/deluge/gui/menu_item/patch_cable_strength.cpp`): the
///        routing diagram, the polarity switch below the number, and the number right of the diagram. No title:
///        legacy draws none on this page.
/// @param blink The number's cursor blink: the scene's.
/// @return `entered` on a select press; `focused` set.
widgets::core::Response menu_cable_strength(widgets::oled::OledFrame& f, const MenuCableStrength& m,
                                            widgets::core::Blink& blink);

} // namespace deluge::ui::views::oled
