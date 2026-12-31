#include "ui/views/grid/track_sidebar.h"

import std.compat;

import deluge.ui.gfx.color;
import deluge.ui.gfx.palette;
import deluge.ui.widgets.grid.frame;
import deluge.ui.widgets.grid.section_pad;
import deluge.ui.widgets.grid.sidebar;

namespace deluge::ui::views::grid {

namespace {

gfx::Color colour_of(const SidebarPad& pad, const widgets::grid::StatusColours& status,
                     const widgets::grid::TrackStatusColours& track_status) {
	if (const auto* s = std::get_if<widgets::grid::StatusPad>(&pad)) {
		return widgets::grid::status_colour(*s, status);
	}
	if (const auto* s = std::get_if<widgets::grid::SectionPad>(&pad)) {
		return widgets::grid::section_colour(*s);
	}
	if (const auto* t = std::get_if<widgets::grid::TrackStatusPad>(&pad)) {
		return widgets::grid::track_status_colour(*t, track_status);
	}
	if (const auto* c = std::get_if<gfx::Color>(&pad)) {
		return *c;
	}
	return gfx::colors::black;
}

} // namespace

void track_sidebar(widgets::grid::GridFrame& f, const TrackSidebar& d) {
	for (int32_t y = 0; y < 8; ++y) {
		(void)f.pad(16, y, colour_of(d.left[y], d.status, d.track_status));
		(void)f.pad(17, y, colour_of(d.right[y], d.status, d.track_status));
	}
}

} // namespace deluge::ui::views::grid
