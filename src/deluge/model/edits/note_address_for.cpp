#include "model/edits/note_address_for.h"

#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/project_bridge/row_stack.h"
#include "project/note_address.h"
#include <optional>

namespace deluge::edits {

std::optional<deluge::project::NoteRowAddress> noteRowAddressFor(const ModelStackWithNoteRow& modelStack) {
	auto* clip = static_cast<InstrumentClip*>(modelStack.getTimelineCounterAllowNull());
	NoteRow* noteRow = modelStack.getNoteRowAllowNull();
	if (clip == nullptr || noteRow == nullptr) {
		return std::nullopt;
	}
	return bridge::address_of(*clip, *noteRow);
}

} // namespace deluge::edits
