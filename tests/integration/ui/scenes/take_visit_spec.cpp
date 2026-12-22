/// @file
/// @brief A version visit: what it writes is one step it holds off the history, linked after the steps other gestures
///        make meanwhile when it commits, and put back part by part when it is cancelled.

#include "definitions_cxx.hpp"
#include "gui/ui/sample_visit.h"
#include "gui/ui/shell_host/drum_creator.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/session_edits.h"
#include "gui/ui/take_visit.h"
#include "gui/ui/ui.h"
#include "gui/views/session_root.h"
#include "instruments/classic/settings.h"
#include "memory/heaps.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/kit_row_edits.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_engine_setting.h"
#include "model/edits/version_visit.h"
#include "model/instrument/create_drum.h"
#include "model/instrument/kit.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/slot_bridge.h"
#include "model/sample/sample.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "playback/playback_handler.h"
#include "processing/sound/sound_drum.h"
#include "project/clip_address.h"
#include "project/instrument_slot.h"
#include "project/kit_row_address.h"
#include "project/note_address.h"
#include "project/setting_group.h"
#include "project/topology/ids.h"
#include "serialization/value.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/multi_range/multi_range.h"
#include "support/preset_card.h"
#include "support/song_fixture.h"
#include "ui/scenes/bind/ports/write_sink.h"
#include "ui/scenes/bind/target.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

using deluge::gui::ui::TakeVisitEnd;
using deluge::project::SlotAddress;
namespace bind = deluge::ui::scenes::bind;
namespace spec = deluge::ui::scenes::spec;

