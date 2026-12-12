// Track Link: a track's setting under which its controls edit its baselines, every clip following. The flag is saved on
// every output, read from #5425's songs, carried over an instrument replace and never written into a preset; a kit's
// rows share their kit's flag.

#include "gui/ui/save/document_jobs.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/output.h"
#include "model/song/song.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/doc_output.h"
#include "project/param_address.h"
#include "project/track_link.h"
#include "storage/storage_manager.h"
#include "support/song_fixture.h"
#include "support/song_load.h"

#include "cppspec.hpp"

#include "support/spec_main.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>

using namespace deluge::ui::scenes;
using deluge::project::OwnerId;
namespace save = deluge::gui::save;

namespace {

std::string fixture(std::string_view name) {
	const std::filesystem::path path = std::filesystem::path(DELUGE_REPO_ROOT) / "tests/fixtures/upstream_5425" / name;
	std::ifstream file{path};
	std::stringstream text;
	text << file.rdbuf();
	return text.str();
}

deluge::project::DocOutput& record_of(Song& song, const Output& output) {
	return *song.project.output_structure.find(*output.id());
}

void link(Song& song, const Output& output) {
	record_of(song, output).track_link = true;
}

/// How many times @p needle occurs in @p text.
std::size_t count_of(std::string_view text, std::string_view needle) {
	std::size_t n = 0;
	for (std::size_t at = text.find(needle); at != std::string_view::npos; at = text.find(needle, at + 1)) {
		++n;
	}
	return n;
}

/// The first output of @p song of @p type, playing.
Output* first_of(Song& song, OutputType type) {
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		if (output->type == type) {
			return output;
		}
	}
	return nullptr;
}

/// @p song saved and loaded again from what the save wrote.
Song* reloaded(Song& song) {
	return spec::load_song(spec::saved_json(song), deluge::storage::DocumentFormat::JSON);
}

/// @brief Make @p f's clip its instrument's active clip, as playing it does.
void activate(spec::SongFixture& f) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	f.instrument->setActiveClip(setupModelStackWithTimelineCounter(memory, f.song, f.clip));
}

SoundInstrument* loose_synth() {
	ParamManagerForTimeline params;
	auto* synth = static_cast<SoundInstrument*>(StorageManager::createNewInstrument(OutputType::SYNTH, &params));
	synth->setupAsDefaultSynth(&params);
	deluge::bridge::hold_params(synth, nullptr, &params, true);
	return synth;
}

/// @brief @p instrument's preset saved from @p clip, as the save browser writes it.
std::string preset_text(Instrument& instrument, Clip& clip, OutputType type) {
	save::DocumentJob job{
	    .kind = save::DocumentKind::InstrumentPreset, .output_type = type, .instrument = &instrument, .clip = &clip};
	smSerializer.reset();
	smSerializer.setMemoryBased();
	const bool written = save::serialize(job);
	const int32_t length = smSerializer.bytesWritten();
	std::string text = written ? std::string{smSerializer.getBufferPtr(), static_cast<std::size_t>(std::max(length, 0))}
	                           : std::string{};
	smSerializer.clearMemoryBased();
	return text;
}

} // namespace

// clang-format off
describe track_link("Track Link (the flag)", ${
	it("is off on a new track, which saves no flag", _ {
		spec::SongFixture f = spec::make_synth_song();
		expect(record_of(*f.song, *f.instrument).track_link).to_equal(false);
		expect(count_of(spec::saved_json(*f.song), "trackLink")).to_equal(std::size_t{0});
	});

	it("saves and reloads the flag on a synth track", _ {
		spec::SongFixture f = spec::make_synth_song();
		link(*f.song, *f.instrument);
		Song* loaded = reloaded(*f.song);
		expect(record_of(*loaded, *first_of(*loaded, OutputType::SYNTH)).track_link).to_equal(true);
	});

	it("saves and reloads the flag on a kit, a MIDI and an audio track", _ {
		spec::SongFixture kit = spec::make_kit_song();
		link(*kit.song, *kit.instrument);
		Song* loaded_kit = reloaded(*kit.song);
		expect(record_of(*loaded_kit, *first_of(*loaded_kit, OutputType::KIT)).track_link).to_equal(true);

		spec::SongFixture midi = spec::make_midi_song();
		link(*midi.song, *midi.instrument);
		Song* loaded_midi = reloaded(*midi.song);
		expect(record_of(*loaded_midi, *first_of(*loaded_midi, OutputType::MIDI_OUT)).track_link).to_equal(true);

		spec::AudioSongFixture audio = spec::make_audio_clip_song();
		link(*audio.song, *audio.output);
		Song* loaded_audio = reloaded(*audio.song);
		expect(record_of(*loaded_audio, *first_of(*loaded_audio, OutputType::AUDIO)).track_link).to_equal(true);
	});

	it("reads #5425's attribute", _ {
		std::string xml = fixture("SYNTH_LAYERED.XML");
		Song* unlinked = spec::load_song(xml);
		expect(record_of(*unlinked, *spec::first_synth(*unlinked)).track_link).to_equal(false);

		const std::size_t at = xml.find("trackLink=\"0\"");
		xml.replace(at, std::string_view{"trackLink=\"0\""}.size(), "trackLink=\"1\"");
		Song* linked = spec::load_song(xml);
		expect(record_of(*linked, *spec::first_synth(*linked)).track_link).to_equal(true);
	});

	it("carries the flag over an instrument replace", _ {
		spec::SongFixture f = spec::make_synth_song();
		activate(f);
		link(*f.song, *f.instrument);
		SoundInstrument* replacement = loose_synth();
		f.song->replaceInstrument(f.instrument, replacement);
		expect(record_of(*f.song, *replacement).track_link).to_equal(true);
	});

	it("a preset holds no flag", _ {
		spec::SongFixture f = spec::make_synth_song();
		link(*f.song, *f.instrument);
		const std::string text = preset_text(*f.instrument, *f.clip, OutputType::SYNTH);
		expect(text.empty()).to_equal(false);
		expect(count_of(text, "trackLink")).to_equal(std::size_t{0});
	});

	it("a kit row's flag is its kit's", _ {
		spec::SongFixture f = spec::make_kit_song();
		SoundDrum* drum = spec::add_drum<SoundDrum>(f);
		const OwnerId row = OwnerId::drum(*drum->id());
		expect(deluge::project::track_link(f.song->project, row)).to_equal(false);
		link(*f.song, *f.instrument);
		expect(deluge::project::track_link(f.song->project, row)).to_equal(true);
		expect(deluge::project::track_link(f.song->project, OwnerId::song())).to_equal(false);
	});
});

// clang-format on

CPPSPEC_SPEC(track_link)
