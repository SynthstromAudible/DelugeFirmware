#include "ui/widgets/grid/row_blink.h"

namespace deluge::ui::widgets::grid {

RGB row_blink_colour(RGB audition, bool flash_on) {
	return flash_on ? audition : RGB{};
}

void row_blink(GridFrame& f, int32_t x, int32_t y, RGB audition, bool flash_on) {
	(void)f.pad(x, y, row_blink_colour(audition, flash_on));
}

} // namespace deluge::ui::widgets::grid
