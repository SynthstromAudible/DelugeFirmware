/// @file
/// @brief A kit row's new sound: the preset load browser over a kit row, from the clip's view. What a visit lands is
///        one undo step once it commits and nothing once it is cancelled, every clip row on the row's drum follows it,
///        and the undo gives the row its old sound back, rebuilt from its records.

#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/clip_edits.h"
#include "gui/ui/shell_host/guest_scenes.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/lister.h"
#include "gui/ui/shell_host/preset_load_port.h"
#include "gui/ui/shell_host_ui.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_root.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/clip_writes.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/edits/clip_edits.h"
#include "model/edits/edit.h"
#include "model/edits/kit_row_edits.h"
#include "model/edits/reversible_edit.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound_drum.h"
#include "project/doc_drum.h"
#include "project/drum_type.h"
#include "project/note_address.h"
#include "project/topology/ids.h"
#include "storage/load/instrument_load.h"
#include "support/preset_card.h"
#include "support/song_fixture.h"
#include "ui/scenes/bind/ports/clip_edits.h"
#include "ui/scenes/bind/ports/lister.h"
#include "ui/scenes/bind/ports/preset_load.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/preset_load/preset_load_scene.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace spec = deluge::ui::scenes::spec;
namespace bind = deluge::ui::scenes::bind;
namespace project = deluge::project;

namespace {

/// @return The undo steps the history holds.
int32_t undo_steps() {
	int32_t steps = 0;
	for (const Action* step = actionLogger.firstAction[BEFORE]; step != nullptr; step = step->nextAction) {
		++steps;
	}
	return steps;
}

bool undo() {
	return actionLogger.revert(BEFORE, false, false);
}

bool redo() {
	return actionLogger.revert(AFTER, false, false);
}

/// @brief Runs the instrument load's job until nothing is in flight.
void run_out() {
	for (int32_t i = 0; i < 20000 && deluge::storage::load::instrumentLoad.inFlight(); ++i) {
		deluge::storage::load::instrumentLoad.routine();
	}
}

/// @brief A visit to the preset load browser over the bottom row of a kit with two sound drums, from the clip's view,
///        with no history.
struct RowVisit {
	spec::SongFixture song = spec::make_kit_song();
	Song* const saved = currentSong;
	inline static bind::FolderListing listing; ///< SYNTHS, as the browser holds it
	bind::PresetLoad& port = deluge::gui::shell_host::preset_load();
	project::NoteRowId row{}; ///< The clip row the visit loads into.
	uint32_t old_id{};        ///< Its drum's id when the visit began.

	explicit RowVisit(bool second_clip = false) {
		spec::write_load_presets();
		SoundDrum* const drum = spec::add_drum<SoundDrum>(song);
		(void)spec::add_drum<SoundDrum>(song);
		spec::activate(song);
		spec::make_current(song.song);
		setRootUILowLevel(&instrumentClipRootView()); // an undo step opens only on a root view
		if (second_clip) {
			deluge::edits::Context ctx{*currentSong, currentSong->project};
			deluge::edits::AddClip copy{project::TrackId{song.instrument->id().value_or(0)},
			                            deluge::model::ClipList::SESSION, 1, project::ClipId{song.clip->id()}};
			(void)deluge::edits::apply(ctx, copy, nullptr);
		}
		actionLogger.deleteAllLogs();
		int32_t index = 0;
		NoteRow* const on = song.clip->getNoteRowForDrum(drum, &index);
		row = on != nullptr ? on->row_id().value_or(project::NoteRowId{}) : project::NoteRowId{};
		old_id = drum->id().value_or(0);
		if (on != nullptr) {
			deluge::gui::shell_host::bind_preset_load_kit_row(song.instrument, song.clip, drum, *on);
		}
	}
	~RowVisit() {
		run_out();
		port.show_listing(nullptr);
		nullifyUIs();
		spec::make_current(saved);
	}
	RowVisit(const RowVisit&) = delete;
	RowVisit& operator=(const RowVisit&) = delete;

	/// @brief The visit opens on SYNTHS.
	void open() {
		port.begin();
		bind::Lister& lister = deluge::gui::shell_host::lister();
		lister.request(bind::ListingSpec{.path = "SYNTHS", .song_instruments = bind::SongInstruments::NONE});
		listing = lister.poll() == bind::ListerPoll::Landed ? lister.take() : bind::FolderListing{};
		port.show_listing(&listing);
	}

