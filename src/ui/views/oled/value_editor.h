#pragma once

/// @file
/// @brief The automation view's screens: the overview's line, the kit's "select a row" popup, and the param and note
///        editors' three lines.
///
/// Ports main's `renderAutomationOverviewDisplayOLED` (`origin/main:src/deluge/gui/views/automation_view.cpp`),
/// `origin/main:src/deluge/gui/views/automation/editor_layout/mod_controllable.cpp`'s
/// `renderAutomationEditorDisplayOLED` and `origin/main:src/deluge/gui/views/automation/editor_layout/note.cpp`'s
/// `renderNoteEditorDisplayOLED` with `displayParameterValueOLED`
/// (`origin/main:src/deluge/gui/views/automation_view.cpp` and its `automation/editor_layout/`).

#include "ui/widgets/oled/frame.h"

#include <cstdint>
#include <string_view>
#include <variant>

namespace deluge::ui::views::oled {

/// @brief The editors' value line: one value, or a range's two ends.
struct ValueLine {
	std::string_view left;  ///< the value ("50"), or the range's left end ("L: 12")
	std::string_view right; ///< the range's right end ("R: 40"); empty for one value
};

/// @brief What the automation view's screen shows.
struct ValueEditor {
	/// @brief The overview: its line centred, 15 rows into the 48-row panel's visible area or 24 into the 64-row one.
	struct Overview {
		std::string_view text; ///< "Automation Overview"
	};
	/// @brief A kit with no row selected and affect-entire off: a permanent-looking popup.
	struct SelectRow {
		std::string_view text; ///< "Select row / affect-entire"
	};
	/// @brief The param editor's three lines.
	struct Param {
		std::string_view name;   ///< the param's name or a cable's path, shrunk to fit
		std::string_view status; ///< "(Automated)" or "(Not Automated)"
		ValueLine value;
	};
	/// @brief The note editor's three lines.
	struct Note {
		std::string_view param; ///< "Velocity", shrunk to fit
		std::string_view note;  ///< the row's note or drum name
		ValueLine value;
	};

	std::variant<Overview, SelectRow, Param, Note> screen;
};

/// @brief The first of the editors' three lines: 3 rows into the 48-row panel's visible area, 12 into the 64-row one;
///        the next two 12 rows apart.
inline constexpr int32_t kValueEditorFirstY48 = 3;
inline constexpr int32_t kValueEditorFirstY64 = 12;
inline constexpr int32_t kValueEditorLinePitch = 12;
/// @brief The overview's line.
inline constexpr int32_t kValueEditorOverviewY48 = 15;
inline constexpr int32_t kValueEditorOverviewY64 = 24;

/// @brief Draw @p d's screen in Apple7.
///
/// | screen | drawn |
/// |---|---|
/// | `Overview` | `text` centred on the overview's line |
/// | `SelectRow` | `popup_text(text, PopupStyle::Permanent)` |
/// | `Param` | `name` centred and shrunk to fit; `status` centred; the value line |
/// | `Note` | `param` centred and shrunk to fit; `note` centred; the value line |
///
/// The value line is `left` centred for one value; for a range, `left` from the left edge and `right` ending at the
/// right edge.
/// @param f The whole panel's frame.
/// @param d What to show.
void value_editor(widgets::oled::OledFrame& f, const ValueEditor& d);

} // namespace deluge::ui::views::oled
