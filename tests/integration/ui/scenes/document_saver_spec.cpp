/// @file
/// @brief The document saver on its own: one save at a time, a job's pre-write refusal, a taken name, an overwrite
///        through its temp file, and the counters gates read; then what each job kind does once its document lands.
///        On `tests/fixtures/card-preset-browsers.card`, with the card written for real.

#include "app/hosts.h"
#include "base/notify/outcome.h"
#include "definitions_cxx.hpp"
#include "gui/l10n/l10n.h"
#include "gui/l10n/strings.h"
#include "io/file.hpp"
#include "model/project_bridge/param_held.h"
#include "ports/view.h"
#include "storage/save_dispatch.h"
#include "support/outcome_capture.h"
#include "support/popup_capture.h"
#include "support/root_view_is.h"
#include "support/song_fixture.h"

#include "model/instrument/midi_instrument.h"
#include "model/song/song.h"
#include "ports/instrument_clip_view.h"
#include "processing/sound/sound_drum.h"
#include "storage/save/document_saver.h"
#include "storage/storage_manager.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <variant>
#include <vector>

#include "storage/save/document_jobs.h"

#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

using deluge::storage::save::DocumentSaveEvent;
using deluge::storage::save::documentSaver;

namespace {

namespace fx = deluge::ui::scenes::spec;
using deluge::ui::scenes::spec::PopupCapture;
using deluge::ui::scenes::spec::PopupEvent;

std::vector<DocumentSaveEvent> g_events;

void heard(DocumentSaveEvent event, const deluge::storage::SaveRequest& /*request*/) {
	g_events.push_back(event);
}

/// @return A request to save the current synth as `SYNTHS/<name>.XML`.
deluge::storage::SaveRequest request_for(const std::string& name, bool may_overwrite) {
	return {.mayOverwrite = may_overwrite,
	        .collectingSamples = false,
	        .filePath = "SYNTHS/" + name + ".XML",
	        .enteredText = name,
	        .dirPath = "SYNTHS"};
}

/// @return Whether @p path is on the card.
bool on_card(const char* path) {
	return StorageManager::fileExists(path).value_or(false);
}

/// @brief Run the save until it ends, as the save job would, then present what it reported, as the shell's next tick
///        would.
void run_out() {
	for (int32_t i = 0; i < 10000 && documentSaver.inFlight(); ++i) {
		documentSaver.routine();
	}
	uitest::present_outcomes();
}

/// @brief A synth song, current for the example; the synth is BASS in SYNTHS.
struct Scope {
	fx::SongFixture song = fx::make_synth_song();
	Song* const saved = currentSong;
	Scope() {
		song.instrument->name = "BASS";
		song.instrument->dirPath = "SYNTHS";
		fx::make_current(song.song);
		g_events.clear();
	}
	~Scope() { fx::make_current(saved); }

	/// @return The current synth's preset job.
	[[nodiscard]] deluge::storage::save::DocumentJob synth_job() const {
		return {.kind = deluge::storage::save::DocumentKind::InstrumentPreset,
		        .output_type = OutputType::SYNTH,
		        .instrument = song.instrument,
		        .clip = song.clip};
	}

	/// @brief A second synth in SYNTHS named @p name: a slot the song holds.
	void add_synth(const std::string& name) { (void)fx::add_session_synth(song, name); }
	Scope(const Scope&) = delete;
	Scope& operator=(const Scope&) = delete;
};

} // namespace

