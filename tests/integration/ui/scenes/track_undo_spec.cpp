/// @file
/// @brief A new track is an undo step: the arranger's new track, and the session's new clip on its new track (one
///        step for both), undone and redone; the output an undo takes off the list waits parked for the redo, held by
///        its step. On `tests/fixtures/card-preset-load.card`.

#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/session_edits.h"
#include "gui/ui/shell_host/track_edits.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_view.h"
#include "model/action/action_logger.h"
#include "model/clip/clip.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/setting_edit.h"
#include "model/output.h"
#include "model/song/output_pool.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "project/clip_address.h"
#include "project/topology/ids.h"
#include "project/track_kind.h"
#include "serialization/value.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "ui/scenes/bind/ports/track_edits.h"

#include "support/arranger_rig.h"
#include "support/preset_card.h"
#include "support/session_rig.h"
#include "support/session_song.h"

#include <cstdint>
#include <expected>
#include <string>
#include <vector>

#include "cppspec.hpp"

namespace ss = deluge::ui::test::session;
namespace ar = deluge::ui::test::arranger;
using deluge::project::TrackId;
using deluge::project::TrackKind;
using deluge::ui::scenes::bind::ClipPlace;
using deluge::ui::scenes::bind::EditRefusal;

namespace {

/// @return The song's listed outputs, in order.
std::vector<Output*> listed() {
	std::vector<Output*> out;
	for (Output* output = currentSong->live.media.first_output; output != nullptr; output = output->next) {
		out.push_back(output);
	}
	return out;
}

/// @return The session's clips, in order.
std::vector<Clip*> session_clips() {
	std::vector<Clip*> out;
	for (Clip* clip : currentSong->live.clips.session_clips) {
		out.push_back(clip);
	}
	return out;
}

bool undo() {
	return actionLogger.revert(BEFORE, false, false);
}

bool redo() {
	return actionLogger.revert(AFTER, false, false);
}

/// @return The output the arranger's new track at @p place made, once its preset landed; null when none did.
Output* create_at(int32_t place) {
	const auto made = deluge::gui::shell_host::track_edits().create_track(place);
	if (made || made.error() != EditRefusal::Pending) {
		return nullptr;
	}
	ar::settle_loads();
	const std::vector<Output*> now = listed();
	return place < std::ssize(now) ? now[place] : nullptr;
}

/// @return The first session clip on a MIDI track, or null.
Clip* first_midi_clip() {
	for (Clip* clip : currentSong->live.clips.session_clips) {
		if (clip->output != nullptr && clip->output->type == OutputType::MIDI_OUT) {
			return clip;
		}
	}
	return nullptr;
}

} // namespace

// clang-format off
describe track_undo("a new track, an undo step", $ {
	deluge::ui::scenes::spec::write_load_presets();

	it("undoes an arranger track create and the track list is as it was", _ {
		ar::Rig rig{ar::SongKind::ARRANGED};
		setRootUILowLevel(&arrangerView); // an undo step opens only on a root view
		actionLogger.deleteAllLogs();
		const std::vector<Output*> before = listed();
		Output* made = create_at(2);
		expect(made).not_().to_be_null();
		expect(ar::undo_depth()).to_equal(1);
		expect(undo()).to_equal(true);
		expect(listed()).to_equal(before);
		if (made == nullptr) {
			return;
		}
		const TrackId id{made->id().value_or(0)};
		expect(currentSong->live.parked.find(id)).to_equal(made);
		expect(currentSong->live.parked.held(*made)).to_be_true();
	});

	it("redoes it and the same output is listed at its place", _ {
		ar::Rig rig{ar::SongKind::ARRANGED};
		setRootUILowLevel(&arrangerView); // an undo step opens only on a root view
		actionLogger.deleteAllLogs();
		Output* made = create_at(2);
		const std::vector<Output*> after = listed();
		expect(undo()).to_equal(true);
		expect(redo()).to_equal(true);
		expect(listed()).to_equal(after);
		expect(listed()[2]).to_equal(made);
	});

	it("undoes a session new MIDI clip and its track as one step", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		actionLogger.deleteAllLogs();
		const std::vector<Output*> outputs = listed();
		const std::vector<Clip*> clips = session_clips();
		const auto made = deluge::gui::shell_host::session_edits().create_clip(TrackKind::MIDI_OUT, ClipPlace{.row = 8});
		expect(made.has_value()).to_equal(true);
		const std::vector<Output*> made_outputs = listed();
		const std::vector<Clip*> made_clips = session_clips();
		expect(made_outputs.size()).to_equal(outputs.size() + 1);
		expect(ss::undo_steps()).to_equal(1);
		expect(undo()).to_equal(true);
		expect(listed()).to_equal(outputs);
		expect(session_clips()).to_equal(clips);
		expect(redo()).to_equal(true);
		expect(listed()).to_equal(made_outputs);
		expect(session_clips()).to_equal(made_clips);
	});

	it("undoes a session new audio clip and its track as one step", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		actionLogger.deleteAllLogs();
		const std::vector<Output*> outputs = listed();
		const std::vector<Clip*> clips = session_clips();
		const auto made = deluge::gui::shell_host::session_edits().create_clip(TrackKind::AUDIO, ClipPlace{.row = 8});
		expect(made.has_value()).to_equal(true);
		const std::vector<Output*> made_outputs = listed();
		expect(made_outputs.size()).to_equal(outputs.size() + 1);
		expect(ss::undo_steps()).to_equal(1);
		expect(undo()).to_equal(true);
		expect(listed()).to_equal(outputs);
		expect(session_clips()).to_equal(clips);
		expect(redo()).to_equal(true);
		expect(listed()).to_equal(made_outputs);
	});

	it("undoes a grid clone onto a new track as one step", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		actionLogger.deleteAllLogs();
		Clip* source = first_midi_clip();
		expect(source).not_().to_be_null();
		if (source == nullptr) {
			return;
		}
		const std::vector<Output*> outputs = listed();
		const std::vector<Clip*> clips = session_clips();
		const auto made = deluge::gui::shell_host::session_edits().clone_clip(
		    deluge::project::ClipAddress{.clip_id = source->id()}, ClipPlace{.section = 1});
		expect(made.has_value()).to_equal(true);
		expect(listed().size()).to_equal(outputs.size() + 1);
		expect(ss::undo_steps()).to_equal(1);
		expect(undo()).to_equal(true);
		expect(listed()).to_equal(outputs);
		expect(session_clips()).to_equal(clips);
	});

	it("undoes a setting step on a new track, then the create", _ {
		ar::Rig rig{ar::SongKind::ARRANGED};
		setRootUILowLevel(&arrangerView); // an undo step opens only on a root view
		actionLogger.deleteAllLogs();
		const std::vector<Output*> before = listed();
		Output* made = create_at(2);
		expect(made).not_().to_be_null();
		if (made == nullptr) {
			return;
		}
		deluge::edits::trackSettingFor(
		    *made, "name", deluge::serialization::Value::make_text("RENAMED"),
		    deluge::edits::StepOpening{.type = ActionType::MISC, .addition = ActionAddition::NOT_ALLOWED});
		expect(ar::undo_depth()).to_equal(2);
		expect(undo()).to_equal(true);
		expect(undo()).to_equal(true);
		expect(listed()).to_equal(before);
		expect(redo()).to_equal(true);
		expect(redo()).to_equal(true);
		expect(listed()[2]).to_equal(made);
		expect(made->name).to_equal(std::string{"RENAMED"});
	});
});
// clang-format on

CPPSPEC_SPEC(track_undo)
