// What a control shows under Track Link: the layer a turn edits. Linked, every control (the knob, its ring, the menu,
// MIDI Follow) shows the track's baseline, automated or playing; unlinked, the value playing, else the clip value. A
// route or CC the clip lacks shows the value a turn edits, its baseline, and showing it makes nothing.

#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/write_recorder.h"
#include "model/instrument/midi_instrument.h"
#include "model/project_bridge/patch_cable_words.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "modulation/params/param.h"
#include "playback/playback_handler.h"
#include "plugin/types/param.h"
#include "ports/control_facts.h"
#include "ports/host_ports.h"
#include "ports/session_root.h"
#include "project/baselines.h"
#include "project/doc_output.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "ui/controls/facts.h"

#include "support/layered_songs.h"
#include "support/song_fixture.h"
#include "support/song_load.h"

#include "ui/controls/sink.h"

#include "definitions_cxx.hpp"
#include "modulation/action/action_type.h"
#include "plugin/types/param.h"
#include "project/capture_stores.h"
#include "project/param_automation.h"
#include "project/record_store.h"
#include "ui/controls/sink.h"
#include "ui/scenes/bind/ports/ports.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"

import deluge.instruments.classic.params;
import deluge.instruments.classic.patch;

using namespace deluge::ui::scenes;
using namespace deluge::ui::scenes::spec::layered;
namespace project = deluge::project;
namespace params = deluge::modulation::params;
namespace ip = deluge::instruments::classic::params;
using deluge::instruments::classic::patch::CableTarget;
using deluge::ui::controls::Resolution;

namespace {

/// Clip 2's filter frequency: 0x01000000 over the track's 0x20000000, ramping to 0x30000000 over the clip.
constexpr const char* kAutomated = R"(lpfFrequency="0x2100000021000000000000003000000080000300")";
constexpr int32_t kBaseline = 0x20000000;
constexpr int32_t kStrength = 0x10000000;
const CableTarget kResonance = CableTarget::param(params::LOCAL_LPF_RESONANCE);

Loaded open(const std::vector<std::string>& clips) {
	Loaded loaded = load(clips);
	deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
	return loaded;
}

void link(Song& song, const Output& output, bool on = true) {
	{
		const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
		song.project.output_structure
		    .write(*output.id(), deluge::edits::sink<deluge::project::OutputRecords>(song.project))
		    ->track_link = on;
	}
}

const deluge::ui::controls::Facts& facts() {
	return deluge::ports::control_facts();
}

project::ParamAddress lpf_of(const Loaded& loaded, const Clip* clip) {
	return {
	    .owner = loaded.owner, .space = project::ParamSpace::ENGINE, .id = ip::kLpfFrequency, .clip_id = clip->id()};
}

project::ParamAddress route_of(const Loaded& loaded, const Clip* clip) {
	return {.owner = loaded.owner,
	        .space = project::ParamSpace::ENGINE,
	        .id = deluge::bridge::cable_depth(PatchSource::Envelope1, kResonance),
	        .clip_id = clip->id()};
}

bool turn(const project::ParamAddress& address, int32_t value) {
	return deluge::ports::host_ports().controls_sink->write_param(address, value, 0, 0, Resolution::Knob);
}

void end_step() {
	actionLogger.closeAction(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE);
}

std::size_t cables_in(const Loaded& loaded, const Clip* clip) {
	const project::DocParamManager* set = loaded.song->project.backed_params.find(loaded.owner, clip->id());
	return set != nullptr ? set->cables.size() : 0;
}

void fill(const Loaded& loaded, const Clip* clip) {
	project::DocParamManager* set = loaded.song->project.backed_params.writable(
	    loaded.owner, clip->id(), deluge::edits::sink<deluge::project::BackedParamRecords>(loaded.song->project));
	for (uint32_t c = 0; set != nullptr && set->cables.size() < project::kMaxRoutesPerSet; c++) {
		set->cables.push_back({.depth = deluge::plugin::ParamId{0x7F000000u + c}, .polarity = 1});
	}
}

/// Saves and restores the transport a case changes.
struct Transport {
	uint8_t state = playbackHandler.playbackState;
	~Transport() { playbackHandler.playbackState = state; }
};

} // namespace

