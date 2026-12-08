// Parameter values through the firmware's own controls, read where its sound engine reads them (render_values.h),
// against values recorded from main: each gold knob of a synth, a kit's drum, a kit, an audio output, the song and a
// MIDI clip, swept through its range, MIDI CCs learned to parameters of each kind, absolute and relative, and a
// parameter number which is portamento to a sound and the mod FX rate to a kit or audio output. A change to the
// parameter code should leave each value as it's recorded here; a fix which changes one updates it in its own diff.
#include "CppUTest/TestHarness.h"
#include "gui/views/view.h"
#include "instruments.h"
#include "modulation/params/param_descriptor.h"
#include "render_values.h"
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace {
// Checks values read against those recorded from main, naming what they're of. A difference shows every value read.
void checkRecorded(std::string const& what, std::span<const int32_t> recorded, std::span<const int32_t> read) {
	if (std::ranges::equal(recorded, read)) {
		return;
	}
	std::string shown = what + ": read {";
	for (int32_t value : read) {
		shown += std::to_string(value) + ", ";
	}
	FAIL((shown + "}").c_str());
}

// The positions of a gold knob each value is recorded at: the ends of its range, its middle and either side of it.
constexpr std::array<int32_t, 7> kPositions{-64, -32, -1, 0, 1, 32, 64};
// A route's knob runs from -192 to 64, with no strength at -64 (View::calculateKnobPosForModEncoderTurn()).
constexpr std::array<int32_t, 7> kRoutePositions{-192, -128, -65, -64, -63, 0, 64};
// A MIDI CC's knob stops at 63.
constexpr std::array<int32_t, 7> kMidiPositions{-64, -32, -1, 0, 1, 32, 63};

// The ID of a route's strength, as a knob reaches it.
constexpr int32_t routeId(PatchSource source, int32_t param) {
	ParamDescriptor descriptor;
	descriptor.setToHaveParamAndSource(param, source);
	return static_cast<int32_t>(descriptor.data);
}

struct KnobRecord {
	int32_t mode;
	int32_t knob;
	params::Kind kind;
	int32_t param;
	std::array<int32_t, 7> values;
};
// A row of a recorded table.
constexpr KnobRecord knob(int32_t mode, int32_t which, params::Kind kind, int32_t param,
                          std::array<int32_t, 7> values) {
	return {.mode = mode, .knob = which, .kind = kind, .param = param, .values = values};
}

// The positions a knob of a kind is recorded at.
std::span<const int32_t> positionsFor(params::Kind kind) {
	if (kind == params::Kind::PATCH_CABLE) {
		return kRoutePositions;
	}
	if (kind == params::Kind::MIDI) {
		return kMidiPositions;
	}
	return kPositions;
}

// Turns gold knob k of what's active as the encoders do (View::modEncoderAction()): down past the bottom of its range,
// then up one detent at a time to the top. Reads the value rendered at each of the knob's positions above. A knob with
// nothing assigned is left out.
std::optional<KnobRecord> sweepKnob(ModControllable& controls, int32_t mode, int32_t k) {
	// A turn stops at the middle of a knob's range on its way through (ContinuousEncoder::stopAtCenter()).
	for (int32_t turn = 0; turn < 3; ++turn) {
		view.modEncoderAction(k, -256);
	}
	ModelStackWithAutoParam* stack = controls.getParamFromModEncoder(k, &view.activeModControllableModelStack);
	if (stack == nullptr || stack->autoParam == nullptr) {
		return std::nullopt;
	}
	KnobRecord record{
	    .mode = mode, .knob = k, .kind = stack->paramCollection->getParamKind(), .param = stack->paramId, .values = {}};
	std::span<const int32_t> positions = positionsFor(record.kind);
	size_t next = 0;
	for (int32_t position = positions.front(); position <= positions.back(); ++position) {
		if (position != positions.front()) {
			view.modEncoderAction(k, 1);
		}
		if (position == positions[next]) {
			stack = controls.getParamFromModEncoder(k, &view.activeModControllableModelStack);
			record.values.at(next++) = render_values::of(stack);
		}
	}
	// At the top, a further turn changes nothing.
	view.modEncoderAction(k, 1);
	stack = controls.getParamFromModEncoder(k, &view.activeModControllableModelStack);
	LONGS_EQUAL(record.values.back(), render_values::of(stack));
	return record;
}

// Sweeps each gold knob of what a clip, or the song, has active, in each of its modes.
std::vector<KnobRecord> sweepKnobs(TimelineCounter* owner) {
	view.setActiveModControllableTimelineCounter(owner);
	ModControllable* controls = view.activeModControllableModelStack.modControllable;
	CHECK(controls != nullptr);
	uint8_t* mode = controls->getModKnobMode();
	CHECK(mode != nullptr);
	std::vector<KnobRecord> records;
	for (int32_t m = 0; m < kNumModButtons; ++m) {
		*mode = m;
		for (int32_t k = 0; k < kNumPhysicalModKnobs; ++k) {
			if (std::optional<KnobRecord> record = sweepKnob(*controls, m, k)) {
				records.push_back(*record);
			}
		}
	}
	*mode = 0;
	view.setActiveModControllableTimelineCounter(nullptr);
	return records;
}

void checkKnobs(char const* owner, std::span<const KnobRecord> recorded, std::span<const KnobRecord> read) {
	std::string shown;
	bool same = recorded.size() == read.size();
	for (size_t i = 0; i < read.size(); ++i) {
		KnobRecord const& r = read[i];
		same = same && r.mode == recorded[i].mode && r.knob == recorded[i].knob && r.kind == recorded[i].kind
		       && r.param == recorded[i].param && r.values == recorded[i].values;
		shown += "{" + std::to_string(r.mode) + ", " + std::to_string(r.knob) + ", "
		         + std::to_string(static_cast<int32_t>(r.kind)) + ", " + std::to_string(r.param) + ", {";
		for (int32_t value : r.values) {
			shown += std::to_string(value) + ", ";
		}
		shown += "}},\n";
	}
	if (!same) {
		FAIL((std::string(owner) + ": read\n" + shown).c_str());
	}
}

// A CC's values as learned knobs are tested with: each end, the middle and either side of it, and between.
constexpr std::array<uint8_t, 9> kAbsoluteCCs{0, 1, 32, 63, 64, 65, 96, 126, 127};
// A relative controller's steps: up, down past where it began, and bigger steps each way.
constexpr std::array<uint8_t, 9> kRelativeCCs{1, 1, 127, 127, 127, 10, 118, 2, 126};

// A parameter a CC is learned to, and how the sound engine reads it.
struct LearnedTarget {
	char const* name;
	ModControllableAudio* owner;
	ParamDescriptor descriptor;
	std::function<int32_t()> read;
};
LearnedTarget target(char const* name, ModControllableAudio* owner, ParamDescriptor descriptor,
                     std::function<int32_t()> read) {
	return {.name = name, .owner = owner, .descriptor = descriptor, .read = std::move(read)};
}

ParamDescriptor only(int32_t param) {
	ParamDescriptor descriptor;
	descriptor.setToHaveParamOnly(param);
	return descriptor;
}
ParamDescriptor route(PatchSource source, int32_t param) {
	ParamDescriptor descriptor;
	descriptor.setToHaveParamAndSource(param, source);
	return descriptor;
}

// A parameter of each kind a CC can be learned to, on each instrument: a synth's and a drum's patched parameters of a
// voice and of the whole sound, linear, exponential and of volume, a sound's own unpatched parameters and those every
// output has, a route's strength, and a kit's and audio output's unpatched parameters.
std::vector<LearnedTarget> learnedTargets(Instruments& world) {
	auto synth = [&world](int32_t p) {
		return [&world, p] { return render_values::patched(*world.synth, world.synth_clip->paramManager, p); };
	};
	auto drum = [&world](int32_t p) {
		return [&world, p] { return render_values::patched(*world.drum, world.row->paramManager, p); };
	};
	auto unpatched = [](ParamManager& manager, int32_t p) {
		return [&manager, p] { return render_values::unpatched(manager, p); };
	};
	ParamManager& synth_params = world.synth_clip->paramManager;
	ParamManager& kit_params = world.kit_clip->paramManager;
	ParamManager& audio_params = world.audio_clip->paramManager;
	return {
	    target("synth pan", world.synth, only(params::LOCAL_PAN), synth(params::LOCAL_PAN)),
	    target("synth LPF frequency", world.synth, only(params::LOCAL_LPF_FREQ), synth(params::LOCAL_LPF_FREQ)),
	    target("synth LPF resonance", world.synth, only(params::LOCAL_LPF_RESONANCE),
	           synth(params::LOCAL_LPF_RESONANCE)),
	    target("synth attack", world.synth, only(params::LOCAL_ENV_0_ATTACK), synth(params::LOCAL_ENV_0_ATTACK)),
	    target("synth oscillator A volume", world.synth, only(params::LOCAL_OSC_A_VOLUME),
	           synth(params::LOCAL_OSC_A_VOLUME)),
	    target("synth volume", world.synth, only(params::GLOBAL_VOLUME_POST_FX), synth(params::GLOBAL_VOLUME_POST_FX)),
	    target("synth delay rate", world.synth, only(params::GLOBAL_DELAY_RATE), synth(params::GLOBAL_DELAY_RATE)),
	    target("synth portamento", world.synth, only(params::UNPATCHED_START + params::UNPATCHED_PORTAMENTO),
	           unpatched(synth_params, params::UNPATCHED_PORTAMENTO)),
	    target("synth arp gate", world.synth, only(params::UNPATCHED_START + params::UNPATCHED_ARP_GATE),
	           unpatched(synth_params, params::UNPATCHED_ARP_GATE)),
	    target("synth bitcrushing", world.synth, only(params::UNPATCHED_START + params::UNPATCHED_BITCRUSHING),
	           unpatched(synth_params, params::UNPATCHED_BITCRUSHING)),
	    target("synth LFO 1 to pitch", world.synth, route(PatchSource::LFO_GLOBAL_1, params::LOCAL_PITCH_ADJUST),
	           synth(params::LOCAL_PITCH_ADJUST)),
	    target("drum LPF frequency", world.drum, only(params::LOCAL_LPF_FREQ), drum(params::LOCAL_LPF_FREQ)),
	    target("drum volume", world.drum, only(params::GLOBAL_VOLUME_POST_FX), drum(params::GLOBAL_VOLUME_POST_FX)),
	    target("kit volume", world.kit, only(params::UNPATCHED_START + params::UNPATCHED_VOLUME),
	           unpatched(kit_params, params::UNPATCHED_VOLUME)),
	    target("kit mod FX rate", world.kit, only(params::UNPATCHED_START + params::UNPATCHED_MOD_FX_RATE),
	           unpatched(kit_params, params::UNPATCHED_MOD_FX_RATE)),
	    target("kit pitch", world.kit, only(params::UNPATCHED_START + params::UNPATCHED_PITCH_ADJUST),
	           unpatched(kit_params, params::UNPATCHED_PITCH_ADJUST)),
	    target("audio LPF frequency", world.audio, only(params::UNPATCHED_START + params::UNPATCHED_LPF_FREQ),
	           unpatched(audio_params, params::UNPATCHED_LPF_FREQ)),
	    target("audio delay amount", world.audio, only(params::UNPATCHED_START + params::UNPATCHED_DELAY_AMOUNT),
	           unpatched(audio_params, params::UNPATCHED_DELAY_AMOUNT)),
	    target("audio stutter rate", world.audio, only(params::UNPATCHED_START + params::UNPATCHED_STUTTER_RATE),
	           unpatched(audio_params, params::UNPATCHED_STUTTER_RATE)),
	};
}

// Sends each CC value in turn, on a CC learned to each target, and reads the target after each.
std::vector<int32_t> sendLearned(Instruments& world, LearnedTarget const& target, bool relative,
                                 std::span<const uint8_t> values) {
	constexpr uint8_t learned_cc = 40;
	CHECK(target.owner->learnKnob(&world.cable, target.descriptor, learned_cc, 0, 0, world.song));
	target.owner->midi_knobs.back().relative = relative;
	std::vector<int32_t> read;
	for (uint8_t value : values) {
		world.cc(learned_cc, value);
		read.push_back(target.read());
	}
	return read;
}
} // namespace

