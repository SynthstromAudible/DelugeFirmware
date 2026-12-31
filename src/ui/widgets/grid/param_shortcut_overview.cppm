module;
/// @file
/// @brief The automation overview's shortcut pads: whether each pad's param is absent, present or automated, and a
///        MIDI clip's CCs in their green-to-red gradient.
///
/// Ports the pixel half of main's `renderAutomationOverview`
/// (`origin/main:src/deluge/gui/views/automation_view.cpp`). Which param a pad names, and whether it is present or
/// automated, is the scene's: this draws the marks it is given.

export module deluge.ui.widgets.grid.param_shortcut_overview;
import std.compat;
import deluge.ui.gfx.color;
import deluge.ui.gfx.palette;
export import deluge.ui.widgets.grid.frame;

export namespace deluge::ui::widgets::grid {

/// @brief The overview's columns and rows: the main pads.
inline constexpr size_t kOverviewColumns = 16;
inline constexpr size_t kOverviewRows = 8;

/// @brief What the overview shows on one shortcut pad.
enum class ShortcutMark : uint8_t {
	Absent,    ///< the pad names no param of the owner: black
	Present,   ///< the owner has the pad's param, unautomated: grey, or a CC's gradient
	Automated, ///< the owner's lane for the pad's param holds automation
};

/// @brief An automated param's pad.
inline constexpr gfx::Color kAutomatedMark{.r = 130, .g = 120, .b = 130};

/// @brief The CCs the gradient covers: the real CC numbers, 0 to 119 (`kNumRealCCNumbers`).
inline constexpr size_t kGradientCcs = 120;

namespace detail {

/// @brief The gradient `{2 + o, 53 - o, 2}` with `o` the CC's share of 51 over the 119 steps from CC 0 to CC 119,
///        rounded down: `o` rises by one each time the running sum of 51 per CC passes another 119, so the table is
///        built with no division.
constexpr std::array<gfx::Color, kGradientCcs> cc_gradient() {
	constexpr int32_t kSpan = 51;
	constexpr int32_t kSteps = static_cast<int32_t>(kGradientCcs) - 1;
	std::array<gfx::Color, kGradientCcs> table{};
	int32_t offset = 0;
	int32_t remainder = 0; // cc * kSpan - offset * kSteps, kept in [0, kSteps)
	for (gfx::Color& colour : table) {
		colour = gfx::Color{.r = static_cast<uint8_t>(2 + offset), .g = static_cast<uint8_t>(53 - offset), .b = 2};
		remainder += kSpan;
		while (remainder >= kSteps) {
			remainder -= kSteps;
			++offset;
		}
	}
	return table;
}

} // namespace detail

/// @brief Each real CC's colour on a MIDI clip's overview, green at CC 0 through red at CC 119.
inline constexpr std::array<gfx::Color, kGradientCcs> kCcGradient = detail::cc_gradient();

/// @brief The colour of a pad marked @p mark.
///
/// | mark | colour |
/// |---|---|
/// | `Automated` | `kAutomatedMark`, `{130, 120, 130}` |
/// | `Present`, @p cc below 120 | `kCcGradient[*cc]` |
/// | `Present`, otherwise | `colors::grey` |
/// | `Absent` | black |
///
/// @param mark The pad's mark.
/// @param cc   The real CC the pad names, given only where the gradient shows: a MIDI clip's overview, outside the
///             arrangement. A CC of 120 or more (pitch bend, aftertouch, Y) shows grey.
/// @return The pad's colour.
[[nodiscard]] gfx::Color shortcut_mark_colour(ShortcutMark mark, std::optional<uint8_t> cc);

/// @brief The overview's pads: a mark per pad and, on a MIDI clip's overview, the CC each pad names.
///
/// Indexed `[x][y]`, column first, row 0 at the bottom, as the shortcut tables are.
struct ShortcutOverview {
	std::array<std::array<ShortcutMark, kOverviewRows>, kOverviewColumns> marks{};
	std::array<std::array<std::optional<uint8_t>, kOverviewRows>, kOverviewColumns> cc{};
};

/// @brief Paint the 16x8 shortcut pads from @p d, each `shortcut_mark_colour(d.marks[x][y], d.cc[x][y])`.
/// @param f The frame whose columns 0 to 15 are the main pads.
/// @param d What each pad shows.
void param_shortcut_overview(GridFrame& f, const ShortcutOverview& d);

} // namespace deluge::ui::widgets::grid
