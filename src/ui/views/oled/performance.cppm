export module deluge.ui.views.oled.performance;
import std.compat;
import deluge.ui.widgets.oled.frame;

/// @file
/// @brief The performance view's OLED: the view display, the editing modes' display, and an FX column's (its param and
///        value, or in param editing its name alone). The scene's present step picks which and supplies every word.

export namespace deluge::ui::views::oled {

/// @brief What the performance view's OLED shows.
struct PerformanceDisplay {
	enum class Kind : uint8_t {
		View,    ///< the view's name, one row down
		Editing, ///< the view's name, the editing mode, "editor": three rows
		Fx,      ///< a column's param name, and its value two rows below
		FxName,  ///< a column's param name alone, one row down (param editing)
	};
	Kind kind = Kind::View;
	std::string_view title;  ///< View, Editing
	std::string_view mode;   ///< Editing: "VALUE" or "PARAM"
	std::string_view editor; ///< Editing
	std::string_view name;   ///< Fx, FxName
	std::string_view value;  ///< Fx
};

/// @brief Draw @p d: each row centred in the row face, from legacy's first row (three rows below the top on the 48-row
///        panel, twelve on the 64-row one) at twelve-row steps.
void performance_display(widgets::oled::OledFrame& f, const PerformanceDisplay& d);

} // namespace deluge::ui::views::oled
