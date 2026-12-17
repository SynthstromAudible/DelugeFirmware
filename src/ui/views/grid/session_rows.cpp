#include "ui/views/grid/session_rows.h"

#include "ui/gfx/grid/palette.h"
#include "ui/gfx/grid/rgb.h"
#include "ui/views/grid/track_sidebar.h"
#include "ui/widgets/grid/frame.h"
#include <cstdint>
#include <optional>

namespace deluge::ui::views::grid {

void session_rows(widgets::grid::GridFrame& f, const SessionRows& d) {
	for (int32_t y = 0; y < 8; ++y) {
		const std::optional<SessionRow>& row = d.rows[y];
		for (int32_t x = 0; x < 16; ++x) {
			RGB colour = gui::colours::black;
			if (row) {
				if (row->input_learned_flash) {
					// Half brightness: a whole row of pink is a lot of lit pads.
					colour = gui::colours::midi_command.dim();
				}
				else {
					colour = row->input_learning_dim ? row->pads[x].dim() : row->pads[x];
				}
			}
			(void)f.pad(x, y, colour);
		}
	}
	track_sidebar(f, d.sidebar);
}

} // namespace deluge::ui::views::grid
