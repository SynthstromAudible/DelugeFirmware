/// @file
/// @brief The document saver on its own: one save at a time, a job's pre-write refusal, a taken name, an overwrite
///        through its temp file, and the counters gates read. On `tests/fixtures/card-preset-browsers.card`, saving the
///        current synth through the legacy synth save screen's job, with the card written for real.

#include "support/song_fixture.h"

#include "gui/ui/save/document_saver.h"
#include "gui/ui/save/save_instrument_preset_ui.h"
#include "model/song/song.h"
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

constexpr deluge::gui::save::DocumentJob kSynthScreen{.kind = deluge::gui::save::DocumentKind::Legacy,
                                                      .legacy = &saveInstrumentPresetUI};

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
	Scope(const Scope&) = delete;
	Scope& operator=(const Scope&) = delete;
};

} // namespace

// clang-format off
describe document_saver("the document saver", $ {
	it("saves one document at a time: a second save while one runs is refused, and nothing is promised", _ {
		Scope scope;
		expect(documentSaver.beginSave(request_for("ONE", false), kSynthScreen, &heard)).to_be_true();
		expect(documentSaver.inFlight()).to_be_true();
		expect(documentSaver.beginSave(request_for("TWO", false), kSynthScreen, &heard)).to_be_false();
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
		expect(documentSaver.beginSave(request_for("COUNTED", false), kSynthScreen, &heard)).to_be_true();
		run_out();
		expect(documentSaver.savesCompleted()).to_equal(completed + 1);
		expect(documentSaver.savesVerified()).to_equal(verified + 1);
		expect(documentSaver.writePath()).to_equal(std::string{"SYNTHS/COUNTED.XML"});
	});

	it("refuses before building anything when the job's check refuses: another synth in the song holds the slot", _ {
		Scope scope;
		ParamManagerForTimeline params;
		InstrumentClip* const clip = fx::detail::make_session_clip(scope.song.song);
		auto* other = static_cast<SoundInstrument*>(StorageManager::createNewInstrument(OutputType::SYNTH, &params));
		other->dirPath = "SYNTHS";
		other->name = "HELD";
		other->setupAsDefaultSynth(&params);
		fx::detail::attach(scope.song.song, clip, other, params);
		scope.song.song->setCurrentClip(scope.song.clip);
		const int32_t completed = documentSaver.savesCompleted();
		expect(documentSaver.beginSave(request_for("HELD", false), kSynthScreen, &heard)).to_be_true();
		expect(documentSaver.inFlight()).to_be_false();
		expect(g_events.size()).to_equal(std::size_t{1});
		expect(static_cast<int>(g_events.at(0))).to_equal(static_cast<int>(DocumentSaveEvent::Refused));
		expect(documentSaver.savesCompleted()).to_equal(completed);
		expect(on_card("SYNTHS/HELD.XML")).to_be_false();
	});

	it("answers a taken name with Exists, writing nothing, and replaces it through a temp file when allowed", _ {
		Scope scope;
		const int32_t completed = documentSaver.savesCompleted();
		expect(documentSaver.beginSave(request_for("SYNT004", false), kSynthScreen, &heard)).to_be_true();
		run_out();
		expect(g_events.size()).to_equal(std::size_t{1});
		expect(static_cast<int>(g_events.at(0))).to_equal(static_cast<int>(DocumentSaveEvent::Exists));
		expect(documentSaver.savesCompleted()).to_equal(completed);
		g_events.clear();
		expect(documentSaver.beginSave(request_for("SYNT004", true), kSynthScreen, &heard)).to_be_true();
		run_out();
		expect(g_events.size()).to_equal(std::size_t{1});
		expect(static_cast<int>(g_events.at(0))).to_equal(static_cast<int>(DocumentSaveEvent::Saved));
		expect(documentSaver.writePath().ends_with(".tmp")).to_be_true();
		expect(documentSaver.savesCompleted()).to_equal(completed + 1);
	});
});
// clang-format on

DELUGE_SPEC(document_saver_spec, document_saver)