namespace {

/// @brief The session view as the root UI for the scope: reversion is asked of the root.
struct ViewUp {
	ViewUp() { changeRootUI(&sessionView); }
	~ViewUp() { nullifyUIs(); }
	ViewUp(const ViewUp&) = delete;
	ViewUp& operator=(const ViewUp&) = delete;
	ViewUp(ViewUp&&) = delete;
	ViewUp& operator=(ViewUp&&) = delete;
};

/// @return The steps the history holds before now.
std::size_t steps() {
	std::size_t count = 0;
	for (const Action* step = actionLogger.firstAction[BEFORE]; step != nullptr; step = step->nextAction) {
		count++;
	}
	return count;
}

/// @brief A sample resident at @p path for the scope, as a take the recorder leaves in memory.
struct Resident {
	Sample* sample;
	explicit Resident(const char* path) : sample{new (deluge::memory::alloc_external(sizeof(Sample), 16)) Sample} {
		audioFileManager.adoptAudioFileObject(sample);
		sample->addReason();
		sample->filePath = path;
		sample->numChannels = 1;
		sample->byteDepth = 3;
		sample->lengthInSamples = 44100;
		sample->audioDataLengthBytes = 44100 * 3;
		(void)audioFileManager.audioFiles.insertElement(sample);
	}
	~Resident() {
		const int32_t i = audioFileManager.audioFiles.searchForExactObject(sample);
		if (i >= 0) {
			audioFileManager.audioFiles.erase(audioFileManager.audioFiles.begin() + i);
		}
	}
	Resident(const Resident&) = delete;
	Resident& operator=(const Resident&) = delete;
	Resident(Resident&&) = delete;
	Resident& operator=(Resident&&) = delete;
};

/// @brief A kit song with two sound drums, each on a row and with a range on source 0, made current with no history.
///        The take visit is closed not kept at the end, should a case leave it open.
struct TakeRig {
	spec::SongFixture f = spec::make_kit_song();
	Song* saved = currentSong;
	SoundDrum* first = nullptr;
	SoundDrum* second = nullptr;
	TakeRig() {
		first = spec::add_drum<SoundDrum>(f);
		second = spec::add_drum<SoundDrum>(f);
		spec::activate(f);
		spec::make_current(f.song);
		(void)first->getOrCreateFirstRange(0);
		actionLogger.deleteAllLogs();
	}
	~TakeRig() {
		deluge::gui::ui::close_take_visit(TakeVisitEnd::NotKept);
		(void)deluge::gui::ui::close_sample_visit(deluge::gui::ui::SampleVisitEnd::Left);
		actionLogger.deleteAllLogs();
		spec::make_current(saved);
	}
	TakeRig(const TakeRig&) = delete;
	TakeRig& operator=(const TakeRig&) = delete;
	TakeRig(TakeRig&&) = delete;
	TakeRig& operator=(TakeRig&&) = delete;
	[[nodiscard]] Kit& kit() const { return *static_cast<Kit*>(f.instrument); }
	[[nodiscard]] SlotAddress slot(const SoundDrum& drum) const {
		return SlotAddress{SlotAddress::Kind::DRUM, *drum.id()};
	}
	/// @brief The recorder's setup write of @p drum's name, through the host's edit sink.
	bool name(const SoundDrum& drum, std::string_view text, bind::WriteCause cause = bind::WriteCause::Setup) {
		bind::Addresses where;
		where.slot = slot(drum);
		where.lane = deluge::project::KitRowAddress{.kit_id = *kit().id(), .drum_id = *drum.id()};
		return deluge::gui::shell_host::host_ports().writes->write_text(
		    {.kind = bind::Target::Kind::MODEL, .path = "name", .group = deluge::project::SettingGroupId::LANE}, where,
		    text, cause);
	}
	/// @brief A gesture's setting step: @p drum's oscillator 1 type set to @p text.
	Error gesture(const SoundDrum& drum, std::string_view text) {
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::SetEngineSetting edit{slot(drum), "osc1/type",
		                                     deluge::serialization::Value::make_text(std::string{text})};
		return deluge::edits::apply(
		    ctx, edit,
		    deluge::edits::StepOpening{.type = ActionType::SETTING_EDIT, .addition = ActionAddition::NOT_ALLOWED});
	}
	[[nodiscard]] std::string type(const SoundDrum& drum) const {
		const auto value = deluge::instruments::classic::setting_value(drum.state(), "osc1/type");
		return value ? std::string{value->scalar_text()} : std::string{};
	}
	[[nodiscard]] std::string file(SoundDrum& drum) const {
		MultiRange* range = drum.sourceResources[0].ranges.getElement(0);
		return range != nullptr ? range->getAudioFileHolder()->filePath : std::string{};
	}
	/// @return The kit's drums, in order.
	[[nodiscard]] std::vector<const Drum*> drums() const {
		std::vector<const Drum*> all;
		for (const Drum* d : kit().drums()) {
			all.push_back(d);
		}
		return all;
	}
	/// @return The drum each of the clip's rows plays, in order.
	[[nodiscard]] std::vector<const Drum*> rows() const {
		std::vector<const Drum*> all;
		for (const NoteRow& row : f.clip->noteRows) {
			all.push_back(row.drum);
		}
		return all;
	}
	/// @return Whether every row's drum is one of the kit's.
	[[nodiscard]] bool rows_in_kit() const {
		const std::vector<const Drum*> in = drums();
		return std::ranges::all_of(rows(), [&](const Drum* d) { return d == nullptr || std::ranges::contains(in, d); });
	}
	/// @brief A drum creator's browser: its sample visit opened, its new row and drum landed in the visit's step.
	Error browser_row() {
		(void)deluge::gui::ui::open_sample_visit(ActionType::KIT_ROW_EDIT);
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::AddNoteRow add{deluge::project::ClipId{f.clip->id()}, 0, std::nullopt};
		if (deluge::edits::apply(ctx, add, deluge::gui::ui::sample_visit_step()) != Error::NONE || !add.id()) {
			return Error::UNSPECIFIED;
		}
		NoteRow* row =
		    deluge::bridge::row_at(*f.song, {.clip = deluge::project::ClipId{f.clip->id()}, .row = *add.id()});
		return row == nullptr
		           ? Error::UNSPECIFIED
				   : deluge::model::create_drum(*f.song, *f.clip, *row, false,
				                                deluge::edits::Landing{deluge::gui::ui::sample_visit_step()});
	}
	/// @brief A take's new row and drum, as the drum creator's record path makes them, in the open take visit.
	Error creator_row() {
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::VersionVisit* take = deluge::gui::ui::take_visit();
		deluge::edits::AddNoteRow add{deluge::project::ClipId{f.clip->id()}, 0, std::nullopt};
		if (take == nullptr || take->apply(ctx, add) != Error::NONE || !add.id()) {
			return Error::UNSPECIFIED;
		}
		NoteRow* row =
		    deluge::bridge::row_at(*f.song, {.clip = deluge::project::ClipId{f.clip->id()}, .row = *add.id()});
		return row == nullptr ? Error::UNSPECIFIED
		                      : deluge::model::create_drum(*f.song, *f.clip, *row, true, deluge::edits::Landing{take});
	}
};

} // namespace

