#include "ui/views/grid/arrangement.h"

#include "ui/gfx/grid/palette.h"
#include "ui/views/grid/track_sidebar.h"
#include "ui/widgets/grid/frame.h"
#include "ui/widgets/grid/instance_row.h"

#include <algorithm>
#include <cstdint>

namespace deluge::ui::views::grid {

void arrangement_main(widgets::grid::GridFrame& f, const Arrangement& d) {
	const int32_t grey_columns = std::clamp(d.negative_columns, 0, widgets::grid::kInstanceRowColumns);
	for (int32_t y = 0; y < static_cast<int32_t>(d.rows.size()); ++y) {
		widgets::grid::instance_row(f, y, d.rows[y]);
		for (int32_t x = 0; x < grey_columns; ++x) {
			(void)f.pad(x, y, gui::colours::grey);
		}
	}
}

void arrangement(widgets::grid::GridFrame& f, const Arrangement& d) {
	arrangement_main(f, d);
	track_sidebar(f, d.sidebar);
}

} // namespace deluge::ui::views::grid
