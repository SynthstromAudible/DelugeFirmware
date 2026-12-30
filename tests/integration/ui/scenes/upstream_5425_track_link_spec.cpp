// #5425's tests of linked edits and their undo (tests/unit/parameters, README rows sorted to c-ii), ported onto the
// model through the app's sink: a linked turn moves the track's baseline, its undo gives back the baseline before, and
// a preset save between the two moves the undo's baseline with it, keeping in a shift of every clip's offset what an
// int32 baseline cannot hold.

#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "model/action/action_logger.h"
#include "model/edits/write_recorder.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "plugin/types/param.h"
#include "ports/host_ports.h"
#include "ports/session_root.h"
#include "project/baselines.h"
#include "project/capture_stores.h"
#include "project/doc_output.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "project/param_automation.h"

#include "project/param_node.h"
#include "support/layered_songs.h"
#include "support/song_fixture.h"

#include "ui/controls/sink.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"

import deluge.instruments.classic.params;

using namespace deluge::ui::scenes;
using namespace deluge::ui::scenes::spec::layered;
namespace project = deluge::project;
namespace ip = deluge::instruments::classic::params;
using deluge::ui::controls::Resolution;

namespace {

constexpr int32_t kMin = std::numeric_limits<int32_t>::min();
constexpr int32_t kMax = std::numeric_limits<int32_t>::max();

/// Clip 2's filter frequency: 0x01000000 over the track's 0x20000000, ramping to 0x30000000 over the clip.
constexpr const char* kAutomated = R"(lpfFrequency="0x2100000021000000000000003000000080000300")";

/// @p clips loaded as layered::load() loads them, on the session view: undo opens steps only on a root view.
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

project::ParamAddress param_of(const project::OwnerId& owner, const Clip* clip, deluge::plugin::ParamId id) {
	return {.owner = owner, .space = project::ParamSpace::ENGINE, .id = id, .clip_id = clip->id()};
}

project::ParamAddress lpf_of(const project::OwnerId& owner, const Clip* clip) {
	return param_of(owner, clip, ip::kLpfFrequency);
}

bool turn(const project::ParamAddress& address, int32_t value) {
	return deluge::ports::host_ports().controls_sink->write_param(address, value, 0, 0, Resolution::Knob);
}

/// The value @p address holds: its clip value over its owner's baseline, unclamped.
std::optional<int64_t> held(Song& song, const project::ParamAddress& address) {
	const project::DocAutoParam* lane = song.project.resolve_param(address, deluge::edits::recorder());
	return lane != nullptr ? std::optional{project::clip_value(project::baseline_for(song.project, address), *lane)}
	                       : std::nullopt;
}

/// @p address's lane as offsets: its clip offset, then each node's.
std::vector<int64_t> offsets_of(Song& song, const project::ParamAddress& address) {
	std::vector<int64_t> out;
	if (const project::DocAutoParam* lane = song.project.resolve_param(address, deluge::edits::recorder())) {
		out.push_back(lane->clip_offset);
		for (const project::RelativeParamNode& node : lane->nodes()) {
			out.push_back(node.offset());
		}
	}
	return out;
}

void end_step() {
	actionLogger.closeAction(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE);
}

bool undo() {
	return actionLogger.revert(BEFORE, false, false);
}

bool redo() {
	return actionLogger.revert(AFTER, false, false);
}

} // namespace

