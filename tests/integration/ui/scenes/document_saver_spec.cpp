/// @file
/// @brief The document saver on its own: one save at a time, a job's pre-write refusal, a taken name, an overwrite
///        through its temp file, and the counters gates read; then what each job kind does once its document lands.
///        On `tests/fixtures/card-preset-browsers.card`, with the card written for real.

#include "support/song_fixture.h"

#include "gui/ui/save/document_saver.h"
#include "model/song/song.h"
#include "processing/sound/sound_drum.h"
#include "storage/storage_manager.h"

#include "cppspec.hpp"

#include <cstdint>
#include <string>
#include <vector>

#include "support/spec_main.h"

namespace {

namespace fx = deluge::ui::scenes::spec;

std::vector<DocumentSaveEvent> g_events;

void heard(DocumentSaveEvent event, const deluge::storage::SaveRequest& /*request*/) {
	g_events.push_back(event);
}

/// @return A request to save the current synth as `SYNTHS/<name>.XML`.
deluge::storage::SaveRequest request_for(const std::string& name, bool may_overwrite) {
	return {.consumer = deluge::storage::SaveConsumer::EnterKey,
	        .mayOverwrite = may_overwrite,
	        .collectingSamples = false,
	        .filePath = "SYNTHS/" + name + ".XML",
	        .enteredText = name,
	        .dirPath = "SYNTHS"};
}

/// @return Whether @p path is on the card.
bool on_card(const char* path) {
	return StorageManager::fileExists(path).value_or(false);
}

/// @brief Run the save until it ends, as the save job would.
void run_out() {
	for (int32_t i = 0; i < 10000 && documentSaver.inFlight(); ++i) {
		documentSaver.routine();
	}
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
	[[nodiscard]] deluge::gui::save::DocumentJob synth_job() const {
		return {.kind = deluge::gui::save::DocumentKind::InstrumentPreset,
		        .output_type = OutputType::SYNTH,
		        .instrument = song.instrument,
		        .clip = song.clip};
	}

	/// @brief A second synth on a clip of its own named @p name, in SYNTHS; the first clip stays current.
	void add_synth(const std::string& name) {
		ParamManagerForTimeline params;
		InstrumentClip* const clip = fx::detail::make_session_clip(song.song);
		auto* other = static_cast<SoundInstrument*>(StorageManager::createNewInstrument(OutputType::SYNTH, &params));
		other->dirPath = "SYNTHS";
		other->name = name;
		other->setupAsDefaultSynth(&params);
		fx::detail::attach(song.song, clip, other, params);
		song.song->setCurrentClip(song.clip);
	}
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
		scope.song.song->live.param_backup.backUp(sleeper, nullptr, &params, true);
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
		const deluge::gui::save::DocumentJob job{.kind = deluge::gui::save::DocumentKind::KitRow,
		                                         .output_type = OutputType::SYNTH,
		                                         .drum = drum,
		                                         .params = row != nullptr ? &row->paramManager : nullptr};
		expect(documentSaver.beginSave(request_for("ROWSOUND", false), job, &heard)).to_be_true();
		run_out();
		expect(g_events.size()).to_equal(std::size_t{1});
		expect(static_cast<int>(g_events.at(0))).to_equal(static_cast<int>(DocumentSaveEvent::Saved));
		expect(std::string{drum->name()}).to_equal(std::string{"ROWSOUND"});
		expect(drum->path).to_equal(std::string{"SYNTHS"});
		expect(on_card("SYNTHS/ROWSOUND.XML")).to_be_true();
		fx::make_current(saved);
	});
});
// clang-format on

DELUGE_SPEC(document_saver_spec, document_saver)