// clang-format off
describe take_visit("a take visit", ${
	it("a kept take is one step after a step made during it, and its undo gives back the name and the sample", _ {
		const ViewUp view;
		TakeRig r;
		const Resident take{"SAMPLES/RECORD/REC001.WAV"};
		const std::string old_name = r.first->name();
		const std::string old_file = r.file(*r.first);
		expect(deluge::gui::ui::open_take_visit()).to_be_true();
		expect(r.name(*r.first, "REC1")).to_be_true();
		expect(r.gesture(*r.second, "sine")).to_equal(Error::NONE);
		expect(deluge::gui::shell_host::host_ports().sound_writes->attach_recording(r.slot(*r.first), 0, 0, "SAMPLES/RECORD/REC001.WAV")).to_be_true();
		deluge::gui::ui::close_take_visit(TakeVisitEnd::Kept);
		expect(steps()).to_equal(std::size_t{2});
		expect(std::pair{r.first->name(), r.file(*r.first)}).to_equal(std::pair{std::string{"REC1"}, std::string{"SAMPLES/RECORD/REC001.WAV"}});
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(std::pair{r.first->name(), r.file(*r.first)}).to_equal(std::pair{old_name, old_file});
		expect(r.type(*r.second)).to_equal(std::string{"sine"});
	});

	it("a drum creator's take row goes with a take not kept", _ {
		const ViewUp view;
		TakeRig r;
		const std::vector<const Drum*> drums = r.drums();
		const std::vector<const Drum*> rows = r.rows();
		expect(deluge::gui::ui::open_take_visit()).to_be_true();
		expect(r.creator_row()).to_equal(Error::NONE);
		expect(r.rows().size()).to_equal(rows.size() + 1);
		deluge::gui::ui::close_take_visit(TakeVisitEnd::NotKept);
		expect(std::pair{r.drums(), r.rows()}).to_equal(std::pair{drums, rows});
		expect(steps()).to_equal(std::size_t{0});
	});

	it("the pad path's drum goes with a take not kept, and the older step stays as it was", _ {
		const ViewUp view;
		TakeRig r;
		expect(r.gesture(*r.second, "sine")).to_equal(Error::NONE);
		const std::vector<const Drum*> drums = r.drums();
		const std::vector<const Drum*> rows = r.rows();
		expect(deluge::gui::ui::open_take_visit()).to_be_true();
		NoteRow& row = r.f.clip->noteRows[0];
		expect(deluge::model::create_drum(*r.f.song, *r.f.clip, row, true, deluge::edits::Landing{deluge::gui::ui::take_visit()})).to_equal(Error::NONE);
		deluge::gui::ui::close_take_visit(TakeVisitEnd::NotKept);
		expect(std::pair{r.drums(), r.rows()}).to_equal(std::pair{drums, rows});
		expect(steps()).to_equal(std::size_t{1});
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(r.type(*r.second)).not_().to_equal(std::string{"sine"});
	});

	it("a take not kept after a rename made during it leaves no row on a drum the kit does not hold", _ {
		const ViewUp view;
		TakeRig r;
		expect(deluge::gui::ui::open_take_visit()).to_be_true();
		expect(r.creator_row()).to_equal(Error::NONE);
		auto* made = static_cast<SoundDrum*>(r.f.clip->noteRows[0].drum);
		expect(made).not_().to_be_null();
		if (made != nullptr) {
			expect(r.name(*made, "KICK", bind::WriteCause::Gesture)).to_be_true();
		}
		expect(deluge::gui::ui::close_take_visit(TakeVisitEnd::NotKept)).to_equal(std::optional{deluge::edits::VisitCancel::Partly});
		expect(r.rows_in_kit()).to_be_true();
	});

	it("a take not kept after its made row went during it keeps the history, and leaves no row on a drum the kit does not hold", _ {
		const ViewUp view;
		TakeRig r;
		expect(r.gesture(*r.second, "sine")).to_equal(Error::NONE); // an older step
		expect(deluge::gui::ui::open_take_visit()).to_be_true();
		expect(r.creator_row()).to_equal(Error::NONE);
		const std::optional<deluge::project::NoteRowId> made = r.f.clip->noteRows[0].row_id();
		expect(made.has_value()).to_be_true();
		if (made) {
			// The row's delete, a step of its own: the held step's row is gone when the take is not kept
			deluge::edits::Context ctx{*r.f.song, r.f.song->project};
			deluge::edits::RemoveNoteRow remove{deluge::project::ClipId{r.f.clip->id()}, *made};
			expect(deluge::edits::apply(ctx, remove, deluge::edits::StepOpening{.type = ActionType::KIT_ROW_EDIT, .addition = ActionAddition::NOT_ALLOWED})).to_equal(Error::NONE);
		}
		expect(deluge::gui::ui::close_take_visit(TakeVisitEnd::NotKept)).to_equal(std::optional{deluge::edits::VisitCancel::Partly});
		expect(steps()).to_equal(std::size_t{2});
		expect(r.rows_in_kit()).to_be_true();
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
	});

	it("a take not kept leaves an overdub armed before it armed", _ {
		const ViewUp view;
		TakeRig r;
		playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
		const auto armed = deluge::gui::shell_host::session_edits().pending_overdub(deluge::project::ClipAddress{.clip_id = r.f.clip->id()}, 1, false);
		expect(armed.has_value()).to_be_true();
		expect(deluge::gui::ui::open_take_visit()).to_be_true();
		expect(r.creator_row()).to_equal(Error::NONE);
		deluge::gui::ui::close_take_visit(TakeVisitEnd::NotKept);
		expect(r.f.song->hasAnyPendingNextOverdubs()).to_be_true();
		playbackHandler.endPlayback();
	});

	it("a take whose row went during it does not attach, and ends not kept", _ {
		const ViewUp view;
		TakeRig r;
		const Resident take{"SAMPLES/RECORD/REC002.WAV"};
		const SlotAddress gone = r.slot(*r.first);
		expect(deluge::gui::ui::open_take_visit()).to_be_true();
		deluge::edits::Context ctx{*r.f.song, r.f.song->project};
		// The kit row delete's step: the rows that play the drum let go of it, then its row goes
		Action* step = nullptr;
		const deluge::edits::StepOpening opening{.type = ActionType::KIT_ROW_EDIT, .addition = ActionAddition::NOT_ALLOWED};
		for (NoteRow& row : r.f.clip->noteRows) {
			if (row.drum == r.first && row.row_id()) {
				deluge::edits::SetNoteRowKitRow unlink{deluge::project::ClipId{r.f.clip->id()}, *row.row_id(), std::nullopt};
				expect(step == nullptr ? deluge::edits::apply(ctx, unlink, opening, &step) : deluge::edits::apply(ctx, unlink, step)).to_equal(Error::NONE);
			}
		}
		deluge::edits::RemoveKitRow remove{deluge::project::TrackId{*r.kit().id()}, deluge::project::KitRowId{gone.id}};
		expect(deluge::edits::apply(ctx, remove, step)).to_equal(Error::NONE);
		expect(deluge::gui::shell_host::host_ports().sound_writes->attach_recording(gone, 0, 0, "SAMPLES/RECORD/REC002.WAV")).to_be_false();
		deluge::gui::ui::close_take_visit(TakeVisitEnd::NotKept);
		expect(deluge::gui::ui::take_running()).to_be_false();
		expect(steps()).to_equal(std::size_t{1});
	});

	it("a creator's browser row and what it landed go with a take not kept after RECORD", _ {
		const ViewUp view;
		TakeRig r;
		const std::vector<const Drum*> drums = r.drums();
		const std::vector<const Drum*> rows = r.rows();
		expect(r.browser_row()).to_equal(Error::NONE);
		expect(steps()).to_equal(std::size_t{1});
		expect(deluge::gui::ui::close_sample_visit(deluge::gui::ui::SampleVisitEnd::ToTake)).to_be_false();
		expect(deluge::gui::ui::open_take_visit()).to_be_true();
		expect(steps()).to_equal(std::size_t{0});
		deluge::gui::ui::close_take_visit(TakeVisitEnd::NotKept);
		expect(std::pair{r.drums(), r.rows()}).to_equal(std::pair{drums, rows});
		expect(steps()).to_equal(std::size_t{0});
	});

	it("a kept take after RECORD is one step with the browser's row, and one undo puts back what was before the browser", _ {
		const ViewUp view;
		TakeRig r;
		const Resident take{"SAMPLES/RECORD/REC003.WAV"};
		const std::vector<const Drum*> drums = r.drums();
		const std::vector<const Drum*> rows = r.rows();
		const std::string old_file = r.file(*r.first);
		expect(r.browser_row()).to_equal(Error::NONE);
		(void)deluge::gui::ui::close_sample_visit(deluge::gui::ui::SampleVisitEnd::ToTake);
		expect(deluge::gui::ui::open_take_visit()).to_be_true();
		expect(deluge::gui::shell_host::host_ports().sound_writes->attach_recording(r.slot(*r.first), 0, 0, "SAMPLES/RECORD/REC003.WAV")).to_be_true();
		deluge::gui::ui::close_take_visit(TakeVisitEnd::Kept);
		expect(steps()).to_equal(std::size_t{1});
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(std::pair{r.drums(), r.rows()}).to_equal(std::pair{drums, rows});
		expect(r.file(*r.first)).to_equal(old_file);
	});

	it("RECORD's visit with no take following stands as Left leaves it", _ {
		const ViewUp view;
		TakeRig r;
		expect(r.browser_row()).to_equal(Error::NONE);
		(void)deluge::gui::ui::close_sample_visit(deluge::gui::ui::SampleVisitEnd::ToTake);
		deluge::gui::ui::close_take_visit(TakeVisitEnd::NotKept); // the recorder refused: no take visit opened
		expect(std::pair{steps(), actionLogger.preview_open()}).to_equal(std::pair{std::size_t{1}, false});
	});

	it("a take's creator on a row of no current kit clip closes the take's visit", _ {
		const ViewUp view;
		TakeRig r;
		expect(deluge::gui::ui::open_take_visit()).to_be_true();
		const deluge::project::NoteRowAddress nowhere{.clip = deluge::project::ClipId{0xFFFF'FFF0u}};
		expect(deluge::gui::shell_host::enter_drum_creator(nowhere, true)).to_equal(Error::NO_ERROR_BUT_GET_OUT);
		expect(deluge::gui::ui::take_running()).to_be_false();
	});

	it("undo is refused while a take runs", _ {
		const ViewUp view;
		TakeRig r;
		expect(actionLogger.allowedToDoReversion()).to_be_true();
		expect(deluge::gui::ui::open_take_visit()).to_be_true();
		expect(actionLogger.allowedToDoReversion()).to_be_false();
		deluge::gui::ui::close_take_visit(TakeVisitEnd::NotKept);
		expect(actionLogger.allowedToDoReversion()).to_be_true();
	});
});
// clang-format on

DELUGE_SPEC(take_visit_spec, take_visit)
