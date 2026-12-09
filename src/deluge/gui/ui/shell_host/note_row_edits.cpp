/// @file
/// @brief The host's NoteRowEdits: each edit is the instrument clip view's own member, the one its encoder arm calls,
///        on the row the target names.

#include "gui/ui/shell_host/shell_host.h"

#include "gui/ui/note_edit_seam.h"
#include "gui/ui/shell_host/clip_lookup.h"
#include "gui/views/instrument_clip_view.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "project/clip_address.h"
#include "project/note_address.h"
#include "project/note_params.h"

#include <cstdint>
#include <optional>

namespace deluge::gui::shell_host {
namespace {

namespace bind = deluge::ui::scenes::bind;
namespace note_edit = deluge::gui::ui::note_edit;

class HostNoteRowEdits final : public bind::NoteRowEdits {
public:
	void change_length(project::RowAddress row, int32_t offset) override {
		instrumentClipView.editNoteRowLength(row, offset);
	}

	void rotate(project::RowAddress row, int32_t offset) override {
		instrumentClipView.rotateNoteRowHorizontally(row, offset);
	}

	void change_euclidean_events(project::RowAddress row, int32_t offset) override {
		// a press of the vertical encoder shows the count; a turn changes it
		if (offset == 0) {
			instrumentClipView.show_euclidean_events(row);
		}
		else {
			instrumentClipView.commandEuclidean(row, offset);
		}
	}

	void change_note_repeat(project::RowAddress row, int32_t offset) override {
		// The repeats are the one held note's; a single press held on another row is not this row's note.
		if (note_edit::count() == 1) {
			for (uint8_t slot = 0; slot < note_edit::kSlots; slot++) {
				if (const std::optional<note_edit::Press> press = note_edit::at(slot);
				    press.has_value() && project::RowAddress{press->row} != row) {
					return;
				}
			}
		}
		instrumentClipView.editNoteRepeat(offset);
	}

	std::optional<project::NoteRowAddress> create_row(project::PitchRow at) override {
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithNoteRow* stack = instrumentClipView.note_edit_row(memory, at, /*create=*/true);
		::NoteRow* row = stack != nullptr ? stack->getNoteRowAllowNull() : nullptr;
		if (row == nullptr) {
			return std::nullopt;
		}
		return deluge::bridge::address_of(*static_cast<::InstrumentClip*>(stack->getTimelineCounter()), *row);
	}

	void mute_pad(project::RowAddress row) override { instrumentClipView.mute_row(row); }

	void scroll_rows(project::ClipAddress clip, int32_t rows) override {
		// every row edit acts on the instrument clip the view shows
		const ::Clip* current = current_clip_at(clip);
		if (current == nullptr || current->type != ClipType::INSTRUMENT) {
			return;
		}
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		(void)instrumentClipView.scrollVertical(rows, /*draggingNoteRow=*/false,
		                                        currentSong->setupModelStackWithCurrentClip(memory));
	}

	// The scene repaints its own pads; the colour the clip view caches for the row is recalculated with it.
	void shift_colour(project::RowAddress row, int32_t offset) override {
		(void)instrumentClipView.shift_row_colour(row, offset);
	}
};

} // namespace

bind::NoteRowEdits& note_row_edits() {
	// Constant-initialised, so it links as `.data` into SDRAM with the host's other port objects (`sdram_sections.x`).
	static constinit HostNoteRowEdits host;
	return host;
}

void change_note_row_length(project::RowAddress row, int32_t offset) {
	note_row_edits().change_length(row, offset);
}

void rotate_note_row(project::RowAddress row, int32_t offset) {
	note_row_edits().rotate(row, offset);
}

void change_euclidean_events(project::RowAddress row, int32_t offset) {
	note_row_edits().change_euclidean_events(row, offset);
}

void change_note_repeat(project::RowAddress row, int32_t offset) {
	note_row_edits().change_note_repeat(row, offset);
}

std::optional<project::NoteRowAddress> create_note_row(project::PitchRow at) {
	return note_row_edits().create_row(at);
}

void press_row_mute_pad(project::RowAddress row) {
	note_row_edits().mute_pad(row);
}

void scroll_note_rows(project::ClipAddress clip, int32_t rows) {
	note_row_edits().scroll_rows(clip, rows);
}

} // namespace deluge::gui::shell_host
