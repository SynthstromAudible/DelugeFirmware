#include "ui/views/grid/performance.h"
#include "ui/widgets/grid/frame.h"
#include <cstddef>
#include <cstdint>

namespace deluge::ui::views::grid {

void performance_pads(widgets::grid::GridFrame& main, const PerformancePads& d) {
	for (int32_t x = 0; x < static_cast<int32_t>(d.colour.size()); x++) {
		for (int32_t y = 0; y < static_cast<int32_t>(d.colour[0].size()); y++) {
			(void)main.pad(x, y, d.colour[static_cast<size_t>(x)][static_cast<size_t>(y)]);
		}
	}
}

} // namespace deluge::ui::views::grid
