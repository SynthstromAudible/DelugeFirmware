export module deluge.ui.widgets.grid.instance_row;
import std.compat;
import deluge.ui.gfx.color;
export import deluge.ui.widgets.grid.frame;

export namespace deluge::ui::widgets::grid {

/// @brief The main pads' width, the most columns one row paints.
inline constexpr int32_t kInstanceRowColumns = 16;

/// @brief What an instance plays, which picks its body's shades.
enum class InstanceFill : uint8_t {
	Session,         ///< a section's clip: loop starts at `dim(3)`, the rest blurred at `dim(3)`
	ArrangementOnly, ///< an arrangement-only clip: loop starts at `dim(2)`, the rest at `dim(4)`
	Empty,           ///< no clip yet (a preview): every body square at `dim(4)`
};

/// @brief One instance as one arrangement row shows it, already in columns.
struct InstanceSpan {
	int32_t head = 0;    ///< the column its head is in; negative when it starts left of the screen
	int32_t end = 0;     ///< one past the last column it covers, at most `kInstanceRowColumns`
	gfx::Color colour{}; ///< its section's colour; `Color::monochrome(128)` for an arrangement-only or empty instance
	InstanceFill fill = InstanceFill::Session;
	std::bitset<kInstanceRowColumns> loop_starts{}; ///< columns whose left edge is a repeat of its clip's loop
	bool operator==(const InstanceSpan&) const = default;
};

/// @brief The held instance being dragged, drawn over the row where it would land.
struct DraggedSpan {
	int32_t head = 0;
	int32_t end = 0;
	gfx::Color colour{};
	bool on_square = true; ///< it starts exactly on its head's column; otherwise its head blurs
	bool lit = true;       ///< the invalid position's blink phase; always lit where it may land
	bool operator==(const DraggedSpan&) const = default;
};

/// @brief One arrangement row: its instances by position (none overlapping) and the drag over them.
struct InstanceRow {
	std::span<const InstanceSpan> spans;
	std::optional<DraggedSpan> dragged;
};

/// @brief Column @p x of @p span: the head, a loop start or a body square, each its own shade of the instance's
///        colour. Precondition: @p x is in [max(head, 0), end).
[[nodiscard]] gfx::Color instance_cell(const InstanceSpan& span, int32_t x);

/// @brief Row @p y painted in one call: every column, black where no instance is. The dragged span goes over the
///        instances: lit, its head, the square after it keeping the row's colour, the rest in the tail shade; dark,
///        black across its columns.
void instance_row(GridFrame& f, int32_t y, const InstanceRow& d);

} // namespace deluge::ui::widgets::grid
