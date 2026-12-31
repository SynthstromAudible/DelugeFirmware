// Track Link's edits of a MIDI CC: under the flag a CC's value is its track's baseline, which every clip plays (its own
// lane over it). A linked edit gives each clip lacking the CC its entry at offset 0, so it sends it; its undo restores
// the baseline and keeps the entries.

#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/write_recorder.h"
#include "model/instrument/midi_instrument.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "modulation/midi/midi_param_collection.h"
#include "plugin/types/param.h"
#include "ports/host_ports.h"
#include "ports/session_root.h"
#include "project/baselines.h"
#include "project/capture_stores.h"
#include "project/doc_output.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_edit.h"
#include "ui/controls/sink.h"

#include "support/layered_songs.h"
#include "support/song_fixture.h"
#include "support/song_load.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"

using namespace deluge::ui::scenes;
using namespace deluge::ui::scenes::spec::layered;
namespace project = deluge::project;
using deluge::ui::controls::Resolution;

namespace {

constexpr int32_t kLength = 1536;
constexpr uint8_t kCutoffCc = 74;
constexpr int32_t kValue = 0x30000000;

struct MidiSong {
	Song* song{nullptr};
	MIDIInstrument* midi{nullptr};
	std::vector<Clip*> clips;
	project::OwnerId owner{};
};

/// The layered MIDI song, its second clip lacking CC 74, linked, on the session view.
MidiSong open() {
	std::string xml = fixture("MIDI_LAYERED.XML");
	const std::size_t second = xml.find("<midiParams>", xml.find("<midiParams>") + 1);
	const std::size_t cc = xml.find(R"(cc="74")", second);
	const std::size_t from = xml.rfind("<param", cc);
	const std::size_t to = xml.find("/>", cc) + 2;
	xml.erase(from, to - from);
	MidiSong loaded{.song = spec::load_song(xml)};
	if (loaded.song == nullptr) {
		return loaded;
	}
	spec::make_current(loaded.song);
	for (Output* output = loaded.song->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type == OutputType::MIDI_OUT) {
			loaded.midi = static_cast<MIDIInstrument*>(output);
		}
	}
	if (loaded.midi == nullptr) {
		return loaded;
	}
	loaded.clips = clips_of(*loaded.song, loaded.midi);
	loaded.owner = project::OwnerId::instrument(*loaded.midi->id());
	{
		const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
		loaded.song->project.output_structure
		    .write(*loaded.midi->id(), deluge::edits::sink<deluge::project::OutputRecords>(loaded.song->project))
		    ->track_link = true;
	}
	deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
	return loaded;
}

bool turn(const MidiSong& loaded, const Clip* clip, int32_t value) {
	// A MIDI clip keeps its CCs itself, over its track's baselines
	const project::ParamAddress address{.owner = project::OwnerId::clip(clip->id()),
	                                    .space = project::ParamSpace::MIDI_CC,
	                                    .id = deluge::plugin::ParamId{kCutoffCc}};
	return deluge::ports::host_ports().controls_sink->write_param(address, value, 0, 0, Resolution::Knob);
}

/// What @p clip sends for CC 74 at its start; none where it holds no lane of it.
std::optional<int32_t> sent(Clip* clip) {
	MIDIParamCollection* ccs = clip->paramManager.getMIDIParamCollection();
	if (ccs == nullptr || ccs->params.getParamFromCC(kCutoffCc) == nullptr) {
		return std::nullopt;
	}
	return project::getValueAtPos(ccs->playedLane(kCutoffCc), 0, kLength, false);
}

/// Whether @p clip's set holds CC 74 in the model.
bool holds(const MidiSong& loaded, const Clip* clip) {
	const project::DocParamManager* set = loaded.song->project.clip_params.find(clip->id());
	return set != nullptr
	       && std::ranges::find(set->midi_params, kCutoffCc, &project::DocMidiParam::cc) != set->midi_params.end();
}

} // namespace

// clang-format off
describe track_link_ccs("Track Link (CCs)", ${
	it("a linked CC turn moves every MIDI clip and gives the CC to clips lacking it", _ {
		MidiSong loaded = open();
		expect(loaded.clips.size()).to_equal(std::size_t{2});
		if (loaded.clips.size() != 2) {
			return;
		}
		expect(holds(loaded, loaded.clips[1])).to_equal(false);
		expect(turn(loaded, loaded.clips[0], kValue)).to_be_true();
		expect(loaded.song->project.baselines.cc(loaded.owner, kCutoffCc)).to_equal(kValue);
		expect(holds(loaded, loaded.clips[1])).to_equal(true);
		expect(sent(loaded.clips[1])).to_equal(std::optional<int32_t>{kValue});
		spec::make_current(nullptr);
	});

	it("undo restores the CC baseline and keeps the created CCs", _ {
		MidiSong loaded = open();
		expect(loaded.clips.size()).to_equal(std::size_t{2});
		if (loaded.clips.size() != 2) {
			return;
		}
		const int32_t before = loaded.song->project.baselines.cc(loaded.owner, kCutoffCc);
		expect(turn(loaded, loaded.clips[0], kValue)).to_be_true();
		actionLogger.closeAction(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE);
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(loaded.song->project.baselines.cc(loaded.owner, kCutoffCc)).to_equal(before);
		expect(holds(loaded, loaded.clips[1])).to_equal(true);
		expect(actionLogger.revert(AFTER, false, false)).to_be_true();
		expect(loaded.song->project.baselines.cc(loaded.owner, kCutoffCc)).to_equal(kValue);
		spec::make_current(nullptr);
	});

	context("#5425's MIDI tests", _ {
		// AMidiGoldKnobLeavesACcTheClipLacksToTheLinkedEdit, its leg with room: the knob of a CC the edited clip lacks
		// moves the baseline, and every clip gains the CC. The leg without room is an allocation failure: not ported.
		it("AMidiGoldKnobLeavesACcTheClipLacksToTheLinkedEdit", _ {
			MidiSong loaded = open();
			expect(loaded.clips.size()).to_equal(std::size_t{2});
			if (loaded.clips.size() != 2) {
				return;
			}
			expect(turn(loaded, loaded.clips[1], kValue)).to_be_true();
			expect(loaded.song->project.baselines.cc(loaded.owner, kCutoffCc)).to_equal(kValue);
			expect(std::array{holds(loaded, loaded.clips[0]), holds(loaded, loaded.clips[1])})
			    .to_equal(std::array{true, true});
			spec::make_current(nullptr);
		});
	});
});
// clang-format on

CPPSPEC_SPEC(track_link_ccs)
