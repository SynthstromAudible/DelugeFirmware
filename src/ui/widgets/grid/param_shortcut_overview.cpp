module deluge.ui.widgets.grid.param_shortcut_overview;
import std.compat;
import deluge.ui.gfx.color;
import deluge.ui.gfx.palette;
import deluge.ui.widgets.grid.frame;

namespace deluge::ui::widgets::grid {

gfx::Color shortcut_mark_colour(ShortcutMark mark, std::optional<uint8_t> cc) {
	switch (mark) {
	case ShortcutMark::Automated:
		return kAutomatedMark;
	case ShortcutMark::Present:
		if (cc.has_value() && *cc < kGradientCcs) {
			return kCcGradient[*cc];
		}
		return gfx::colors::grey;
	case ShortcutMark::Absent:
		break;
	}
	return gfx::colors::black;
}

void param_shortcut_overview(GridFrame& f, const ShortcutOverview& d) {
	for (size_t x = 0; x < kOverviewColumns; ++x) {
		for (size_t y = 0; y < kOverviewRows; ++y) {
			(void)f.pad(static_cast<int32_t>(x), static_cast<int32_t>(y),
			            shortcut_mark_colour(d.marks[x][y], d.cc[x][y]));
		}
	}
}

} // namespace deluge::ui::widgets::grid