// clang-format off
describe document_saver("the document saver", $ {
	it("saves one document at a time: a second save while one runs is refused, and nothing is promised", _ {
		Scope scope;
		expect(documentSaver.beginSave(request_for("ONE", false), scope.synth_job(), &heard)).to_be_true();
		expect(documentSaver.inFlight()).to_be_true();
		expect(documentSaver.beginSave(request_for("TWO", false), scope.synth_job(), &heard)).to_be_false();
		run_out();
		expect(documentSaver.inFlight()).to_be_false();
		expect(g_events.size()).to_equal(std::size_t{1});
		expect(static_cast<int>(g_events.at(0))).to_equal(static_cast<int>(DocumentSaveEvent::Saved));
		expect(on_card("SYNTHS/ONE.XML")).to_be_true();
		expect(on_card("SYNTHS/TWO.XML")).to_be_false();
	});

	it("counts a written, verified document, and where it wrote it", _ {
		Scope scope;
		const int32_t completed = documentSaver.savesCompleted();
		const int32_t verified = documentSaver.savesVerified();
		expect(documentSaver.beginSave(request_for("COUNTED", false), scope.synth_job(), &heard)).to_be_true();
		run_out();
		expect(documentSaver.savesCompleted()).to_equal(completed + 1);
		expect(documentSaver.savesVerified()).to_equal(verified + 1);
		expect(documentSaver.writePath()).to_equal(std::string{"SYNTHS/COUNTED.XML"});
	});

	it("refuses before building anything when the job's check refuses: another synth in the song holds the slot", _ {
		Scope scope;
		scope.add_synth("HELD");
		const int32_t completed = documentSaver.savesCompleted();
		expect(documentSaver.beginSave(request_for("HELD", false), scope.synth_job(), &heard)).to_be_true();
		expect(documentSaver.inFlight()).to_be_false();
		expect(g_events.size()).to_equal(std::size_t{1});
		expect(static_cast<int>(g_events.at(0))).to_equal(static_cast<int>(DocumentSaveEvent::Refused));
		expect(documentSaver.savesCompleted()).to_equal(completed);
		expect(on_card("SYNTHS/HELD.XML")).to_be_false();
	});

	it("answers a taken name with Exists, writing nothing, and replaces it through a temp file when allowed", _ {
		Scope scope;
		const int32_t completed = documentSaver.savesCompleted();
		expect(documentSaver.beginSave(request_for("SYNT004", false), scope.synth_job(), &heard)).to_be_true();
		run_out();
		expect(g_events.size()).to_equal(std::size_t{1});
		expect(static_cast<int>(g_events.at(0))).to_equal(static_cast<int>(DocumentSaveEvent::Exists));
		expect(documentSaver.savesCompleted()).to_equal(completed);
		g_events.clear();
		expect(documentSaver.beginSave(request_for("SYNT004", true), scope.synth_job(), &heard)).to_be_true();
		run_out();
		expect(g_events.size()).to_equal(std::size_t{1});
		expect(static_cast<int>(g_events.at(0))).to_equal(static_cast<int>(DocumentSaveEvent::Saved));
		expect(documentSaver.writePath().ends_with(".tmp")).to_be_true();
		expect(documentSaver.savesCompleted()).to_equal(completed + 1);
	});

	it("gives a saved preset its new name and folder, and marks it as on the card", _ {
		Scope scope;
		expect(documentSaver.beginSave(request_for("RENAMED", false), scope.synth_job(), &heard)).to_be_true();
		run_out();
		expect(std::string{scope.song.instrument->name}).to_equal(std::string{"RENAMED"});
		expect(std::string{scope.song.instrument->dirPath}).to_equal(std::string{"SYNTHS"});
		expect(scope.song.instrument->mightExistOnCard).to_be_true();
	});

	it("saves a preset over its own slot even though the song holds it: the instrument itself", _ {
		Scope scope;
		expect(documentSaver.beginSave(request_for("BASS", true), scope.synth_job(), &heard)).to_be_true();
		run_out();
		expect(g_events.size()).to_equal(std::size_t{1});
		expect(static_cast<int>(g_events.at(0))).to_equal(static_cast<int>(DocumentSaveEvent::Saved));
	});

	it("drops a hibernating instrument holding the slot before the write, so the saved one alone has it", _ {
		Scope scope;
		ParamManagerForTimeline params;
		auto* sleeper = static_cast<SoundInstrument*>(StorageManager::createNewInstrument(OutputType::SYNTH, &params));
		sleeper->dirPath = "SYNTHS";
		sleeper->name = "SLEEPER";
		sleeper->setupAsDefaultSynth(&params);
		// A hibernating synth keeps its params backed up with the song, as one that lost its last clip does.
		deluge::bridge::hold_params(sleeper, nullptr, &params, true);
		scope.song.song->addOutput(sleeper);
		scope.song.song->moveInstrumentToHibernationList(sleeper);
		const auto asleep = [&] {
			return scope.song.song->getInstrumentFromPresetSlot(OutputType::SYNTH, 0, 0, "SLEEPER", "SYNTHS", true,
			                                                     false)
			       != nullptr;
		};
		const bool before = asleep();
		expect(before).to_be_true();
		expect(documentSaver.beginSave(request_for("SLEEPER", false), scope.synth_job(), &heard)).to_be_true();
		run_out();
		const bool after = asleep();
		expect(after).to_be_false();
		expect(std::string{scope.song.instrument->name}).to_equal(std::string{"SLEEPER"});
	});

	it("gives a saved kit row's sound its new name and path", _ {
		fx::SongFixture kit = fx::make_kit_song();
		Song* const saved = currentSong;
		fx::make_current(kit.song);
		g_events.clear();
		SoundDrum* const drum = fx::add_drum<SoundDrum>(kit);
		NoteRow* const row = kit.clip->getNoteRowForDrum(drum);
		const deluge::storage::save::DocumentJob job{.kind = deluge::storage::save::DocumentKind::KitRow,
		                                         .output_type = OutputType::SYNTH,
		                                         .drum = drum,
		                                         .params = row != nullptr ? &row->paramManager : nullptr};
		expect(documentSaver.beginSave(request_for("ROWSOUND", false), job, &heard)).to_be_true();
		run_out();
		expect(g_events.size()).to_equal(std::size_t{1});
		expect(static_cast<int>(g_events.at(0))).to_equal(static_cast<int>(DocumentSaveEvent::Saved));
		expect(std::string{drum->name()}).to_equal(std::string{"ROWSOUND"});
		expect(drum->path()).to_equal(std::string{"SYNTHS"});
		expect(on_card("SYNTHS/ROWSOUND.XML")).to_be_true();
		fx::make_current(saved);
	});

	it("shows Saving while a save runs, takes it down at the end, and says PRESET SAVED once the preset lands", _ {
		Scope scope;
		PopupCapture capture;
		expect(documentSaver.beginSave(request_for("SHOWN", false), scope.synth_job(), &heard)).to_be_true();
		run_out();
		const bool shown = capture.count(PopupEvent::Kind::WORKING) > 0;
		const bool taken_down = capture.count(PopupEvent::Kind::CLEAR_WORKING) > 0;
		expect(shown).to_be_true();
		expect(taken_down).to_be_true();
		expect(capture.count(PopupEvent::Kind::CONSOLE)).to_equal(size_t{1});
	});

	it("pins what a preset save shows, in order: Saving, cleared, PRESET SAVED", _ {
		Scope scope;
		PopupCapture capture;
		expect(documentSaver.beginSave(request_for("PINNED", false), scope.synth_job(), &heard)).to_be_true();
		run_out();
		(void)deluge::io::unlink("SYNTHS/PINNED.XML"); // the card stays as the other spec files expect it
		expect(capture.seen_text())
		    .to_equal("working: Saving\ncleared: \nconsole: "
		              + std::string{deluge::l10n::get(deluge::l10n::String::STRING_FOR_PRESET_SAVED)} + "\n");
	});

	it("pins what a refused write shows, in order: Saving, the error, cleared", _ {
		Scope scope;
		const deluge::storage::SaveRequest nowhere{.mayOverwrite = false,
		                                           .collectingSamples = false,
		                                           .filePath = "SYNTHS/BASS.XML/Y.XML",
		                                           .enteredText = "Y",
		                                           .dirPath = "SYNTHS/BASS.XML"};
		PopupCapture capture;
		expect(documentSaver.beginSave(nowhere, scope.synth_job(), &heard)).to_be_true();
		run_out();
		expect(capture.seen_text())
		    .to_equal("working: Saving\nerror: " + std::to_string(static_cast<int>(Error::WRITE_FAIL)) + "\ncleared: \n");
	});

	it("pins what a taken slot shows: SAME NAME, and nothing else", _ {
		Scope scope;
		scope.add_synth("TAKEN");
		PopupCapture capture;
		expect(documentSaver.beginSave(request_for("TAKEN", false), scope.synth_job(), &heard)).to_be_true();
		run_out();
		expect(capture.seen_text())
		    .to_equal("popup: " + std::string{deluge::l10n::get(deluge::l10n::String::STRING_FOR_SAME_NAME)} + "\n");
	});

	it("reports a refused write as outcomes, which show nothing until the shell presents them", _ {
		Scope scope;
		const deluge::storage::SaveRequest nowhere{.mayOverwrite = false,
		                                           .collectingSamples = false,
		                                           .filePath = "SYNTHS/BASS.XML/Z.XML",
		                                           .enteredText = "Z",
		                                           .dirPath = "SYNTHS/BASS.XML"};
		uitest::OutcomeCapture outcomes;
		PopupCapture capture;
		expect(documentSaver.beginSave(nowhere, scope.synth_job(), &heard)).to_be_true();
		for (int32_t i = 0; i < 10000 && documentSaver.inFlight(); ++i) {
			documentSaver.routine();
		}
		using deluge::base::notify::OutcomeKind;
		expect(outcomes.kinds()).to_equal(std::vector{OutcomeKind::SaveBegan, OutcomeKind::SaveEnded});
		const auto& ended = std::get<deluge::base::notify::DocumentOutcome>(outcomes.seen().back().payload);
		expect(static_cast<int>(ended.what)).to_equal(static_cast<int>(deluge::base::notify::Document::Instrument));
		expect(static_cast<int>(ended.error_code)).to_equal(static_cast<int>(Error::WRITE_FAIL));
		expect(capture.count(PopupEvent::Kind::WORKING)).to_equal(size_t{0});
		uitest::present_outcomes();
		expect(capture.count(PopupEvent::Kind::WORKING)).to_equal(size_t{1});
	});

	it("reports a good preset save as SaveBegan, SaveEnded and Saved", _ {
		Scope scope;
		uitest::OutcomeCapture outcomes;
		expect(documentSaver.beginSave(request_for("OUTCOMES", false), scope.synth_job(), &heard)).to_be_true();
		run_out();
		(void)deluge::io::unlink("SYNTHS/OUTCOMES.XML"); // the card stays as the other spec files expect it
		using deluge::base::notify::OutcomeKind;
		expect(outcomes.kinds())
		    .to_equal(std::vector{OutcomeKind::SaveBegan, OutcomeKind::SaveEnded, OutcomeKind::Saved});
	});

	it("hands the shared serialiser back to the card after every ending", _ {
		Scope scope;
		scope.add_synth("TAKEN");
		expect(documentSaver.beginSave(request_for("BACKTOCARD", false), scope.synth_job(), &heard)).to_be_true();
		run_out();
		expect(smSerializer.isMemoryBased()).to_be_false(); // saved
		expect(documentSaver.beginSave(request_for("TAKEN", false), scope.synth_job(), &heard)).to_be_true();
		run_out();
		expect(smSerializer.isMemoryBased()).to_be_false(); // refused
		expect(documentSaver.beginSave(request_for("SYNT004", false), scope.synth_job(), &heard)).to_be_true();
		run_out();
		expect(smSerializer.isMemoryBased()).to_be_false(); // the name taken
	});

	it("fails a write the card refuses (its folder is a file), showing why and writing nothing", _ {
		Scope scope;
		const deluge::storage::SaveRequest nowhere{.mayOverwrite = false,
		                                           .collectingSamples = false,
		                                           .filePath = "SYNTHS/BASS.XML/X.XML",
		                                           .enteredText = "X",
		                                           .dirPath = "SYNTHS/BASS.XML"};
		PopupCapture capture;
		expect(documentSaver.beginSave(nowhere, scope.synth_job(), &heard)).to_be_true();
		run_out();
		expect(g_events.size()).to_equal(std::size_t{1});
		expect(static_cast<int>(g_events.at(0))).to_equal(static_cast<int>(DocumentSaveEvent::Failed));
		expect(on_card("SYNTHS/BASS.XML/X.XML")).to_be_false();
		const bool told = capture.count(PopupEvent::Kind::ERROR_CODE) + capture.count(PopupEvent::Kind::POPUP) > 0;
		expect(told).to_be_true();
		expect(smSerializer.isMemoryBased()).to_be_false();
	});

	it("fails a document whose read-back finds the wrong ending, and counts it as neither saved nor verified", _ {
		// A preset job whose type disagrees with what it writes: the synth's document ends `</sound>`, the kit's tail is
		// what the read-back looks for.
		Scope scope;
		const int32_t completed = documentSaver.savesCompleted();
		const int32_t verified = documentSaver.savesVerified();
		expect(documentSaver.beginSave(request_for("WRONGTAIL", false),
		                               {.kind = deluge::storage::save::DocumentKind::InstrumentPreset,
		                                .output_type = OutputType::KIT,
		                                .instrument = scope.song.instrument,
		                                .clip = scope.song.clip},
		                               &heard))
		    .to_be_true();
		run_out();
		expect(g_events.size()).to_equal(std::size_t{1});
		expect(static_cast<int>(g_events.at(0))).to_equal(static_cast<int>(DocumentSaveEvent::Failed));
		expect(documentSaver.savesCompleted()).to_equal(completed);
		expect(documentSaver.savesVerified()).to_equal(verified);
	});

	it("writes a pattern of the clip's notes and says PATTERN SAVED, with no read-back", _ {
		Scope scope;
		std::optional<deluge::ports::view::RootKind> const root = deluge::ui::scenes::spec::app_root_kind();
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kInstrumentClip);
		const int32_t verified = documentSaver.savesVerified();
		PopupCapture popups;
		expect(documentSaver.beginSave(request_for("PATTERN1", false),
		                               {.kind = deluge::storage::save::DocumentKind::Pattern,
		                                .output_type = OutputType::SYNTH,
		                                .instrument = scope.song.instrument,
		                                .clip = scope.song.clip},
		                               &heard))
		    .to_be_true();
		run_out();
		expect(static_cast<int>(g_events.at(0))).to_equal(static_cast<int>(DocumentSaveEvent::Saved));
		expect(on_card("SYNTHS/PATTERN1.XML")).to_be_true();
		expect(documentSaver.savesVerified()).to_equal(verified);
		bool said = false;
		for (const auto& e : popups.events()) {
			said = said || e.text == deluge::l10n::get(deluge::l10n::String::STRING_FOR_PATTERN_SAVED);
		}
		expect(said).to_be_true();
		if (root) {
			deluge::app::seat_root(*root);
		}
	});

	it("writes a MIDI track's device definition and links the track to the file it wrote", _ {
		fx::SongFixture midi = fx::make_midi_song();
		Song* const saved = currentSong;
		fx::make_current(midi.song);
		g_events.clear();
		auto* const instrument = static_cast<MIDIInstrument*>(midi.instrument);
		expect(documentSaver.beginSave(request_for("DEVICE", false),
		                               {.kind = deluge::storage::save::DocumentKind::MidiDevice,
		                                .output_type = OutputType::MIDI_OUT,
		                                .instrument = instrument},
		                               &heard))
		    .to_be_true();
		run_out();
		expect(static_cast<int>(g_events.at(0))).to_equal(static_cast<int>(DocumentSaveEvent::Saved));
		expect(on_card("SYNTHS/DEVICE.XML")).to_be_true();
		expect(instrument->deviceDefinitionFileName).to_equal(std::string{"SYNTHS/DEVICE.XML"});
		fx::make_current(saved);
	});

	it("refuses a kit row's sound onto a slot another instrument in the song holds", _ {
		fx::SongFixture kit = fx::make_kit_song();
		Song* const saved = currentSong;
		fx::make_current(kit.song);
		g_events.clear();
		(void)fx::add_session_synth(kit, "TAKEN");
		SoundDrum* const drum = fx::add_drum<SoundDrum>(kit);
		NoteRow* const row = kit.clip->getNoteRowForDrum(drum);
		const deluge::storage::save::DocumentJob job{.kind = deluge::storage::save::DocumentKind::KitRow,
		                                         .output_type = OutputType::SYNTH,
		                                         .drum = drum,
		                                         .params = row != nullptr ? &row->paramManager : nullptr};
		expect(documentSaver.beginSave(request_for("TAKEN", false), job, &heard)).to_be_true();
		expect(g_events.size()).to_equal(std::size_t{1});
		expect(static_cast<int>(g_events.at(0))).to_equal(static_cast<int>(DocumentSaveEvent::Refused));
		fx::make_current(saved);
	});

	it("reads back a synth, kit or MIDI preset against its own closing tag, and nothing else", _ {
		const auto tail = [](OutputType type) {
			const char* const t = deluge::storage::save::verify_tail(
			    {.kind = deluge::storage::save::DocumentKind::InstrumentPreset, .output_type = type});
			return t != nullptr ? std::string{t} : std::string{"none"};
		};
		expect(tail(OutputType::SYNTH)).to_equal(std::string{"\n</sound>\n"});
		expect(tail(OutputType::KIT)).to_equal(std::string{"\n</kit>\n"});
		expect(tail(OutputType::MIDI_OUT)).to_equal(std::string{"\n</midi>\n"});
		expect(tail(OutputType::CV)).to_equal(std::string{"none"});
		expect(tail(OutputType::AUDIO)).to_equal(std::string{"none"});
	});
});
// clang-format on

DELUGE_SPEC(document_saver_spec, document_saver)
