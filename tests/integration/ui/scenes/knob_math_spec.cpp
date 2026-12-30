// The gold knob's position, from the param's descriptor: the same knob position, value, middle and bipolar answers as
// the engine's own param collections give, for every param of the Deluge's and the global effectable's tables, a
// patch cable, the three expression dimensions and a MIDI CC.

#include "definitions_cxx.hpp"
#include "model/project_bridge/lane_target.h"
#include "modulation/params/param_behaviour.h"
#include "plugin/types/param.h"
#include "project/param_address.h"
#include "project/while_recording.h"
#include "support/lane_stacks.h"
#include "ui/controls/knob_math.h"

#include "host/chains/params.h"
#include "instruments/classic/cables.h"

#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/set_patch_cable.h"
#include "model/instrument/midi_instrument.h"
#include "model/model_stack.h"
#include "model/project_bridge/param_stack.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/param.h"
#include "modulation/params/param_collection.h"
#include "modulation/params/param_manager.h"
#include "modulation/patch/patch_cable.h"
#include "processing/sound/sound_instrument.h"

#include "support/song_fixture.h"

#include "support/current_song.h"
#include <array>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <optional>
#include <string>
#include <vector>

#include "cppspec.hpp"

import deluge.instruments.classic.params;

namespace {

using deluge::plugin::ParamInfo;
using deluge::project::OwnerId;
using deluge::project::ParamAddress;
using deluge::project::ParamSpace;
namespace controls = deluge::ui::controls;

constexpr std::array<int32_t, 7> kValues{std::numeric_limits<int32_t>::min(), -(1 << 30), -1, 0, 1, 1 << 30,
                                         std::numeric_limits<int32_t>::max()};

/// @brief Where the knob math and the engine first disagree at @p address, or empty.
std::string disagreement(::Song& song, const ParamAddress& address, const ParamInfo* info) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithAutoParam* stack = deluge::test::param_stack_at(song, address, memory);
	if (stack == nullptr || stack->autoParam == nullptr) {
		return "no stack for id " + std::to_string(address.id.value);
	}
	ParamCollection* collection = stack->paramCollection;
	const std::string at = "id " + std::to_string(address.id.value) + ": ";
	for (const int32_t value : kValues) {
		if (deluge::modulation::params::knob_pos_for(stack->kind, stack->paramId, value)
		    != controls::knob_pos_of(address, info, value)) {
			return at + "knob position of " + std::to_string(value);
		}
	}
	for (int32_t knob = -64; knob <= 64; knob++) {
		if (deluge::modulation::params::value_for_knob(stack->kind, stack->paramId, knob)
		    != controls::value_of_knob(address, info, knob)) {
			return at + "value of knob " + std::to_string(knob);
		}
	}
	const bool middle = deluge::modulation::params::indicates_middle(stack->kind, stack->paramId);
	const bool stutter = address.space == ParamSpace::ENGINE && info != nullptr && info->file_name == "stutterRate";
	if (!stutter && middle != controls::indicates_middle(address, info, false, false)) {
		return at + "indicates middle";
	}
	const bool bipolar = deluge::modulation::params::isParamBipolar(collection->getParamKind(), stack->paramId);
	if (bipolar != controls::bipolar(address, info)) {
		return at + "bipolar";
	}
	return {};
}

} // namespace

