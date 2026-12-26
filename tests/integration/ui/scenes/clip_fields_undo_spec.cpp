#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/session_edits.h"
#include "gui/ui/ui.h"
#include "gui/views/session_root.h"
#include "memory/heaps.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/channel/recording_changes.h"
#include "model/clip/instrument_clip.h"
#include "model/consequence/consequence.h"
#include "model/consequence/consequence_edit.h"
#include "model/edits/record_pairs.h"
#include "model/song/song.h"
#include "project/capture_stores.h"
#include "project/clip_address.h"
#include "project/doc_clip_fields.h"
#include "project/lane_write_scope.h"
#include "project/setting_group.h"
#include "project/topology/ids.h"
#include "project/version_capture.h"
#include "support/song_fixture.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "ui/scenes/bind/target.h"
#include "util/render_model_writes.h"

#include <cstddef>
#include <cstdint>
#include <string>

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::ui::scenes;
namespace project = deluge::project;

namespace {

/// The clip-field pairs @p step's records hold.
const project::PairsOf<project::ClipFieldRecords>* clip_pairs_in(const Action* step) {
	for (const Consequence* c = step != nullptr ? step->firstConsequence : nullptr; c != nullptr; c = c->next) {
		if (c->type != Consequence::CONSEQUENCE_EDIT) {
			continue;
		}
		const auto* record =
		    dynamic_cast<const deluge::edits::RecordPairs*>(static_cast<const ConsequenceEdit*>(c)->inverse());
		if (record != nullptr && !record->pairs().of<project::ClipFieldRecords>().empty()) {
			return &record->pairs().of<project::ClipFieldRecords>();
		}
	}
	return nullptr;
}

/// How many clip-field pairs @p step's records hold.
std::size_t clip_pairs_count(const Action* step) {
	const auto* pairs = clip_pairs_in(step);
	return pairs != nullptr ? pairs->size() : 0;
}

/// @brief Renames the clip @p clip through the app's sink, as the rename UI does.
bool rename(const InstrumentClip& clip, const std::string& name) {
	const bind::Target target{
	    .kind = bind::Target::Kind::MODEL, .path = "name", .group = project::SettingGroupId::CLIP};
	const bind::Addresses where{.clip = project::ClipAddress{.clip_id = clip.id()}};
	return deluge::gui::shell_host::host_ports().writes->write_text(target, where, name);
}

bool undo() {
	return actionLogger.revert(BEFORE, false, false);
}

bool redo() {
	return actionLogger.revert(AFTER, false, false);
}

/// A synth song made current with the session view up and no history: torn down in reverse.
struct Rig {
	spec::SongFixture f = spec::make_synth_song();
	Song* saved = currentSong;
	Rig() {
		spec::make_current(f.song);
		changeRootUI(&sessionView);
		deluge::channel::forget_recording_changes_of(*f.song);
		actionLogger.deleteAllLogs();
	}
	~Rig() {
		actionLogger.deleteAllLogs();
		nullifyUIs();
		spec::make_current(saved);
	}
	Rig(const Rig&) = delete;
	Rig& operator=(const Rig&) = delete;
	Rig(Rig&&) = delete;
	Rig& operator=(Rig&&) = delete;
};

} // namespace

// clang-format off
describe clip_fields_undo("a clip's fields undone by its record", ${
	it("files a step for a clip's rename that holds the clip's fields", _ {
		const Rig r;
		const std::string old_name = r.f.clip->fields().name;
		expect(rename(*r.f.clip, "VERSE")).to_be_true();
		const auto* pairs = clip_pairs_in(actionLogger.firstAction[BEFORE]);
		expect(pairs).not_().to_be_null();
		if (pairs == nullptr) {
			return;
		}
		expect(pairs->size()).to_equal(1UZ);
		expect((*pairs)[0].before->name).to_equal(old_name);
	});

	it("lets the render lengthen a recording clip after a setting's step, with no allocation", _ {
		const Rig r;
		const std::string old_name = r.f.clip->fields().name;
		const int32_t length = r.f.clip->loopLength();
		expect(rename(*r.f.clip, "VERSE")).to_be_true();
		std::size_t noted = 0;
		uint32_t allocations = 0;
		{
			// An edit's frame and scope open on the UI thread as the render comes in
			project::VersionCapture frame{r.f.song->project};
			const project::LaneWriteScope scope{project::LaneWrite::Edit};
			allocations = deluge::render_model_allocations();
			deluge::memory::noteRenderBlock(true);
			r.f.clip->setLoopLength(length * 2); // a take's extend, as Clip::posReachedEnd makes it
			deluge::channel::note_recording_change({.kind = deluge::channel::RecordingChange::Kind::CLIP_EXTENDED,
			                                        .clip = project::ClipId{r.f.clip->id()},
			                                        .old_length = static_cast<uint32_t>(length)});
			deluge::memory::noteRenderBlock(false);
			allocations = deluge::render_model_allocations() - allocations;
			noted = frame.take().of<project::ClipFieldRecords>().size();
		}
		expect(allocations).to_equal(0U);
		expect(noted).to_equal(0UZ);
		expect(r.f.clip->loopLength()).to_equal(length * 2);
		deluge::channel::record_recording_changes(*r.f.song); // the drain files the take's step
		expect(undo()).to_be_true();
		expect(r.f.clip->loopLength()).to_equal(length);
		expect(undo()).to_be_true();
		expect(r.f.clip->fields().name).to_equal(old_name);
	});

	it("gives a cloned clip fields of its own", _ {
		const Rig r;
		const std::string old_name = r.f.clip->fields().name;
		const auto made = deluge::gui::shell_host::session_edits().clone_clip(
		    project::ClipAddress{.clip_id = r.f.clip->id()}, bind::ClipPlace{.row = 1});
		expect(made.has_value()).to_be_true();
		if (!made) {
			return;
		}
		expect(clip_pairs_count(actionLogger.firstAction[BEFORE])).to_equal(0UZ); // a new clip's fields are fresh
		auto* copy = static_cast<InstrumentClip*>(currentSong->clipForId(made->clip_id));
		expect(copy).not_().to_be_null();
		if (copy == nullptr) {
			return;
		}
		expect(rename(*copy, "CHORUS")).to_be_true();
		expect(r.f.clip->fields().name).to_equal(old_name);
		expect(copy->fields().name).to_equal(std::string{"CHORUS"});
		expect(clip_pairs_count(actionLogger.firstAction[BEFORE])).to_equal(1UZ);
		expect(undo()).to_be_true(); // the clone's rename
		expect(copy->fields().name).to_equal(old_name);
		expect(undo()).to_be_true(); // the clone
		expect(redo()).to_be_true();
		expect(redo()).to_be_true();
		const auto* back = currentSong->clipForId(made->clip_id);
		expect(back).not_().to_be_null();
		if (back != nullptr) {
			expect(back->fields().name).to_equal(std::string{"CHORUS"});
		}
		expect(undo()).to_be_true();
		expect(undo()).to_be_true();
		expect(rename(*r.f.clip, "VERSE")).to_be_true(); // the source's own record still steps
		expect(undo()).to_be_true();
		expect(r.f.clip->fields().name).to_equal(old_name);
	});
});
// clang-format on

DELUGE_SPEC(clip_fields_undo_spec, clip_fields_undo)
