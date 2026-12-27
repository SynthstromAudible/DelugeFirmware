/// @file
/// @brief A kit row's new sample drum, made by the model: named uniquely among the kit's drums, set on the row with its
///        default params, and filed with no undo step (as `main`'s drum creator files none).

#include "definitions_cxx.hpp"
#include "gui/ui/root_ui.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_root.h"
#include "hid/display/display.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/reversible_edit.h"
#include "model/instrument/create_drum.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "processing/sound/sound_drum.h"

#include "support/popup_capture.h"
#include "support/song_fixture.h"

#include <cstdint>
#include <optional>
#include <string>

#include "modulation/action/action_type.h"

#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"

namespace spec = deluge::ui::scenes::spec;

namespace {

/// @return The undo steps logged.
[[nodiscard]] int32_t undo_steps() {
	int32_t n = 0;
	for (const Action* a = actionLogger.firstAction[BEFORE]; a != nullptr; a = a->nextAction) {
		n++;
	}
	return n;
}

/// @return A new row at the top of @p f's clip, given a new drum (@p for_recording a take's); null when none was made.
[[nodiscard]] NoteRow* made_row(spec::SongFixture& f, bool for_recording) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	NoteRow* row =
	    f.clip->createNewNoteRowForKit(setupModelStackWithTimelineCounter(memory, f.song, f.clip), /*atStart=*/false);
	if (row == nullptr || deluge::model::create_drum(*f.song, *f.clip, *row, for_recording) != Error::NONE) {
		return nullptr;
	}
	return row;
}

/// @return The name of the drum @p row plays; empty for none.
[[nodiscard]] std::string drum_name(const NoteRow* row) {
	return row != nullptr && row->drum != nullptr ? std::string{row->drum->getDrumName()} : std::string{};
}

} // namespace

// clang-format off
describe create_drum("model/instrument create_drum", ${
	it("names each new drum uniquely, U for a loaded sample and TEM for a take", _ {
		display = &spec::quiet_display();
		spec::SongFixture f = spec::make_kit_song();
		Song* const saved = currentSong;
		spec::make_current(f.song);
		expect(drum_name(made_row(f, false))).to_equal(std::string{"U1"});
		expect(drum_name(made_row(f, false))).to_equal(std::string{"U2"});
		expect(drum_name(made_row(f, true))).to_equal(std::string{"TEM1"});
		expect(drum_name(made_row(f, true))).to_equal(std::string{"TEM2"});
		spec::make_current(saved);
		display = nullptr;
	});

	it("sets a sample drum of the kit on the row, the row taking its default params", _ {
		display = &spec::quiet_display();
		spec::SongFixture f = spec::make_kit_song();
		Song* const saved = currentSong;
		spec::make_current(f.song);
		NoteRow* row = made_row(f, false);
		expect(row).not_().to_be_null();
		if (row != nullptr) {
			expect(row->drum).not_().to_be_null();
			if (row->drum != nullptr) {
				expect(row->drum->type).to_equal(DrumType::SOUND);
				expect(row->drum->id().has_value()).to_be_true();
				auto* kit = static_cast<Kit*>(f.instrument);
				expect(kit->drumWithId(*row->drum->id())).to_equal(row->drum);
				auto* drum = static_cast<SoundDrum*>(row->drum);
				expect(drum->nameIsDiscardable).to_be_true();
				expect(drum->oscType(0)).to_equal(OscType::Sample);
			}
			expect(row->paramManager.containsAnyMainParamCollections()).to_be_true();
		}
		spec::make_current(saved);
		display = nullptr;
	});

	it("files no undo step", _ {
		display = &spec::quiet_display();
		spec::SongFixture f = spec::make_kit_song();
		Song* const saved = currentSong;
		spec::make_current(f.song);
		actionLogger.deleteAllLogs();
		expect(made_row(f, false)).not_().to_be_null();
		expect(undo_steps()).to_equal(0);
		spec::make_current(saved);
		display = nullptr;
	});

	it("files its drum in the step it is given, which undo takes back and redo brings again", _ {
		display = &spec::quiet_display();
		spec::SongFixture f = spec::make_kit_song();
		Song* const saved = currentSong;
		spec::make_current(f.song);
		seat_root(deluge::ui::scenes::root_kind::kInstrumentClip); // an undo step opens only on a root view
		actionLogger.deleteAllLogs();
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		NoteRow* row =
		    f.clip->createNewNoteRowForKit(setupModelStackWithTimelineCounter(memory, f.song, f.clip), /*atStart=*/false);
		expect(row).not_().to_be_null();
		if (row != nullptr) {
			const deluge::edits::StepOpening step{.type = ActionType::KIT_ROW_EDIT,
			                                      .addition = ActionAddition::ALLOWED};
			expect(deluge::model::create_drum(*f.song, *f.clip, *row, false, step)).to_equal(Error::NONE);
			expect(undo_steps()).to_equal(1);
			const std::optional<uint32_t> id = row->drum != nullptr ? row->drum->id() : std::nullopt;
			expect(id.has_value()).to_be_true();
			auto* kit = static_cast<Kit*>(f.instrument);
			(void)actionLogger.revert(BEFORE, false, false);
			expect(row->drum).to_be_null();
			expect(kit->drumWithId(id.value_or(0))).to_be_null();
			(void)actionLogger.revert(AFTER, false, false);
			expect(row->drum).not_().to_be_null();
			expect(drum_name(row)).to_equal(std::string{"U1"});
		}
		actionLogger.deleteAllLogs();
		nullifyUIs();
		spec::make_current(saved);
		display = nullptr;
	});
});
// clang-format on

CPPSPEC_SPEC(create_drum)
