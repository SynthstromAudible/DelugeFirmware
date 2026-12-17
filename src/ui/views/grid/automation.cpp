#include "ui/views/grid/automation.h"

#include "ui/gfx/grid/palette.h"
#include "ui/views/grid/clip_sidebar.h"
#include "ui/views/grid/track_sidebar.h"
#include "ui/widgets/grid/columns.h"
#include "ui/widgets/grid/frame.h"
#include "ui/widgets/grid/param_shortcut_overview.h"
#include <cstddef>
#include <cstdint>
#include <variant>

namespace deluge::ui::views::grid {

namespace {

constexpr int32_t kColumns = static_cast<int32_t>(kAutomationColumns);
constexpr int32_t kRows = static_cast<int32_t>(kAutomationRows);

// `automation` dispatches on each alternative by name: a new one must be drawn there too
static_assert(std::variant_size_v<decltype(AutomationGrid::body)> == 4);
static_assert(std::variant_size_v<decltype(AutomationGrid::sidebar)> == 2);

void black_column(widgets::grid::GridFrame& f, int32_t x) {
	for (int32_t y = 0; y < kRows; ++y) {
		(void)f.pad(x, y, gui::colours::black);
	}
}

void undefined_area(widgets::grid::GridFrame& f, const UndefinedArea& area) {
	for (int32_t x = 0; x < kColumns; ++x) {
		if (!area.columns.test(static_cast<size_t>(x))) {
			continue;
		}
		for (int32_t y = 0; y < kRows; ++y) {
			(void)f.pad(x, y, gui::colours::grey);
		}
	}
}

void body(widgets::grid::GridFrame& f, const AutomationGrid::Overview& d) {
	widgets::grid::param_shortcut_overview(f, d.pads);
}

void body(widgets::grid::GridFrame& f, const AutomationGrid::Editor& d) {
	for (int32_t x = 0; x < kColumns; ++x) {
		if (const auto& column = d.columns[static_cast<size_t>(x)]) {
			widgets::grid::automation_column(f, x, *column);
		}
		else {
			black_column(f, x);
		}
	}
	undefined_area(f, d.undefined);
}

void body(widgets::grid::GridFrame& f, const AutomationGrid::Notes& d) {
	for (int32_t x = 0; x < kColumns; ++x) {
		if (const auto& column = d.columns[static_cast<size_t>(x)]) {
			widgets::grid::velocity_column(f, x, *column);
		}
		else {
			black_column(f, x);
		}
	}
	undefined_area(f, d.undefined);
}

void body(widgets::grid::GridFrame& f, const AutomationGrid::Fold& d) {
	for (int32_t x = 0; x < kColumns; ++x) {
		for (int32_t y = 0; y < kRows; ++y) {
			(void)f.pad(x, y, d.pads[static_cast<size_t>(x)][static_cast<size_t>(y)]);
		}
	}
	undefined_area(f, d.undefined);
}

} // namespace

void automation_main(widgets::grid::GridFrame& main, const AutomationGrid& d) {
	if (const auto* overview = std::get_if<AutomationGrid::Overview>(&d.body)) {
		body(main, *overview);
	}
	else if (const auto* editor = std::get_if<AutomationGrid::Editor>(&d.body)) {
		body(main, *editor);
	}
	else if (const auto* notes = std::get_if<AutomationGrid::Notes>(&d.body)) {
		body(main, *notes);
	}
	else if (const auto* fold = std::get_if<AutomationGrid::Fold>(&d.body)) {
		body(main, *fold);
	}
}

void automation_sidebar(widgets::grid::GridFrame& f, const AutomationGrid& d) {
	if (const auto* clip = std::get_if<ClipSidebar>(&d.sidebar)) {
		clip_sidebar(f, kColumns, *clip);
	}
	else if (const auto* tracks = std::get_if<TrackSidebar>(&d.sidebar)) {
		track_sidebar(f, *tracks);
	}
}

void automation(widgets::grid::GridFrame& f, const AutomationGrid& d) {
	f.region({.x = 0, .y = 0, .w = kColumns, .h = kRows},
	         [&](widgets::grid::GridFrame& main) { automation_main(main, d); });
	automation_sidebar(f, d);
}

} // namespace deluge::ui::views::grid
