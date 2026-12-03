#pragma once
#include "ui/gfx/grid/rgb.h"
#include "ui/widgets/grid/frame.h"
#include "ui/widgets/grid/section_pad.h"
#include "ui/widgets/grid/sidebar.h"

#include <array>
#include <cstdint>
#include <variant>

namespace deluge::ui::views::grid {

/// @brief One sidebar pad of a session's track sidebar: a clip's status pad, a section pad, a ready-made colour (an
///        audition or macro pad), an arranger track's mute square, or dark.
using SidebarPad = std::variant<std::monostate, widgets::grid::StatusPad, widgets::grid::SectionPad, RGB,
                                widgets::grid::TrackStatusPad>;

/// @brief The session's two sidebar columns, each row top-down from row 7, and the status palette.
struct TrackSidebar {
	std::array<SidebarPad, 8> left{};  ///< by row, 0 at the bottom
	std::array<SidebarPad, 8> right{}; ///< by row, 0 at the bottom
	widgets::grid::StatusColours status = widgets::grid::kDefaultStatusColours;
	widgets::grid::TrackStatusColours track_status{};
};

/// @brief Paint the two sidebar columns (16 and 17) of @p f.
void track_sidebar(widgets::grid::GridFrame& f, const TrackSidebar& d);

} // namespace deluge::ui::views::grid