// clang-format off
describe upstream_5425_track_link("#5425's linked edits and their undo", ${
	it("UndoPreservesScalarOvershootAfterLinkedBaselineChange", _ {
		for (const int direction : {-1, 1}) {
			Loaded loaded = open({lpf(0x20000000)});
			expect(loaded.clips.size()).to_equal(std::size_t{1});
			if (loaded.clips.empty()) {
				return;
			}
			Song& song = *loaded.song;
			const project::ParamAddress clip = lpf_of(loaded.owner, loaded.clips[0]);
			link(song, *loaded.synth);
			expect(turn(clip, 0)).to_be_true();
			end_step();
			link(song, *loaded.synth, false);
			expect(turn(clip, direction * 100)).to_be_true();
			end_step();
			// A linked edit saturates the clip's value; the clip's own edit then takes it to 0
			link(song, *loaded.synth);
			expect(turn(clip, direction > 0 ? kMax : kMin)).to_be_true();
			end_step();
			link(song, *loaded.synth, false);
			expect(turn(clip, 0)).to_be_true();
			end_step();
			expect(undo()).to_be_true();
			expect(offsets_of(song, clip)).to_equal(std::vector<int64_t>{direction * 100});
			expect(undo()).to_be_true();
			expect(held(song, clip)).to_equal(std::optional<int64_t>{direction * 100});
			expect(redo()).to_be_true();
			expect(undo()).to_be_true();
			expect(held(song, clip)).to_equal(std::optional<int64_t>{direction * 100});
			spec::make_current(nullptr);
		}
	});

	it("UndoPreservesAutomatedScalarOvershootAndRelativeNodes", _ {
		Loaded loaded = open({kAutomated});
		expect(loaded.clips.size()).to_equal(std::size_t{1});
		if (loaded.clips.empty()) {
			return;
		}
		Song& song = *loaded.song;
		const project::ParamAddress clip = lpf_of(loaded.owner, loaded.clips[0]);
		const std::vector<int64_t> lane = offsets_of(song, clip);
		const std::optional<int64_t> value = held(song, clip);
		link(song, *loaded.synth);
		expect(turn(clip, kMax)).to_be_true();
		end_step();
		link(song, *loaded.synth, false);
		expect(turn(clip, 0)).to_be_true();
		end_step();
		expect(undo()).to_be_true();
		expect(offsets_of(song, clip)).to_equal(lane);
		expect(undo()).to_be_true();
		expect(held(song, clip)).to_equal(value);
		expect(offsets_of(song, clip)).to_equal(lane);
		spec::make_current(nullptr);
	});

	it("RebasedLinkedUndoRestoresTheEffectiveValue", _ {
		// The track at 0x20000000, the clip 0x05000000 over it
		Loaded loaded = open({lpf(0x25000000)});
		expect(loaded.clips.size()).to_equal(std::size_t{1});
		if (loaded.clips.empty()) {
			return;
		}
		Song& song = *loaded.song;
		const project::ParamAddress clip = lpf_of(loaded.owner, loaded.clips[0]);
		link(song, *loaded.synth);
		expect(turn(clip, 0x21000000)).to_be_true();
		end_step();
		expect(held(song, clip)).to_equal(std::optional<int64_t>{0x26000000});
		(void)save_preset(*loaded.synth, *loaded.clips[0], OutputType::SYNTH);
		expect(song.project.baselines.param(loaded.owner, ip::kLpfFrequency)).to_equal(0x26000000);
		expect(held(song, clip)).to_equal(std::optional<int64_t>{0x26000000});
		expect(undo()).to_be_true();
		expect(held(song, clip)).to_equal(std::optional<int64_t>{0x25000000});
		spec::make_current(nullptr);
	});

	it("LinkedUndoKeepsWhatARebasedBaselineCannotHoldAsAnOffsetShift", _ {
		Loaded loaded = open({lpf(0x20000000), lpf(0x20000000)});
		expect(loaded.clips.size()).to_equal(std::size_t{2});
		if (loaded.clips.size() != 2) {
			return;
		}
		Song& song = *loaded.song;
		const project::ParamAddress kept = lpf_of(loaded.owner, loaded.clips[0]);
		const project::ParamAddress saved = lpf_of(loaded.owner, loaded.clips[1]);
		const project::ParamAddress resonance = param_of(loaded.owner, loaded.clips[0], ip::kLpfResonance);
		link(song, *loaded.synth);
		expect(turn(kept, kMin)).to_be_true();
		end_step();
		// A linked edit moved the baseline from its minimum to its maximum
		expect(turn(kept, kMax)).to_be_true();
		end_step();
		// The saved clip sits near the minimum: its value becomes the baseline
		project::DocAutoParam* lane = song.project.resolve_param(saved, deluge::edits::recorder());
		expect(lane).not_().to_be_null();
		if (lane == nullptr) {
			return;
		}
		lane->clip_offset = int64_t{kMin} + 10 - kMax;
		const std::vector<int64_t> unrelated = offsets_of(song, resonance);
		(void)save_preset(*loaded.synth, *loaded.clips[1], OutputType::SYNTH);
		expect(song.project.baselines.param(loaded.owner, ip::kLpfFrequency)).to_equal(kMin + 10);
		expect(held(song, kept)).to_equal(std::optional<int64_t>{kMin + 10});
		// Undo moves every clip down by what the edit did, past what the baseline can hold
		constexpr int64_t kEdit = int64_t{kMax} - kMin;
		expect(undo()).to_be_true();
		expect(song.project.baselines.param(loaded.owner, ip::kLpfFrequency)).to_equal(kMin);
		expect(std::pair{held(song, kept), held(song, saved)})
		    .to_equal(std::pair{std::optional<int64_t>{kMin + 10 - kEdit}, std::optional<int64_t>{kMin + 10 - kEdit}});
		expect(redo()).to_be_true();
		expect(song.project.baselines.param(loaded.owner, ip::kLpfFrequency)).to_equal(kMin + 10);
		expect(std::pair{held(song, kept), held(song, saved)})
		    .to_equal(std::pair{std::optional<int64_t>{kMin + 10}, std::optional<int64_t>{kMin + 10}});
		// Values over other baselines are not shifted
		expect(offsets_of(song, resonance)).to_equal(unrelated);
		spec::make_current(nullptr);
	});

	it("a Track Link turn's undo keeps another baseline turned since without a step", _ {
		Loaded loaded = open({lpf(0x25000000)});
		expect(loaded.clips.size()).to_equal(std::size_t{1});
		if (loaded.clips.empty()) {
			return;
		}
		Song& song = *loaded.song;
		const int32_t frequency = song.project.baselines.param(loaded.owner, ip::kLpfFrequency);
		link(song, *loaded.synth);
		expect(turn(lpf_of(loaded.owner, loaded.clips[0]), 0x21000000)).to_be_true();
		end_step();
		{
			const project::LaneWriteScope runtime{project::LaneWrite::Runtime}; // a write no step holds
			project::set_baseline(song.project, loaded.owner, ip::kLpfResonance, 0x11000000, deluge::edits::recorder());
		}
		expect(undo()).to_be_true();
		expect(song.project.baselines.param(loaded.owner, ip::kLpfFrequency)).to_equal(frequency);
		expect(song.project.baselines.param(loaded.owner, ip::kLpfResonance)).to_equal(0x11000000);
		spec::make_current(nullptr);
	});

	it("a Track Link turn's undo is refused where its baseline changed since", _ {
		Loaded loaded = open({lpf(0x25000000)});
		expect(loaded.clips.size()).to_equal(std::size_t{1});
		if (loaded.clips.empty()) {
			return;
		}
		Song& song = *loaded.song;
		link(song, *loaded.synth);
		expect(turn(lpf_of(loaded.owner, loaded.clips[0]), 0x21000000)).to_be_true();
		end_step();
		{
			const project::LaneWriteScope runtime{project::LaneWrite::Runtime}; // a write no step holds
			project::set_baseline(song.project, loaded.owner, ip::kLpfFrequency, 0x11000000, deluge::edits::recorder());
		}
		expect(undo()).to_be_false();
		expect(song.project.baselines.param(loaded.owner, ip::kLpfFrequency)).to_equal(0x11000000);
		spec::make_current(nullptr);
	});

	it("ALinkedEditOfAFixedParameterBindsNoBoundClip", _ {
		// #5425 binds no clip again on each linked detent; here a linked edit changes no clip's lanes at all
		Loaded loaded = open({lpf(0x20000000), kAutomated});
		expect(loaded.clips.size()).to_equal(std::size_t{2});
		if (loaded.clips.size() != 2) {
			return;
		}
		Song& song = *loaded.song;
		link(song, *loaded.synth);
		const auto lanes = [&] {
			std::vector<std::vector<int64_t>> out;
			for (const Clip* clip : loaded.clips) {
				for (const deluge::plugin::ParamId id : {ip::kLpfFrequency, ip::kLpfResonance, ip::kVolume}) {
					out.push_back(offsets_of(song, param_of(loaded.owner, clip, id)));
				}
			}
			return out;
		};
		const std::vector<std::vector<int64_t>> before = lanes();
		const project::ParamAddress clip = lpf_of(loaded.owner, loaded.clips[0]);
		expect(turn(clip, 0x30000000)).to_be_true();
		expect(turn(clip, 0x38000000)).to_be_true();
		expect(song.project.baselines.param(loaded.owner, ip::kLpfFrequency)).to_equal(0x38000000);
		expect(lanes()).to_equal(before);
		spec::make_current(nullptr);
	});
});

// clang-format on

CPPSPEC_SPEC(upstream_5425_track_link)
