#include "gui/ui/shell_host/engine_host.h"

#include "gui/ui/shell_host/note_clipboard.h"
#include "storage/load/pattern_io.h"

namespace deluge::gui::shell_host {

void handleOutcome(const base::notify::Outcome& outcome) {
	using base::notify::OutcomeKind;
	switch (outcome.kind) {
	default:
		return;
	}
}

void installEngineHost() {
	base::notify::set_outcome_host(&handleOutcome);
	// The pattern loader and saver reach the clip the view shows through these.
	storage::load::set_pattern_io({
	    .read =
	        [](Deserializer& reader, bool overwrite, bool no_scaling, bool preview_only, bool selected_drum_only) {
		        return read_pattern(reader, shown_clip_window(),
		                            {.overwrite = overwrite,
		                             .no_scaling = no_scaling,
		                             .preview_only = preview_only,
		                             .selected_drum_only = selected_drum_only});
	        },
	    .clear = [](bool selected_drum_only) { clear_for_pattern(selected_drum_only); },
	    .write = [](Serializer& writer,
	                bool selected_drum_only) { write_pattern(writer, shown_clip_window(), selected_drum_only); },
	});
}

} // namespace deluge::gui::shell_host
