#include "ui/views/grid/note_keyboard.h"
#include "ui/widgets/grid/frame.h"
#include <cstddef>
#include <cstdint>

namespace deluge::ui::views::grid {

void note_keyboard_pads(widgets::grid::GridFrame& frame, const NoteKeyboardPads& d) {
	for (size_t x = 0; x < d.colour.size(); x++) {
		for (size_t y = 0; y < d.colour[x].size(); y++) {
			(void)frame.pad(static_cast<int32_t>(x), static_cast<int32_t>(y), d.colour[x][y]);
		}
	}
}

} // namespace deluge::ui::views::grid
