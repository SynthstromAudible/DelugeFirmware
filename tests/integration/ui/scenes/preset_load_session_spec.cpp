/// @file
/// @brief The preset browse session on its own: where a visit lands on opening each type, which type changes it
///        allows, what each load decides before it reads the card, a clone's name, and a revert that does nothing.
///        On `tests/fixtures/card-preset-load.card`.

#include "definitions_cxx.hpp"
#include "model/project_bridge/param_held.h"
#include "support/popup_capture.h"
#include "support/preset_card.h"
#include "support/song_fixture.h"

#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "processing/sound/sound_instrument.h"
#include "storage/load/instrument_load.h"
#include "storage/load/preset_load_session.h"
#include "storage/storage_manager.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <string_view>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

namespace fx = deluge::ui::scenes::spec;
using deluge::storage::load::InstrumentLoadDecision;
using deluge::storage::load::InstrumentLoadRequest;
using deluge::storage::load::presetLoadSession;

/// @brief The names a fake listing holds, for a clone's name search.
constexpr std::array kListed{std::string_view{"BASS"}, std::string_view{"BASS_2"}, std::string_view{"BASS_3.XML"},
                             std::string_view{"SYNT001"}};

bool listed(std::string_view name) {
	return std::ranges::any_of(kListed, [&](std::string_view l) {
		return l == name || (l.starts_with(name) && l.size() > name.size() && l[name.size()] == '.');
	});
}

/// @brief A synth song on SYNTHS/SYNT000, bound to the session for loading a synth, current for the example.
struct Scope {
	fx::SongFixture song = fx::make_synth_song();
	Song* const saved = currentSong;
	Scope() {
		song.instrument->name = "SYNT000";
		song.instrument->dirPath = "SYNTHS";
		fx::activate(song);
		fx::make_current(song.song);
		presetLoadSession.bindInstrument(OutputType::SYNTH, song.instrument, song.clip);
		presetLoadSession.setHooks({.nameListed = &listed});
		presetLoadSession.begin(false);
	}
	~Scope() {
		presetLoadSession.setHooks({});
		fx::make_current(saved);
	}
	Scope(const Scope&) = delete;
	Scope& operator=(const Scope&) = delete;

	/// @return A browse request for @p name, an entry of SYNTHS, standing for @p existing in the song.
	[[nodiscard]] static InstrumentLoadRequest browse(const std::string& name, Instrument* existing = nullptr) {
		return {.target = {.hasFile = true,
		                   .existingInstrument = existing,
		                   .path = "SYNTHS/" + name + ".XML",
		                   .name = name,
		                   .dirPath = "SYNTHS"}};
	}
};

} // namespace

