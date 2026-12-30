// Track Link: a track's setting under which its controls edit its baselines, every clip following. The flag is saved on
// every output, read from #5425's songs, carried over an instrument replace and never written into a preset; a kit's
// rows share their kit's flag.

#include "definitions_cxx.hpp"
#include "gui/ui/menu_view_of.h"
#include "gui/ui/shell_host/drum_selection.h"
#include "gui/ui/ui.h"
#include "gui/views/session_root.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/write_recorder.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/output.h"
#include "model/project_bridge/param_held.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/capture_stores.h"
#include "project/doc_output.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "project/track_link.h"
#include "storage/document_format.h"
#include "storage/save/document_jobs.h"
#include "storage/storage_manager.h"
#include "support/menu_context.h"
#include "support/song_fixture.h"
#include "support/song_load.h"
#include "ui/scenes/menu/bindings.h"
#include "ui/scenes/menu/node.h"
#include "ui/scenes/menu/nodes/roots.h"
#include "ui/scenes/menu/nodes/sound_actions.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>

#include "support/test_paths.h"

#include "cppspec.hpp"

import deluge.instruments.classic.params;

using namespace deluge::ui::scenes;
using deluge::project::OwnerId;
using deluge::ui::scenes::menu::MenuContext;
namespace nodes = deluge::ui::scenes::menu::nodes;
namespace bindings = deluge::ui::scenes::menu::bindings;
namespace ip = deluge::instruments::classic::params;
namespace save = deluge::storage::save;

namespace {

std::string fixture(std::string_view name) {
	const std::filesystem::path path = deluge::test::repo_root() / "tests/fixtures/upstream_5425" / name;
	std::ifstream file{path};
	std::stringstream text;
	text << file.rdbuf();
	return text.str();
}

deluge::project::DocOutput& record_of(Song& song, const Output& output) {
	const deluge::project::LaneWriteScope seed1{deluge::project::LaneWrite::Fresh}; // the spec's seed
	return *song.project.output_structure.writable(*output.id(),
	                                               deluge::edits::sink<deluge::project::OutputRecords>(song.project));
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
	{
		const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
		deluge::bridge::hold_params(synth, nullptr, &params, true);
	}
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

/// Where @p node is in @p children, or none.
std::optional<std::size_t> position(std::span<const deluge::ui::scenes::menu::Node* const> children,
                                    const deluge::ui::scenes::menu::Node& node) {
	const auto at = std::ranges::find(children, &node);
	return at == children.end() ? std::nullopt : std::optional{static_cast<std::size_t>(at - children.begin())};
}

/// A UI over the root view, as the menu's is while it is up.
class MenuStub final : public UI {
public:
	void renderOLED(deluge::hid::display::oled_canvas::Canvas& /*canvas*/) override {}
	UIType getUIType() override { return UIType::NONE; }
};

MenuContext menu_at(Song& song, Clip* clip, bool kit_fx = false) {
	spec::make_current(&song);
	return spec::ctx_of(song, deluge::gui::menuViewOf(clip), 0, false, false, false, kit_fx);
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

	it("is listed right after Reset Param Values in each Actions menu but the song's", _ {
		expect(position(nodes::kActionsChildren, nodes::kTrackLink)).to_equal(std::optional<std::size_t>{4});
		expect(position(nodes::kDrumActionsChildren, nodes::kTrackLink)).to_equal(std::optional<std::size_t>{4});
		expect(position(nodes::kMidiOrCvActionsChildren, nodes::kTrackLink)).to_equal(std::optional<std::size_t>{2});
		expect(position(nodes::kAudioClipActionsChildren, nodes::kTrackLink)).to_equal(std::optional<std::size_t>{2});
		expect(position(nodes::kKitFxActionsChildren, nodes::kTrackLink)).to_equal(std::optional<std::size_t>{2});
		expect(position(nodes::kSongActionsChildren, nodes::kTrackLink)).to_equal(std::optional<std::size_t>{});
	});

	it("is shown on a synth track and hidden on a CV track", _ {
		spec::SongFixture synth = spec::make_synth_song();
		expect(bindings::relevant(nodes::kTrackLink, menu_at(*synth.song, synth.clip))).to_equal(true);
		spec::SongFixture cv = spec::make_cv_song();
		expect(bindings::relevant(nodes::kTrackLink, menu_at(*cv.song, cv.clip))).to_equal(false);
	});

	it("turns the track's flag on and off from its menu", _ {
		spec::SongFixture f = spec::make_synth_song();
		const MenuContext ctx = menu_at(*f.song, f.clip);
		bindings::write(nodes::kTrackLink, ctx, 1);
		expect(record_of(*f.song, *f.instrument).track_link).to_equal(true);
		expect(bindings::read(nodes::kTrackLink, ctx)).to_equal(1);
		bindings::write(nodes::kTrackLink, ctx, 0);
		expect(record_of(*f.song, *f.instrument).track_link).to_equal(false);
	});

	it("is a step with a menu up, which an undo from the view below takes back", _ {
		spec::SongFixture f = spec::make_synth_song();
		changeRootUI(&sessionView);
		const MenuContext ctx = menu_at(*f.song, f.clip);
		actionLogger.deleteAllLogs();
		{
			MenuStub menu;
			expect(openUI(&menu)).to_be_true();
			bindings::write(nodes::kTrackLink, ctx, 1);
			closeUI(&menu);
		}
		const auto flag = [&] { return f.song->project.output_structure.find(*f.instrument->id())->track_link; };
		expect(flag()).to_equal(true);
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(flag()).to_equal(false);
		actionLogger.deleteAllLogs();
		nullifyUIs();
	});

	it("toggling changes no value, ends the open step and records its own", _ {
		spec::SongFixture f = spec::make_synth_song();
		changeRootUI(&sessionView);
		actionLogger.deleteAllLogs();
		// A knob's step, open for the turns after it
		Action* const turned =
		    actionLogger.getNewAction(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE, ActionAddition::ALLOWED, true);
		expect(turned).not_().to_be_null();
		if (turned == nullptr) {
			return;
		}
		expect(turned->openForAdditions).to_equal(true);
		const int32_t lpf = f.song->project.baselines.param(OwnerId::instrument(*f.instrument->id()), ip::kLpfFrequency);
		bindings::write(nodes::kTrackLink, menu_at(*f.song, f.clip), 1);
		expect(f.song->project.baselines.param(OwnerId::instrument(*f.instrument->id()), ip::kLpfFrequency))
		    .to_equal(lpf);
		expect(actionLogger.firstAction[BEFORE]).not_().to_equal(turned);
		expect(actionLogger.firstAction[BEFORE] != nullptr ? actionLogger.firstAction[BEFORE]->nextAction : nullptr)
		    .to_equal(turned);
		expect(turned->openForAdditions).to_equal(false);
		actionLogger.deleteAllLogs();
		nullifyUIs();
	});

	it("shows the kit's one flag from a kit row's menu and the kit FX menu", _ {
		spec::SongFixture f = spec::make_kit_song();
		SoundDrum* drum = spec::add_drum<SoundDrum>(f);
		spec::make_current(f.song);
		deluge::gui::shell_host::select_drum(drum, true, static_cast<Kit*>(f.instrument));
		bindings::write(nodes::kTrackLink, menu_at(*f.song, f.clip), 1);
		expect(record_of(*f.song, *f.instrument).track_link).to_equal(true);
		expect(bindings::read(nodes::kTrackLink, menu_at(*f.song, f.clip, true))).to_equal(1);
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