// clang-format off
describe track_link_display("Track Link (what a control shows)", ${
	it("under link the knob, the menu and MIDI Follow show the baseline while automation plays", _ {
		Loaded loaded = open({lpf(0x10000000), kAutomated});
		expect(loaded.clips.size()).to_equal(std::size_t{2});
		if (loaded.clips.size() != 2) {
			return;
		}
		link(*loaded.song, *loaded.synth);
		const Transport transport;
		playbackHandler.playbackState = PLAYBACK_SWITCHED_ON | PLAYBACK_CLOCK_INTERNAL_ACTIVE;
		for (const Clip* clip : loaded.clips) {
			expect(facts().param_value(lpf_of(loaded, clip))).to_equal(std::optional{kBaseline});
			expect(facts().clip_param_value(lpf_of(loaded, clip), std::nullopt)).to_equal(std::optional{kBaseline});
		}
		spec::make_current(nullptr);
	});

	it("under link a gold knob with no region held shows the baseline, its clip automated", _ {
		Loaded loaded = open({lpf(0x10000000), kAutomated});
		expect(loaded.clips.size()).to_equal(std::size_t{2});
		if (loaded.clips.size() != 2) {
			return;
		}
		link(*loaded.song, *loaded.synth);
		// The mod knobs read at the playhead (no region: legacy's 0xFFFFFFFF); a held region still reads its automation
		expect(facts().param_value_at(lpf_of(loaded, loaded.clips[1]), 0xFFFFFFFF)).to_equal(std::optional{kBaseline});
		expect(facts().param_value_at(lpf_of(loaded, loaded.clips[1]), 0)).to_equal(std::optional{0x21000000});
		spec::make_current(nullptr);
	});

	it("unlinked they show the clip's own value", _ {
		Loaded loaded = open({lpf(0x10000000), kAutomated});
		expect(loaded.clips.size()).to_equal(std::size_t{2});
		if (loaded.clips.size() != 2) {
			return;
		}
		expect(facts().param_value(lpf_of(loaded, loaded.clips[0]))).to_equal(std::optional{0x10000000});
		expect(facts().clip_param_value(lpf_of(loaded, loaded.clips[0]), std::nullopt))
		    .to_equal(std::optional{0x10000000});
		// At a position, the automation there: a region's read, linked or not
		link(*loaded.song, *loaded.synth);
		expect(facts().clip_param_value(lpf_of(loaded, loaded.clips[1]), 0)).to_equal(std::optional{0x21000000});
		spec::make_current(nullptr);
	});

	it("a route the clip lacks shows its baseline and makes no cable, linked or not", _ {
		Loaded loaded = open({lpf(0x10000000), lpf(0x10000000)});
		expect(loaded.clips.size()).to_equal(std::size_t{2});
		if (loaded.clips.size() != 2) {
			return;
		}
		link(*loaded.song, *loaded.synth);
		expect(turn(route_of(loaded, loaded.clips[0]), kStrength)).to_be_true();
		end_step();
		const std::size_t before = cables_in(loaded, loaded.clips[1]);
		expect(facts().param_value(route_of(loaded, loaded.clips[1]))).to_equal(std::optional{kStrength});
		link(*loaded.song, *loaded.synth, false);
		expect(facts().param_value(route_of(loaded, loaded.clips[1]))).to_equal(std::optional{kStrength});
		expect(facts().clip_param_value(route_of(loaded, loaded.clips[1]), 8)).to_equal(std::optional{kStrength});
		expect(cables_in(loaded, loaded.clips[1])).to_equal(before);
		spec::make_current(nullptr);
	});

	it("a refused linked edit shows the strength the route has", _ {
		Loaded loaded = open({lpf(0x10000000), lpf(0x10000000)});
		expect(loaded.clips.size()).to_equal(std::size_t{2});
		if (loaded.clips.size() != 2) {
			return;
		}
		link(*loaded.song, *loaded.synth);
		expect(turn(route_of(loaded, loaded.clips[0]), kStrength)).to_be_true();
		end_step();
		fill(loaded, loaded.clips[1]);
		expect(turn(route_of(loaded, loaded.clips[0]), kStrength + 0x100000)).to_be_false();
		expect(facts().param_value(route_of(loaded, loaded.clips[0]))).to_equal(std::optional{kStrength});
		spec::make_current(nullptr);
	});

	it("an edit which deleted a route shows zero", _ {
		Loaded loaded = open({lpf(0x10000000), lpf(0x10000000)});
		expect(loaded.clips.size()).to_equal(std::size_t{2});
		if (loaded.clips.size() != 2) {
			return;
		}
		link(*loaded.song, *loaded.synth);
		expect(turn(route_of(loaded, loaded.clips[0]), kStrength)).to_be_true();
		end_step();
		expect(turn(route_of(loaded, loaded.clips[0]), 0)).to_be_true();
		end_step();
		expect(facts().param_value(route_of(loaded, loaded.clips[0]))).to_equal(std::optional{0});
		// Unlinked the clip holds no route: no value, which a learned knob reads as one to make
		link(*loaded.song, *loaded.synth, false);
		expect(facts().param_value(route_of(loaded, loaded.clips[0]))).to_equal(std::optional<int32_t>{});
		spec::make_current(nullptr);
	});

	context("#5425's display and read tests", _ {
		// AFailedLinkedEditShowsTheStrengthTheRouteHas, AnEditWhichDeletedARouteShowsZero and
		// ARouteTheClipLacksShowsTheValueATurnEdits are the legs above by their effect.
		it("ShowingARouteTheClipLacksLeavesItsSlotFree", _ {
			Loaded loaded = open({lpf(0x10000000), lpf(0x10000000)});
			expect(loaded.clips.size()).to_equal(std::size_t{2});
			if (loaded.clips.size() != 2) {
				return;
			}
			link(*loaded.song, *loaded.synth);
			expect(turn(route_of(loaded, loaded.clips[0]), kStrength)).to_be_true();
			end_step();
			fill(loaded, loaded.clips[0]);
			expect(turn(route_of(loaded, loaded.clips[0]), 0)).to_be_true();
			end_step();
			(void)facts().param_value(route_of(loaded, loaded.clips[0]));
			(void)facts().clip_param_value(route_of(loaded, loaded.clips[0]), 0);
			(void)deluge::ports::host_ports().controls_sink->make_param(route_of(loaded, loaded.clips[0]));
			expect(cables_in(loaded, loaded.clips[0])).to_equal(std::size_t{project::kMaxRoutesPerSet});
			spec::make_current(nullptr);
		});

		it("MidiFollowShowsTheSharedBaselineWithTrackLink", _ {
			Loaded loaded = open({lpf(0x10000000), lpf(0x30000000)});
			expect(loaded.clips.size()).to_equal(std::size_t{2});
			if (loaded.clips.size() != 2) {
				return;
			}
			link(*loaded.song, *loaded.synth);
			expect(std::pair{facts().clip_param_value(lpf_of(loaded, loaded.clips[0]), std::nullopt),
			                 facts().clip_param_value(lpf_of(loaded, loaded.clips[1]), std::nullopt)})
			    .to_equal(std::pair{std::optional{kBaseline}, std::optional{kBaseline}});
			spec::make_current(nullptr);
		});

		it("MidiFollowShowsAClipNotPlayingAtItsClipValue", _ {
			Loaded loaded = open({lpf(0x10000000), lpf(0x30000000)});
			expect(loaded.clips.size()).to_equal(std::size_t{2});
			if (loaded.clips.size() != 2) {
				return;
			}
			expect(facts().clip_param_value(lpf_of(loaded, loaded.clips[1]), std::nullopt))
			    .to_equal(std::optional{0x30000000});
			spec::make_current(nullptr);
		});

		it("ControlReadDoesNotCreateMissingCCOrAllocateAutomation", _ {
			std::string xml = fixture("MIDI_LAYERED.XML");
			Song* song = spec::load_song(xml);
			expect(song).not_().to_be_null();
			if (song == nullptr) {
				return;
			}
			spec::make_current(song);
			MIDIInstrument* midi = nullptr;
			for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
				if (output->type == OutputType::MIDI_OUT) {
					midi = static_cast<MIDIInstrument*>(output);
				}
			}
			const std::vector<Clip*> clips = midi != nullptr ? clips_of(*song, midi) : std::vector<Clip*>{};
			expect(clips.empty()).to_equal(false);
			if (clips.empty()) {
				return;
			}
			{
				const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
				song->project.output_structure.write(*midi->id(), deluge::edits::sink<deluge::project::OutputRecords>(song->project))->track_link = true;
			}
			const project::ParamAddress cc7{.owner = project::OwnerId::clip(clips[0]->id()),
			                                .space = project::ParamSpace::MIDI_CC,
			                                .id = deluge::plugin::ParamId{7}};
			const std::size_t before = song->project.clip_params.find(clips[0]->id())->midi_params.size();
			expect(facts().param_value(cc7)).to_equal(std::optional{0});
			expect(song->project.clip_params.find(clips[0]->id())->midi_params.size()).to_equal(before);
			spec::make_current(nullptr);
		});
	});
});
// clang-format on

CPPSPEC_SPEC(track_link_display)