// clang-format off
describe preset_load_session("the preset browse session", $ {
	it("lands on the instrument's own preset for its own type, and in the type's default folder for another", _ {
		Scope scope;
		const deluge::storage::load::PresetOpening own = presetLoadSession.opening(OutputType::SYNTH);
		expect(own.dir).to_equal(std::string{"SYNTHS"});
		expect(own.search_name).to_equal(std::string{"SYNT000.XML"});
		expect(own.entered).to_equal(std::string{});
		const deluge::storage::load::PresetOpening kit = presetLoadSession.opening(OutputType::KIT);
		expect(kit.dir).to_equal(std::string{"KITS"});
		expect(kit.search_name).to_equal(std::string{});
	});

	it("lands on the clip's backed-up preset for another type, typed in", _ {
		Scope scope;
		scope.song.clip->backedUpInstrumentName[static_cast<size_t>(OutputType::KIT)] = "KIT001";
		scope.song.clip->backedUpInstrumentDirPath[static_cast<size_t>(OutputType::KIT)] = "KITS";
		const deluge::storage::load::PresetOpening kit = presetLoadSession.opening(OutputType::KIT);
		expect(kit.dir).to_equal(std::string{"KITS"});
		expect(kit.search_name).to_equal(std::string{"KIT001.XML"});
		expect(kit.entered).to_equal(std::string{"KIT001"});
	});

	it("changes to or from a kit only while the clip and instrument are empty, and never to the type it has", _ {
		Scope scope;
		expect(presetLoadSession.canChangeType(OutputType::SYNTH)).to_be_false();
		expect(presetLoadSession.canChangeType(OutputType::MIDI_OUT)).to_be_true();
		expect(presetLoadSession.canChangeType(OutputType::KIT)).to_be_true();
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, scope.song.song, scope.song.clip);
		NoteRow* const row = scope.song.clip->getOrCreateNoteRowForYNote(60, stack)->getNoteRow();
		(void)row->write_notes().insert_at(0);
		row->write_notes()[0].length = 24;
		expect(presetLoadSession.canChangeType(OutputType::KIT)).to_be_false();
		expect(presetLoadSession.canChangeType(OutputType::MIDI_OUT)).to_be_true();
	});

	it("says the clip is not empty when a clip with notes is refused a change to a kit, and says nothing when it is let", _ {
		Scope scope;
		deluge::ui::scenes::spec::PopupCapture popups;
		expect(presetLoadSession.canChangeType(OutputType::KIT)).to_equal(true);
		expect(popups.seen_text()).to_equal(std::string{});
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, scope.song.song, scope.song.clip);
		NoteRow* const row = scope.song.clip->getOrCreateNoteRowForYNote(60, stack)->getNoteRow();
		(void)row->write_notes().insert_at(0);
		row->write_notes()[0].length = 24;
		expect(presetLoadSession.canChangeType(OutputType::KIT)).to_equal(false);
		expect(popups.seen_text()).to_equal(std::string{"popup: Clip not empty\n"});
	});

	it("decides nothing to load for no entry (FILE NOT FOUND), a folder, or the instrument already in place", _ {
		Scope scope;
		InstrumentLoadRequest none{};
		InstrumentLoadDecision d = presetLoadSession.decide(none);
		expect(d.done).to_be_true();
		expect(static_cast<int>(d.error)).to_equal(static_cast<int>(Error::FILE_NOT_FOUND));
		InstrumentLoadRequest folder = Scope::browse("LEADS");
		folder.target.isFolder = true;
		d = presetLoadSession.decide(folder);
		expect(d.done).to_be_true();
		expect(static_cast<int>(d.error)).to_equal(static_cast<int>(Error::NONE));
		d = presetLoadSession.decide(Scope::browse("SYNT000", scope.song.instrument));
		expect(d.done).to_be_true();
		expect(static_cast<int>(d.error)).to_equal(static_cast<int>(Error::NONE));
	});

	it("refuses a preset another track plays (USED) and reads one nobody holds off the card, replacing the whole instrument", _ {
		Scope scope;
		SoundInstrument* const other = fx::add_session_synth(scope.song, "SYNT001");
		InstrumentLoadDecision d = presetLoadSession.decide(Scope::browse("SYNT001", other));
		expect(d.done).to_be_true();
		expect(static_cast<int>(d.error)).to_equal(static_cast<int>(Error::PRESET_IN_USE));
		d = presetLoadSession.decide(Scope::browse("SYNT002"));
		expect(d.done).to_be_false();
		expect(d.reuse).to_equal(static_cast<Instrument*>(nullptr));
		expect(d.shouldReplaceWhole).to_be_true();
		expect(d.needToAdd).to_be_true();
	});

	it("refuses a preset a track with no active clip holds when the visit opened over the song view, and reuses it from a clip screen", _ {
		Scope scope;
		SoundInstrument* const other = fx::add_session_synth(scope.song, "SYNT001");
		for (Clip* const clip : scope.song.song->live.clips.session_clips) {
			if (clip->output == other) {
				clip->activeIfNoSolo = false;
			}
		}
		presetLoadSession.begin(true);
		InstrumentLoadDecision d = presetLoadSession.decide(Scope::browse("SYNT001", other));
		expect(d.done).to_equal(true);
		expect(static_cast<int>(d.error)).to_equal(static_cast<int>(Error::PRESET_IN_USE));
		presetLoadSession.begin(false);
		d = presetLoadSession.decide(Scope::browse("SYNT001", other));
		expect(d.done).to_equal(false);
		expect(d.reuse).to_equal(static_cast<Instrument*>(other));
	});

	it("wakes a hibernating instrument rather than reading its file", _ {
		Scope scope;
		ParamManagerForTimeline params;
		auto* sleeper = static_cast<SoundInstrument*>(StorageManager::createNewInstrument(OutputType::SYNTH, &params));
		sleeper->dirPath = "SYNTHS";
		sleeper->name = "SYNT001";
		sleeper->setupAsDefaultSynth(&params);
		deluge::bridge::hold_params(sleeper, nullptr, &params, true);
		scope.song.song->addOutput(sleeper);
		scope.song.song->moveInstrumentToHibernationList(sleeper);
		const InstrumentLoadDecision d = presetLoadSession.decide(Scope::browse("SYNT001", sleeper));
		expect(d.done).to_be_false();
		expect(d.reuse).to_equal(static_cast<Instrument*>(sleeper));
		expect(d.wasHibernating).to_be_true();
		expect(d.needToAdd).to_be_true();
	});

	it("names a clone after the next variation the folder does not hold: NAME 2, or one past a number", _ {
		Scope scope;
		InstrumentLoadRequest clone = Scope::browse("SYNT001");
		clone.clone = true;
		expect(presetLoadSession.decide(clone).clonedName).to_equal(std::string{"SYNT001 2"});
		clone.target.name = "BASS_2";
		expect(presetLoadSession.decide(clone).clonedName).to_equal(std::string{"BASS_4"});
		clone.target.name = "LEAD 7";
		expect(presetLoadSession.decide(clone).clonedName).to_equal(std::string{"LEAD 8"});
	});

	it("puts nothing back when the visit has changed nothing", _ {
		Scope scope;
		presetLoadSession.revert();
		expect(scope.song.clip->output).to_equal(static_cast<Output*>(scope.song.instrument));
		expect(deluge::storage::load::instrumentLoad.inFlight()).to_be_false();
	});
});
// clang-format on

DELUGE_SPEC(preset_load_session_spec, preset_load_session)