	/// @brief The browser's listing of SYNTHS, for a visit the clip view's port opened.
	void list() {
		bind::Lister& lister = deluge::gui::shell_host::lister();
		lister.request(bind::ListingSpec{.path = "SYNTHS", .song_instruments = bind::SongInstruments::NONE});
		listing = lister.poll() == bind::ListerPoll::Landed ? lister.take() : bind::FolderListing{};
	}

	/// @return The clip's address, for the clip view's port.
	[[nodiscard]] project::ClipAddress clip_address() const { return {.clip_id = song.clip->id()}; }

	/// @return How many rows the clip has.
	[[nodiscard]] int64_t clip_rows() const { return std::ranges::distance(song.clip->noteRows); }

	/// @return The target of the listed entry @p name (without its extension).
	[[nodiscard]] static bind::LoadTarget at(std::string_view name) {
		bind::LoadTarget target{.name = std::string{name}, .dir = "SYNTHS"};
		for (std::size_t i = 0; i < listing.size(); ++i) {
			const bind::ListingEntry e = *listing.at(i);
			if (e.name == name || e.name == std::string{name} + ".XML") {
				target.entry = bind::LoadEntry{.name = std::string{e.name},
				                               .folder = e.folder,
				                               .maybe_on_card = e.maybe_on_card,
				                               .instrument = e.instrument};
			}
		}
		return target;
	}

	/// @brief The scroll lands on @p name, and its load settles.
	void land(std::string_view name) {
		(void)port.scroll_load(at(name));
		run_out();
		(void)port.take_outcome();
	}

	/// @brief The visit commits on @p name, and the browser closes.
	void commit(std::string_view name) {
		port.commit(at(name));
		run_out();
		(void)port.take_outcome();
		port.end();
		to_clip_view();
	}

	/// @brief The browser, when the clip view's port opened it, closes onto the clip view, where a step undoes.
	static void to_clip_view() {
		nullifyUIs();
		setRootUILowLevel(&instrumentClipRootView());
	}

	/// @brief The visit is cancelled, the browser on @p name.
	void revert(std::string_view name) {
		port.revert(at(name));
		run_out();
		(void)port.take_outcome();
	}

	/// @return The drum id of the visit's row (on @p clip, a copy of the fixture's clip, the row in the same place);
	///         0 for none.
	[[nodiscard]] uint32_t drum_id(const InstrumentClip* clip = nullptr) const {
		for (int32_t i = 0; i < std::ssize(song.clip->noteRows); ++i) {
			if (song.clip->noteRows[i].row_id() != row) {
				continue;
			}
			const InstrumentClip* const on = clip != nullptr ? clip : song.clip;
			const Drum* const drum = i < std::ssize(on->noteRows) ? on->noteRows[i].drum : nullptr;
			return drum != nullptr ? drum->id().value_or(0) : 0;
		}
		return 0;
	}

	/// @return The kit.
	[[nodiscard]] Kit& kit() const { return *static_cast<Kit*>(song.instrument); }

	/// @brief A step of its own from the clip's view: a gate drum's row at the kit's top.
	Error other_step() const {
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		deluge::edits::AddKitRow add{project::TrackId{kit().id().value_or(0)}, 99,
		                             project::DocDrum::with_identity({.drum_type = project::DrumType::GATE})};
		return deluge::edits::apply(
		    ctx, add,
		    deluge::edits::StepOpening{.type = ActionType::KIT_ROW_EDIT, .addition = ActionAddition::NOT_ALLOWED});
	}
};

/// @return The second session clip.
InstrumentClip* second_clip() {
	return static_cast<InstrumentClip*>(currentSong->live.clips.session_clips[1]);
}

} // namespace

