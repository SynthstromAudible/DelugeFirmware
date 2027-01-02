export module deluge.ui.views.grid.row_composite;
import std.compat;
import deluge.ui.gfx.color;
import deluge.ui.widgets.grid.rows;

/// @file
/// @brief A clip's note rows composited into one pad row: how the session's rows and the clip screen's rows just off
///        its edges show a whole clip on one row.

export namespace deluge::ui::views::grid {

/// The main pads' columns a composite covers.
inline constexpr size_t kCompositeColumns = 16;

/// @brief Note rows laid into one pad row, one after another: each row paints only the columns its notes decide, so a
///        later row shows over an earlier one where both have a note and leaves the rest as it was; then the clip's
///        undefined columns grey. A column a row or the grey painted is occupied.
class RowComposite {
public:
	/// @brief Lay @p row over the columns its notes decide (`widgets::grid::clip_row_cells`); its
	///        `overwrite_existing` plays no part.
	void add(const widgets::grid::ClipRowData& row);
	/// @brief Grey each column @p columns marks: the clip's end and the triplet squares that hold no time.
	void grey(std::bitset<kCompositeColumns> columns);
	/// @brief Each column's colour, black where nothing painted it.
	[[nodiscard]] constexpr const std::array<gfx::Color, kCompositeColumns>& pads() const { return pads_; }
	/// @brief Each column's occupancy, as a transition's occupancy store holds it: 64 where painted, else 0.
	[[nodiscard]] std::array<uint8_t, kCompositeColumns> occupancy() const;

	/// The occupancy a painted column has.
	static constexpr uint8_t kOccupied = 64;

private:
	std::array<gfx::Color, kCompositeColumns> pads_{};
	std::bitset<kCompositeColumns> painted_;
};

} // namespace deluge::ui::views::grid