TEST_GROUP(GoldKnobValueTests){};

// clang-format off
// Recorded from main.
constexpr auto kSynthKnobs = std::to_array<KnobRecord>({
    knob(0, 0, params::Kind::PATCHED, params::LOCAL_PAN, {-1073741824, -536870912, -16777216, 0, 16777216, 536870912, 1073741820}),
    knob(0, 1, params::Kind::PATCHED, params::GLOBAL_VOLUME_POST_FX, {0, 33554432, 130056192, 134217728, 138444800, 301989888, 536821760}),
    knob(1, 0, params::Kind::PATCHED, params::LOCAL_LPF_RESONANCE, {0, 134217720, 264241144, 268435448, 272629752, 402653168, 536870896}),
    knob(1, 1, params::Kind::PATCHED, params::LOCAL_LPF_FREQ, {41234, 287173, 1882298, 2000000, 2125060, 13928752, 97005824}),
    knob(2, 0, params::Kind::PATCHED, params::LOCAL_ENV_0_RELEASE, {32702, 223, 82, 79, 77, 31, 7}),
    knob(2, 1, params::Kind::PATCHED, params::LOCAL_ENV_0_ATTACK, {262144, 32768, 4368, 4096, 3838, 512, 64}),
    knob(3, 0, params::Kind::PATCHED, params::GLOBAL_DELAY_FEEDBACK, {0, 536870912, 1056964608, 1073741824, 1090519040, 1610612736, 2147483632}),
    knob(3, 1, params::Kind::PATCHED, params::GLOBAL_DELAY_RATE, {1048576, 4194304, 16065792, 16777216, 17520128, 67108864, 268431328}),
    knob(4, 0, params::Kind::PATCHED, params::GLOBAL_REVERB_AMOUNT, {0, 33554432, 130056192, 134217728, 138444800, 301989888, 536821760}),
    knob(4, 1, params::Kind::PATCH_CABLE, routeId(PatchSource::SIDECHAIN, params::GLOBAL_VOLUME_POST_REVERB_SEND), {75497472, 102760448, 133693952, 134217728, 134742528, 169869312, 209715200}),
    knob(5, 0, params::Kind::PATCH_CABLE, routeId(PatchSource::LFO_GLOBAL_1, params::LOCAL_PITCH_ADJUST), {10276836, 14842364, 16776460, 16777216, 16777716, 18964212, 27389336}),
    knob(5, 1, params::Kind::PATCHED, params::GLOBAL_LFO_FREQ_1, {475, 7608, 111634, 121736, 132756, 1947776, 31164416}),
    knob(6, 0, params::Kind::UNPATCHED_SOUND, params::UNPATCHED_PORTAMENTO, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(6, 1, params::Kind::UNPATCHED_SOUND, params::UNPATCHED_STUTTER_RATE, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(7, 0, params::Kind::UNPATCHED_SOUND, params::UNPATCHED_BITCRUSHING, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(7, 1, params::Kind::UNPATCHED_SOUND, params::UNPATCHED_SAMPLE_RATE_REDUCTION, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
});
constexpr auto kDrumKnobs = std::to_array<KnobRecord>({
    knob(0, 0, params::Kind::PATCHED, params::LOCAL_PAN, {-1073741824, -536870912, -16777216, 0, 16777216, 536870912, 1073741820}),
    knob(0, 1, params::Kind::PATCHED, params::GLOBAL_VOLUME_POST_FX, {0, 33554432, 130056192, 134217728, 138444800, 301989888, 536821760}),
    knob(1, 0, params::Kind::PATCHED, params::LOCAL_LPF_RESONANCE, {0, 134217720, 264241144, 268435448, 272629752, 402653168, 536870896}),
    knob(1, 1, params::Kind::PATCHED, params::LOCAL_LPF_FREQ, {41234, 287173, 1882298, 2000000, 2125060, 13928752, 97005824}),
    knob(2, 0, params::Kind::PATCHED, params::LOCAL_ENV_0_RELEASE, {32702, 223, 82, 79, 77, 31, 7}),
    knob(2, 1, params::Kind::PATCHED, params::LOCAL_ENV_0_ATTACK, {262144, 32768, 4368, 4096, 3838, 512, 64}),
    knob(3, 0, params::Kind::PATCHED, params::GLOBAL_DELAY_FEEDBACK, {0, 536870912, 1056964608, 1073741824, 1090519040, 1610612736, 2147483632}),
    knob(3, 1, params::Kind::PATCHED, params::GLOBAL_DELAY_RATE, {1048576, 4194304, 16065792, 16777216, 17520128, 67108864, 268431328}),
    knob(4, 0, params::Kind::PATCHED, params::GLOBAL_REVERB_AMOUNT, {0, 33554432, 130056192, 134217728, 138444800, 301989888, 536821760}),
    knob(4, 1, params::Kind::PATCH_CABLE, routeId(PatchSource::SIDECHAIN, params::GLOBAL_VOLUME_POST_REVERB_SEND), {75497472, 102760448, 133693952, 134217728, 134742528, 169869312, 209715200}),
    knob(5, 0, params::Kind::PATCH_CABLE, routeId(PatchSource::LFO_GLOBAL_1, params::LOCAL_PITCH_ADJUST), {10276836, 14842364, 16776460, 16777216, 16777716, 18964212, 27389336}),
    knob(5, 1, params::Kind::PATCHED, params::GLOBAL_LFO_FREQ_1, {475, 7608, 111634, 121736, 132756, 1947776, 31164416}),
    knob(6, 0, params::Kind::PATCHED, params::LOCAL_PITCH_ADJUST, {1711833, 6847334, 26228060, 27389336, 28601820, 109557344, 438229312}),
    knob(6, 1, params::Kind::UNPATCHED_SOUND, params::UNPATCHED_STUTTER_RATE, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(7, 0, params::Kind::UNPATCHED_SOUND, params::UNPATCHED_BITCRUSHING, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(7, 1, params::Kind::UNPATCHED_SOUND, params::UNPATCHED_SAMPLE_RATE_REDUCTION, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
});
constexpr auto kKitKnobs = std::to_array<KnobRecord>({
    knob(0, 0, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_PAN, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(0, 1, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_VOLUME, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(1, 0, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_LPF_RES, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(1, 1, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_LPF_FREQ, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(3, 0, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_DELAY_AMOUNT, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(3, 1, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_DELAY_RATE, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(4, 0, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_REVERB_SEND_AMOUNT, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(4, 1, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_SIDECHAIN_VOLUME, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(5, 0, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_MOD_FX_FEEDBACK, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(5, 1, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_MOD_FX_RATE, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(6, 0, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_PITCH_ADJUST, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(6, 1, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_STUTTER_RATE, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(7, 0, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_BITCRUSHING, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(7, 1, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_SAMPLE_RATE_REDUCTION, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
});
constexpr auto kAudioKnobs = std::to_array<KnobRecord>({
    knob(0, 0, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_PAN, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(0, 1, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_VOLUME, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(1, 0, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_LPF_RES, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(1, 1, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_LPF_FREQ, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(3, 0, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_DELAY_AMOUNT, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(3, 1, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_DELAY_RATE, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(4, 0, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_REVERB_SEND_AMOUNT, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(4, 1, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_SIDECHAIN_VOLUME, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(5, 0, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_MOD_FX_FEEDBACK, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(5, 1, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_MOD_FX_RATE, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(6, 0, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_PITCH_ADJUST, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(6, 1, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_STUTTER_RATE, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(7, 0, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_BITCRUSHING, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(7, 1, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_SAMPLE_RATE_REDUCTION, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
});
constexpr auto kSongKnobs = std::to_array<KnobRecord>({
    knob(0, 0, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_PAN, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(0, 1, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_VOLUME, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(1, 0, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_LPF_RES, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(1, 1, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_LPF_FREQ, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(3, 0, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_DELAY_AMOUNT, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(3, 1, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_DELAY_RATE, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(4, 0, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_REVERB_SEND_AMOUNT, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(5, 0, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_MOD_FX_FEEDBACK, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(5, 1, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_MOD_FX_RATE, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(6, 1, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_STUTTER_RATE, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(7, 0, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_BITCRUSHING, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
    knob(7, 1, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_SAMPLE_RATE_REDUCTION, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2147483647}),
});
constexpr auto kMidiKnobs = std::to_array<KnobRecord>({
    knob(0, 0, params::Kind::MIDI, 70, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2113929216}),
    knob(0, 1, params::Kind::MIDI, 71, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2113929216}),
    knob(1, 0, params::Kind::MIDI, 72, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2113929216}),
    knob(1, 1, params::Kind::MIDI, 73, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2113929216}),
    knob(2, 0, params::Kind::MIDI, 74, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2113929216}),
    knob(2, 1, params::Kind::MIDI, 75, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2113929216}),
    knob(3, 0, params::Kind::MIDI, 76, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2113929216}),
    knob(3, 1, params::Kind::MIDI, 77, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2113929216}),
    knob(4, 0, params::Kind::MIDI, 78, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2113929216}),
    knob(4, 1, params::Kind::MIDI, 79, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2113929216}),
    knob(5, 0, params::Kind::MIDI, 80, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2113929216}),
    knob(5, 1, params::Kind::MIDI, 81, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2113929216}),
    knob(6, 0, params::Kind::MIDI, 82, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2113929216}),
    knob(6, 1, params::Kind::MIDI, 83, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2113929216}),
    knob(7, 0, params::Kind::MIDI, 84, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2113929216}),
    knob(7, 1, params::Kind::MIDI, 85, {-2147483648, -1073741824, -33554432, 0, 33554432, 1073741824, 2113929216}),
});
// clang-format on

// Each of a synth's gold knobs, in each mode, reaches the parameter or route it's assigned
// (Sound::modKnobs), and renders as recorded at each position.
TEST(GoldKnobValueTests, ASynthsKnobsRenderAsRecorded) {
	Instruments world;
	checkKnobs("synth", kSynthKnobs, sweepKnobs(world.synth_clip));
}

// A kit's clip turns its selected drum's knobs, without affect-entire, and the kit's own with it
// (InstrumentClip::getActiveModControllable()).
TEST(GoldKnobValueTests, AKitsDrumsKnobsAndItsOwnRenderAsRecorded) {
	Instruments world;
	world.kit->selectedDrum = world.drum;
	world.kit_clip->affectEntire = false;
	checkKnobs("drum", kDrumKnobs, sweepKnobs(world.kit_clip));
	world.kit_clip->affectEntire = true;
	checkKnobs("kit", kKitKnobs, sweepKnobs(world.kit_clip));
}

// An audio output's knobs, and the song's, which the session view turns with affect-entire on
// (Song::getActiveModControllable()), reach their unpatched parameters (GlobalEffectable::getParameterFromKnob()).
TEST(GoldKnobValueTests, AnAudioOutputsAndTheSongsKnobsRenderAsRecorded) {
	Instruments world;
	checkKnobs("audio", kAudioKnobs, sweepKnobs(world.audio_clip));
	world.song->affectEntire = true;
	checkKnobs("song", kSongKnobs, sweepKnobs(world.song));
}

// A MIDI clip's knobs, each assigned a CC as the user assigns one, reach their CCs and send as recorded.
TEST(GoldKnobValueTests, AMidiClipsKnobsSendAsRecorded) {
	Instruments world;
	InstrumentClip* clip = world.addMidiClip();
	auto* midi = static_cast<MIDIInstrument*>(clip->output);
	for (size_t knob = 0; knob < midi->modKnobCCAssignments.size(); ++knob) {
		midi->modKnobCCAssignments.at(knob) = static_cast<int8_t>(70 + knob);
	}
	checkKnobs("MIDI", kMidiKnobs, sweepKnobs(clip));
}

TEST_GROUP(LearnedCCValueTests){};

// clang-format off
// Recorded from main, a row for each of learnedTargets().
constexpr auto kAbsolute = std::to_array<std::array<int32_t, 9>>({
    {-1073741824, -1056964608, -536870912, -16777216, 0, 16777216, 536870912, 1040187392, 1073741820}, // synth pan
    {41234, 43812, 287173, 1882298, 2000000, 2125060, 13928752, 85924096, 97005824}, // synth LPF frequency
    {0, 4194296, 134217720, 264241144, 268435448, 272629752, 402653168, 528482288, 536870896}, // synth LPF resonance
    {262144, 245632, 32768, 4368, 4096, 3838, 512, 72, 64}, // synth attack
    {0, 32768, 33554432, 130056192, 134217728, 138444800, 301989888, 520224768, 536821760}, // synth oscillator A volume
    {0, 32768, 33554432, 130056192, 134217728, 138444800, 301989888, 520224768, 536821760}, // synth volume
    {1048576, 1095008, 4194304, 16065792, 16777216, 17520128, 67108864, 246157312, 268431328}, // synth delay rate
    {-2147483648, -2113929216, -1073741824, -33554432, 0, 33554432, 1073741824, 2080374784, 2147483647}, // synth portamento
    {-2147483648, -2113929216, -1073741824, -33554432, 0, 33554432, 1073741824, 2080374784, 2147483647}, // synth arp gate
    {-2147483648, -2113929216, -1073741824, -33554432, 0, 33554432, 1073741824, 2080374784, 2147483647}, // synth bitcrushing
    {16777216, 16777716, 17299220, 18892372, 18964212, 19037536, 22103208, 26976332, 27389336}, // synth LFO 1 to pitch
    {41234, 43812, 287173, 1882298, 2000000, 2125060, 13928752, 85924096, 97005824}, // drum LPF frequency
    {0, 32768, 33554432, 130056192, 134217728, 138444800, 301989888, 520224768, 536821760}, // drum volume
    {-2147483648, -2113929216, -1073741824, -33554432, 0, 33554432, 1073741824, 2080374784, 2147483647}, // kit volume
    {-2147483648, -2113929216, -1073741824, -33554432, 0, 33554432, 1073741824, 2080374784, 2147483647}, // kit mod FX rate
    {-2147483648, -2113929216, -1073741824, -33554432, 0, 33554432, 1073741824, 2080374784, 2147483647}, // kit pitch
    {-2147483648, -2113929216, -1073741824, -33554432, 0, 33554432, 1073741824, 2080374784, 2147483647}, // audio LPF frequency
    {-2147483648, -2113929216, -1073741824, -33554432, 0, 33554432, 1073741824, 2080374784, 2147483647}, // audio delay amount
    {-2147483648, -2113929216, -1073741824, -33554432, 0, 33554432, 1073741824, 2080374784, 2147483647}, // audio stutter rate
});
constexpr auto kRelative = std::to_array<std::array<int32_t, 9>>({
    {16777216, 33554432, 16777216, 0, -16777216, 150994944, -16777216, 16777216, -16777216}, // synth pan
    {21295776, 22627424, 21295776, 20042560, 18863264, 34595456, 18863264, 21295776, 18863264}, // synth LPF frequency
    {272629752, 276824056, 272629752, 268435448, 264241144, 306184184, 264241144, 272629752, 264241144}, // synth LPF resonance
    {245632, 230144, 245632, 262144, 262144, 136832, 262144, 230144, 262144}, // synth attack
    {536821760, 536821760, 528515072, 520224768, 512000000, 536821760, 456261632, 471859200, 456261632}, // synth oscillator A volume
    {347635712, 354418688, 347635712, 340918272, 334266368, 403734528, 334266368, 347635712, 334266368}, // synth volume
    {17520128, 18295808, 17520128, 16777216, 16065792, 24777216, 16065792, 17520128, 16065792}, // synth delay rate
    {-2113929216, -2080374784, -2113929216, -2147483648, -2147483648, -1811939328, -2147483648, -2080374784, -2147483648}, // synth portamento
    {33554432, 67108864, 33554432, 0, -33554432, 301989888, -33554432, 33554432, -33554432}, // synth arp gate
    {-2113929216, -2080374784, -2113929216, -2147483648, -2147483648, -1811939328, -2147483648, -2080374784, -2147483648}, // synth bitcrushing
    {16777716, 16779228, 16777716, 16777216, 16777216, 16827560, 16777216, 16779228, 16777216}, // synth LFO 1 to pitch
    {97005824, 97005824, 91297536, 85924096, 80868736, 97005824, 52892736, 59714240, 52892736}, // drum LPF frequency
    {347635712, 354418688, 347635712, 340918272, 334266368, 403734528, 334266368, 347635712, 334266368}, // drum volume
    {33554432, 67108864, 33554432, 0, -33554432, 301989888, -33554432, 33554432, -33554432}, // kit volume
    {-503316480, -469762048, -503316480, -536870912, -570425344, -234881024, -570425344, -503316480, -570425344}, // kit mod FX rate
    {33554432, 67108864, 33554432, 0, -33554432, 301989888, -33554432, 33554432, -33554432}, // kit pitch
    {2147483647, 2147483647, 2113929216, 2080374784, 2046820352, 2147483647, 1811939328, 1879048192, 1811939328}, // audio LPF frequency
    {-2113929216, -2080374784, -2113929216, -2147483648, -2147483648, -1811939328, -2147483648, -2080374784, -2147483648}, // audio delay amount
    {33554432, 67108864, 33554432, 0, -33554432, 301989888, -33554432, 33554432, -33554432}, // audio stutter rate
});
// clang-format on

// An absolute CC learned to a parameter of each kind renders as recorded at each value.
TEST(LearnedCCValueTests, AbsoluteCCsRenderAsRecorded) {
	std::string shown;
	for (size_t i = 0;; ++i) {
		Instruments world;
		std::vector<LearnedTarget> targets = learnedTargets(world);
		if (i == targets.size()) {
			break;
		}
		std::vector<int32_t> read = sendLearned(world, targets[i], false, kAbsoluteCCs);
		if (i >= kAbsolute.size() || !std::ranges::equal(read, kAbsolute.at(i))) {
			shown += std::string(targets[i].name) + ": {";
			for (int32_t value : read) {
				shown += std::to_string(value) + ", ";
			}
			shown += "}\n";
		}
	}
	if (!shown.empty()) {
		FAIL(("absolute: read\n" + shown).c_str());
	}
}

// A relative CC learned to a parameter of each kind renders as recorded after each step.
TEST(LearnedCCValueTests, RelativeCCsRenderAsRecorded) {
	std::string shown;
	for (size_t i = 0;; ++i) {
		Instruments world;
		std::vector<LearnedTarget> targets = learnedTargets(world);
		if (i == targets.size()) {
			break;
		}
		std::vector<int32_t> read = sendLearned(world, targets[i], true, kRelativeCCs);
		if (i >= kRelative.size() || !std::ranges::equal(read, kRelative.at(i))) {
			shown += std::string(targets[i].name) + ": {";
			for (int32_t value : read) {
				shown += std::to_string(value) + ", ";
			}
			shown += "}\n";
		}
	}
	if (!shown.empty()) {
		FAIL(("relative: read\n" + shown).c_str());
	}
}

TEST_GROUP(ParameterKindTests){};

// Portamento and the mod FX rate are the same number (params::UNPATCHED_NUM_SHARED): a sound's unpatched parameters
// have portamento there, and a kit's or audio output's the mod FX rate. One CC learned to that number on each reaches
// each one's own parameter, renders there, and changes nothing else of either; each knob shows its own name.
TEST(ParameterKindTests, OneNumberIsPortamentoToASoundAndTheModFXRateToAKitOrAudioOutput) {
	static_assert(util::to_underlying(params::UNPATCHED_PORTAMENTO)
	              == util::to_underlying(params::UNPATCHED_MOD_FX_RATE));
	Instruments world;
	ParamManager& synth = world.synth_clip->paramManager;
	ParamManager& kit = world.kit_clip->paramManager;
	ParamManager& audio = world.audio_clip->paramManager;
	CHECK(synth.getUnpatchedParamSet()->getParamKind() == params::Kind::UNPATCHED_SOUND);
	CHECK(kit.getUnpatchedParamSet()->getParamKind() == params::Kind::UNPATCHED_GLOBAL);
	CHECK(audio.getUnpatchedParamSet()->getParamKind() == params::Kind::UNPATCHED_GLOBAL);
	STRCMP_EQUAL("Portamento",
	             params::getParamDisplayName(params::Kind::UNPATCHED_SOUND, params::UNPATCHED_PORTAMENTO));
	STRCMP_EQUAL("MOD FX rate",
	             params::getParamDisplayName(params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_MOD_FX_RATE));

	// Each unpatched parameter of an instrument, as the sound engine reads it.
	auto values = [](ParamManager& manager) {
		std::vector<int32_t> all;
		for (int32_t p = 0; p < manager.getUnpatchedParamSet()->getNumParams(); ++p) {
			all.push_back(render_values::unpatched(manager, p));
		}
		return all;
	};
	const std::vector<int32_t> synth_before = values(synth);
	const std::vector<int32_t> kit_before = values(kit);
	const std::vector<int32_t> audio_before = values(audio);
	const int32_t number = params::UNPATCHED_START + params::UNPATCHED_PORTAMENTO;
	world.learn(*world.synth, 30, number);
	world.learn(*world.kit, 30, number);
	world.learn(*world.audio, 30, number);
	world.cc(30, 100);
	// Recorded from main: the value CC 100 sets an unpatched parameter to.
	constexpr int32_t at_cc_100 = 1207959552;

	std::vector<int32_t> synth_after = values(synth);
	std::vector<int32_t> kit_after = values(kit);
	std::vector<int32_t> audio_after = values(audio);
	LONGS_EQUAL(at_cc_100, render_values::unpatched(world.synth_clip->paramManager, params::UNPATCHED_PORTAMENTO));
	LONGS_EQUAL(at_cc_100, render_values::unpatched(world.kit_clip->paramManager, params::UNPATCHED_MOD_FX_RATE));
	LONGS_EQUAL(at_cc_100, render_values::unpatched(world.audio_clip->paramManager, params::UNPATCHED_MOD_FX_RATE));
	synth_after.at(params::UNPATCHED_PORTAMENTO) = synth_before.at(params::UNPATCHED_PORTAMENTO);
	kit_after.at(params::UNPATCHED_MOD_FX_RATE) = kit_before.at(params::UNPATCHED_MOD_FX_RATE);
	audio_after.at(params::UNPATCHED_MOD_FX_RATE) = audio_before.at(params::UNPATCHED_MOD_FX_RATE);
	CHECK(synth_after == synth_before);
	CHECK(kit_after == kit_before);
	CHECK(audio_after == audio_before);
}