// clang-format off
describe kit_row_sound("a kit row's sound", ${
	it("a swap and its commit are one step, and the undo gives the row its old sound", _ {
		RowVisit visit;
		const int32_t steps = undo_steps();
		visit.open();
		visit.land("SYNT001");
		visit.commit("SYNT001");
		const uint32_t new_id = visit.drum_id();
		expect(undo_steps()).to_equal(steps + 1);
		expect(new_id).not_().to_equal(visit.old_id);
		expect(undo()).to_be_true();
		expect(visit.drum_id()).to_equal(visit.old_id);
		expect(redo()).to_be_true();
		expect(visit.drum_id()).to_equal(new_id);
	});

	it("a cancel after three scroll-loads gives back the row's sound, no step and the redo", _ {
		RowVisit visit;
		expect(visit.other_step()).to_equal(Error::NONE);
		expect(undo()).to_be_true();
		const int32_t steps = undo_steps();
		visit.open();
		for (const std::string_view name : {"SYNT001", "SYNT002", "BASS"}) {
			visit.land(name);
		}
		expect(visit.drum_id()).not_().to_equal(visit.old_id);
		visit.revert("BASS");
		expect(visit.drum_id()).to_equal(visit.old_id);
		expect(undo_steps()).to_equal(steps);
		expect(actionLogger.firstAction[AFTER]).not_().to_be_null();
	});

	it("a commit after three scroll-loads keeps none of the drums scrolled past", _ {
		RowVisit visit;
		const std::size_t records = currentSong->project.drum_structure.by_id.size();
		visit.open();
		for (const std::string_view name : {"SYNT001", "SYNT002", "BASS"}) {
			visit.land(name);
		}
		visit.commit("BASS");
		AudioEngine::awaitRetired();
		// The row's old drum, which the step holds, and the one it lands on: nothing of SYNT001 or SYNT002
		expect(currentSong->project.drum_structure.by_id.size()).to_equal(records + 1);
		expect(undo()).to_be_true();
		expect(visit.drum_id()).to_equal(visit.old_id);
		expect(redo()).to_be_true();
		expect(currentSong->project.drum_structure.by_id.size()).to_equal(records + 1);
	});

	it("a step holding a swapped-out drum counts its param managers with its record", _ {
		RowVisit visit;
		visit.open();
		visit.land("SYNT001");
		visit.commit("SYNT001");
		const project::KitRowId old_row{visit.old_id};
		const project::OwnerId owner = project::OwnerId::drum(visit.old_id);
		expect(currentSong->project.backed_params.holds_owner(owner)).to_be_true();
		const project::DocDrum* record = currentSong->project.drum_structure.find(visit.old_id);
		expect(record).not_().to_be_null();
		const std::size_t record_alone = sizeof(*record) + record->heap_bytes();
		expect(currentSong->live.drum_hibernation.record_bytes(*currentSong, old_row)).to_be_greater_than(record_alone);
	});

	it("a swap moves every clip's row on the drum, and its undo moves them back", _ {
		RowVisit visit{true};
		expect(visit.drum_id(second_clip())).to_equal(visit.old_id);
		visit.open();
		visit.land("SYNT001");
		visit.commit("SYNT001");
		const uint32_t new_id = visit.drum_id();
		expect(new_id).not_().to_equal(visit.old_id);
		expect(visit.drum_id(second_clip())).to_equal(new_id);
		expect(undo()).to_be_true();
		expect(visit.drum_id()).to_equal(visit.old_id);
		expect(visit.drum_id(second_clip())).to_equal(visit.old_id);
	});

	it("the undo of a committed swap rebuilds the old drum, which nothing kept alive", _ {
		RowVisit visit;
		visit.open();
		visit.land("SYNT001");
		visit.commit("SYNT001");
		const project::KitRowId old_row{visit.old_id};
		AudioEngine::awaitRetired();
		expect(visit.kit().drumWithId(visit.old_id)).to_be_null();
		expect(currentSong->live.drum_hibernation.holds(old_row)).to_be_false();
		expect(undo()).to_be_true();
		expect(visit.drum_id()).to_equal(visit.old_id);
		expect(visit.kit().drumWithId(visit.old_id)).not_().to_be_null();
	});

	it("older steps survive a kit row's sound visit", _ {
		RowVisit visit;
		expect(visit.other_step()).to_equal(Error::NONE);
		const int64_t drums_before = std::ranges::distance(visit.kit().drums());
		visit.open();
		visit.land("SYNT001");
		visit.commit("SYNT001");
		expect(undo()).to_be_true(); // the visit
		expect(visit.drum_id()).to_equal(visit.old_id);
		expect(undo()).to_be_true(); // the gate row
		expect(std::ranges::distance(visit.kit().drums())).to_equal(drums_before - 1);
	});

	it("a history wipe during a kit row's visit leaves its row on a drum the kit holds", _ {
		RowVisit visit;
		visit.open();
		visit.land("SYNT001");
		actionLogger.deleteAllLogs();
		visit.revert("SYNT001");
		for (const NoteRow& r : visit.song.clip->noteRows) {
			if (r.drum != nullptr && r.drum->id()) {
				expect(currentSong->live.drum_hibernation.holds(project::KitRowId{*r.drum->id()})).to_be_false();
			}
		}
		const uint32_t now = visit.drum_id();
		expect(now).not_().to_equal(0U);
		expect(visit.kit().drumWithId(now)).not_().to_be_null();
		// The wipe let go of what the visit landed, so the cancel put nothing back: the row keeps the landed drum, and
		// no step is left to keep the old one
		expect(now).not_().to_equal(visit.old_id);
		expect(currentSong->live.drum_hibernation.holds(project::KitRowId{visit.old_id})).to_be_false();
		expect(actionLogger.preview_open()).to_be_false();
	});

	it("a new row for a sound keeps the history, and a cancel takes the row away", _ {
		RowVisit visit;
		currentSong->setCurrentClip(visit.song.clip);
		expect(visit.other_step()).to_equal(Error::NONE);
		const Action* const newest = actionLogger.firstAction[BEFORE];
		const int32_t steps = undo_steps();
		const int64_t rows = visit.clip_rows();
		const auto made = deluge::gui::shell_host::clip_edits().create_drum_row(visit.clip_address(), bind::KitRowEnd::Highest, project::DrumType::SOUND);
		expect(made.value_or(std::nullopt).has_value()).to_be_true();
		expect(visit.clip_rows()).to_equal(rows + 1);
		visit.list();
		visit.revert("SYNT001");
		expect(visit.clip_rows()).to_equal(rows);
		expect(undo_steps()).to_equal(steps);
		expect(actionLogger.firstAction[BEFORE]).to_equal(newest);
	});

	it("a new row for a sound whose browser cannot open leaves no row and no visit open", _ {
		RowVisit visit;
		currentSong->setCurrentClip(visit.song.clip);
		const int32_t steps = undo_steps();
		const int64_t rows = visit.clip_rows();
		// The guest up with its stack full: the browser's scene cannot go on it
		deluge::ui::scenes::menu::MenuContext ctx{};
		ctx.ports = deluge::gui::shell_host::host_ports();
		deluge::ui::scenes::preset_load::preset_load_scene().open(ctx);
		expect(deluge::gui::shell_host::open_guest_scene({.kind = deluge::ui::scenes::preset_load::kPresetLoadSceneKind, .arg = 0})).to_be_true();
		while (shellHostUI.shell().stack().push({.kind = deluge::ui::scenes::preset_load::kPresetLoadSceneKind, .arg = 0})) {}
		const auto made = deluge::gui::shell_host::clip_edits().create_drum_row(visit.clip_address(), bind::KitRowEnd::Highest, project::DrumType::SOUND);
		expect(made.has_value()).to_be_false();
		expect(actionLogger.preview_open()).to_be_false();
		expect(visit.clip_rows()).to_equal(rows);
		expect(undo_steps()).to_equal(steps);
		shellHostUI.shell().stack().pop_to_root();
		RowVisit::to_clip_view();
	});

	it("a new row's chosen sound is one step with its row", _ {
		RowVisit visit;
		currentSong->setCurrentClip(visit.song.clip);
		const int32_t steps = undo_steps();
		const int64_t rows = visit.clip_rows();
		(void)deluge::gui::shell_host::clip_edits().create_drum_row(visit.clip_address(), bind::KitRowEnd::Highest, project::DrumType::SOUND);
		visit.list();
		visit.land("SYNT001");
		visit.commit("SYNT001");
		expect(visit.clip_rows()).to_equal(rows + 1);
		expect(undo_steps()).to_equal(steps + 1);
		expect(undo()).to_be_true();
		expect(visit.clip_rows()).to_equal(rows);
	});

	it("a row's new sound keeps older steps", _ {
		RowVisit visit;
		currentSong->setCurrentClip(visit.song.clip);
		expect(visit.other_step()).to_equal(Error::NONE);
		const project::NoteRowAddress at{.clip = project::ClipId{visit.song.clip->id()}, .row = visit.row};
		expect(deluge::gui::shell_host::clip_edits().create_drum(at, project::DrumType::SOUND).value_or(false)).to_be_true();
		visit.list();
		visit.land("SYNT001");
		visit.commit("SYNT001");
		expect(visit.drum_id()).not_().to_equal(visit.old_id);
		expect(undo()).to_be_true(); // the visit
		expect(visit.drum_id()).to_equal(visit.old_id);
		expect(undo()).to_be_true(); // the gate row
	});
});
// clang-format on

DELUGE_SPEC(kit_row_sound_spec, kit_row_sound)