// clang-format off
describe knob_math("the gold knob's position, from the param's descriptor", ${
	it("agrees with the engine for every Deluge param, a patch cable, expression 0-2 and a MIDI CC", _ {
		deluge::ui::scenes::spec::SongFixture f = deluge::ui::scenes::spec::make_synth_song();
		Song* const before = currentSong;
		deluge::test::make_current(f.song);
		const OwnerId synth = OwnerId::instrument(*f.instrument->id());
		std::vector<std::string> found;
		for (const ParamInfo& info : deluge::instruments::classic::params::kParams) {
			const ParamAddress address{.owner = synth, .space = ParamSpace::ENGINE, .id = info.id, .clip_id = f.clip->id()};
			if (std::string why = disagreement(*f.song, address, &info); !why.empty()) {
				found.push_back(why);
			}
		}
		// A cable: LFO 1 to pitch, made first.
		const std::optional<deluge::plugin::ParamId> depth = deluge::instruments::classic::cable_depth_id(
		    deluge::instruments::classic::PatchSource::LfoGlobal1, deluge::instruments::classic::params::kPitch);
		expect(depth.has_value()).to_be_true();
		if (depth) {
			const ParamAddress cable{.owner = synth, .space = ParamSpace::ENGINE, .id = *depth, .clip_id = f.clip->id()};
			deluge::edits::Context ctx{*f.song, f.song->project};
			deluge::edits::SetPatchCable make{cable, 1 << 28, Polarity::Bipolar, deluge::project::WhileRecording::Record};
			expect(deluge::edits::apply(ctx, make)).to_equal(Error::NONE);
			if (std::string why = disagreement(*f.song, cable, nullptr); !why.empty()) {
				found.push_back("cable " + why);
			}
		}
		// The expression dimensions, once the clip has its set.
		(void)f.clip->paramManager.getOrCreateExpressionParamSet();
		for (uint32_t dimension = 0; dimension < 3; dimension++) {
			const ParamAddress expression{
			    .owner = synth, .space = ParamSpace::EXPRESSION, .id = {dimension}, .clip_id = f.clip->id()};
			if (std::string why = disagreement(*f.song, expression, nullptr); !why.empty()) {
				found.push_back("expression " + why);
			}
		}
		for (const std::string& why : found) {
			std::fputs(("KNOB-MATH " + why + "\n").c_str(), stdout);
		}
		expect(found.empty()).to_be_true();
		deluge::test::make_current(before);
	});

	it("agrees with the engine for every global-effectable param", _ {
		deluge::ui::scenes::spec::SongFixture f = deluge::ui::scenes::spec::make_synth_song();
		Song* const before = currentSong;
		deluge::test::make_current(f.song);
		std::vector<std::string> found;
		for (const ParamInfo& info : deluge::host::chains::kParams) {
			const ParamAddress address{.owner = OwnerId::song(), .space = ParamSpace::ENGINE, .id = info.id};
			if (std::string why = disagreement(*f.song, address, &info); !why.empty()) {
				found.push_back(why);
			}
		}
		for (const std::string& why : found) {
			std::fputs(("KNOB-MATH global " + why + "\n").c_str(), stdout);
		}
		expect(found.empty()).to_be_true();
		deluge::test::make_current(before);
	});

	it("agrees with the engine for a MIDI CC", _ {
		deluge::ui::scenes::spec::SongFixture f = deluge::ui::scenes::spec::make_midi_song();
		Song* const before = currentSong;
		deluge::test::make_current(f.song);
		auto* midi = static_cast<MIDIInstrument*>(f.instrument);
		(void)midi->learnedLaneFor(*f.song, {.owner = OwnerId::clip(f.clip->id())}, 74, true);
		const ParamAddress cc{.owner = OwnerId::clip(f.clip->id()), .space = ParamSpace::MIDI_CC, .id = {74}};
		const std::string why = disagreement(*f.song, cc, nullptr);
		if (!why.empty()) {
			std::fputs(("KNOB-MATH cc " + why + "\n").c_str(), stdout);
		}
		expect(why.empty()).to_be_true();
		deluge::test::make_current(before);
	});

	it("indicates the middle of a stutter rate unless it is quantized, or while stuttering", _ {
		const ParamInfo* rate =
		    deluge::plugin::find_param(deluge::host::chains::kParams, deluge::host::chains::param::kStutterRate);
		const ParamAddress address{.owner = OwnerId::song(), .space = ParamSpace::ENGINE, .id = rate->id};
		expect(controls::indicates_middle(address, rate, false, false)).to_be_true();
		expect(controls::indicates_middle(address, rate, true, false)).to_be_false();
		expect(controls::indicates_middle(address, rate, true, true)).to_be_true();
	});

	it("turns as the gold knob does", _ {
		using controls::KnobKind;
		expect(controls::turn(KnobKind::Param, 0, 1)).to_equal(1);
		expect(controls::turn(KnobKind::Param, 64, 1)).to_equal(64);
		expect(controls::turn(KnobKind::Param, -64, -1)).to_equal(-64);
		expect(controls::turn(KnobKind::MidiCc, 63, 1)).to_equal(63);
		expect(controls::turn(KnobKind::Cable, -192, -1)).to_equal(-192);
		expect(controls::turn(KnobKind::Cable, -100, -1)).to_equal(-101);
		const ParamAddress cc{.space = ParamSpace::MIDI_CC, .id = {74}};
		expect(controls::knob_kind(cc)).to_equal(KnobKind::MidiCc);
	});
});
// clang-format on

CPPSPEC_SPEC(knob_math)
