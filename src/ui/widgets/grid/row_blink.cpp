#include "ui/widgets/grid/row_blink.h"
#include "ui/gfx/grid/rgb.h"
#include "ui/widgets/grid/frame.h"
#include <cstdint>

namespace deluge::ui::widgets::grid {

void row_blink(GridFrame& f, int32_t x, int32_t y, RGB row_colour, bool flash_on) {
	if (flash_on) {
		(void)f.pad(x, y, row_colour.forBlur());
	}
}

} // namespace deluge::ui::widgets::grid
