// Patching against a plain version of its maths: every param worked out from its cables one at a time, straight from
// the PatchCables. The patcher itself reads routes and strengths the PatchCableSet resolves ahead, and only patches the
// params whose sources changed, which has to come to the same values to the bit.
#include "CppUTest/TestHarness.h"
#include "instruments.h"
#include "model/voice/voice.h"
#include "modulation/patch/unipolar_cable.h"
#include "processing/engines/audio_engine.h"
#include "util/functions.h"
#include "util/lookuptables/lookuptables.h"
#include <algorithm>
#include <array>
#include <limits>
#include <random>
#include <utility>
#include <vector>

namespace {
namespace unipolar = deluge::modulation::unipolar;
constexpr int32_t kMax = std::numeric_limits<int32_t>::max();
constexpr int32_t kMin = std::numeric_limits<int32_t>::min();
constexpr int32_t kOne = 536870912;

// getExp() as it was first written, along with the interpolateTable() it used
int32_t plainExp(int32_t preset, int32_t adjustment) {
	int32_t magnitude = (adjustment >> 26) + 2;
	int32_t position = (adjustment >> 18) & 255;
	int32_t strength2 = (adjustment >> 3) & 32767;
	int32_t strength1 = 32768 - strength2;
	int32_t interpolated = expTableSmall[position] * strength1 + expTableSmall[position + 1] * strength2;
	int32_t fine = multiply_32x32_rshift32(preset, interpolated);
	if (magnitude > 20) {
		return static_cast<int32_t>(std::clamp<int64_t>(int64_t{fine} << std::min<int32_t>(magnitude, 32), kMin, kMax));
	}
	return increaseMagnitudeAndSaturate(fine, magnitude);
}

int32_t plainSource(PatchCable const& cable, int32_t value) {
	if (cable.from == PatchSource::AFTERTOUCH) {
		return cable.polarity != Polarity::BIPOLAR ? value : (value - (kMax / 2)) * 2;
	}
	if (cable.from == PatchSource::Y || cable.polarity == Polarity::BIPOLAR) {
		return value;
	}
	return (value / 2) + (kMax / 2);
}

// The strength of a cable to a param, squared for some of them
int32_t plainStrength(PatchCable const& cable, int32_t p) {
	int32_t amount = cable.getValue();
	switch (p) {
	case params::LOCAL_PITCH_ADJUST:
	case params::LOCAL_OSC_A_PITCH_ADJUST:
	case params::LOCAL_OSC_B_PITCH_ADJUST:
	case params::LOCAL_MODULATOR_0_PITCH_ADJUST:
	case params::LOCAL_MODULATOR_1_PITCH_ADJUST:
	case params::GLOBAL_DELAY_RATE:
		break;
	default:
		return amount;
	}
	int32_t squared = (amount >> 15) * (amount >> 16);
	squared = amount < 0 ? -squared : squared;
	if (p != params::LOCAL_PITCH_ADJUST) {
		return squared;
	}
	return multiply_32x32_rshift32_rounded(squared, cable.from == PatchSource::VELOCITY ? 1431655765 : 1518500250) << 1;
}

struct PlainPatcher {
	PatchCableSet& cables;
	ParamManager& params;
	std::span<const int32_t> sources;
	const deluge::note_locks::LockSet* locks = nullptr;
	ParamLPF const* gliding = nullptr;

	int32_t preset(int32_t p) const {
		if (locks != nullptr && locks->has(p)) {
			return *locks->get(p);
		}
		return (gliding != nullptr && gliding->p == p) ? gliding->currentValue : params.getPatchedValueForRender(p);
	}

	// The depth of a cable from the cables controlling it, or neutral
	int32_t depth(PatchCable const& controlled) const {
		ParamDescriptor descriptor = controlled.destinationParamDescriptor;
		descriptor.addSource(controlled.from);
		int32_t total = kOne;
		for (int32_t c = 0; c < cables.numUsablePatchCables; c++) {
			PatchCable const& cable = cables.patchCables[c];
			if (cable.destinationParamDescriptor != descriptor) {
				continue;
			}
			int32_t source = sources[util::to_underlying(cable.from)];
			source = cable.from == PatchSource::AFTERTOUCH ? (source - 1073741824) << 1 : plainSource(cable, source);
			int32_t scaled = multiply_32x32_rshift32(source, cable.getValue());
			total = lshiftAndSaturate<3>(multiply_32x32_rshift32(total, scaled + kOne));
		}
		return getFinalParameterValueLinear(kOne, total - kOne);
	}

	int32_t finalValue(int32_t p, bool linear, bool volume, bool hybrid) const {
		ParamDescriptor descriptor;
		descriptor.setToHaveParamOnly(p);
		const int32_t knob = multiply_32x32_rshift32(preset(p), paramRanges[p]);
		int32_t unipolar_sum = 0;
		auto for_each = [&](bool additive, auto&& visit) {
			for (int32_t c = 0; c < cables.numUsablePatchCables; c++) {
				PatchCable const& cable = cables.patchCables[c];
				if (cable.destinationParamDescriptor == descriptor && cable.isAdditiveUnipolar() == additive) {
					visit(cable, plainSource(cable, sources[util::to_underlying(cable.from)]), plainStrength(cable, p));
				}
			}
		};
		auto ranged = [&](PatchCable const& cable, int32_t scaled) {
			return signed_saturate<32 - 5>(multiply_32x32_rshift32(scaled, depth(cable))) << 3;
		};
		for_each(true, [&](PatchCable const& cable, int32_t source, int32_t strength) {
			unipolar_sum = add_saturate(unipolar_sum, unipolar::offset(source, strength, depth(cable), paramRanges[p]));
		});
		if (linear) {
			int32_t total = unipolar::linearBase(knob, unipolar_sum);
			for_each(false, [&](PatchCable const& cable, int32_t source, int32_t strength) {
				int32_t scaled = ranged(cable, multiply_32x32_rshift32(source, strength));
				total = lshiftAndSaturate<3>(multiply_32x32_rshift32(total, scaled + kOne));
			});
			return volume ? getFinalParameterValueVolume(paramNeutralValues[p], total - kOne)
			              : getFinalParameterValueLinear(paramNeutralValues[p], total - kOne);
		}
		int32_t total = 0;
		for_each(false, [&](PatchCable const& cable, int32_t source, int32_t strength) {
			total = add_saturate(total, ranged(cable, multiply_32x32_rshift32(source, strength)));
		});
		if (p == params::LOCAL_OSC_A_WAVE_INDEX || p == params::LOCAL_OSC_B_WAVE_INDEX) {
			total = lshiftAndSaturate<1>(total);
		}
		total = add_saturate(add_saturate(total, unipolar_sum), knob);
		if (hybrid) {
			return getFinalParameterValueHybrid(paramNeutralValues[p], total);
		}
		if (p >= params::LOCAL_ENV_0_DECAY && p <= params::LOCAL_ENV_3_RELEASE) {
			return multiply_32x32_rshift32(paramNeutralValues[p], lookupReleaseRate(total));
		}
		bool attack = p >= params::LOCAL_ENV_0_ATTACK && p <= params::LOCAL_ENV_3_ATTACK;
		return plainExp(paramNeutralValues[p], attack ? -total : total);
	}

	int32_t finalValue(int32_t p) const {
		if (p < params::FIRST_GLOBAL) {
			return finalValue(p, p < params::FIRST_LOCAL__HYBRID, p < params::FIRST_LOCAL_NON_VOLUME,
			                  p < params::FIRST_LOCAL_EXP);
		}
		return finalValue(p, p < params::FIRST_GLOBAL_HYBRID, p < params::FIRST_GLOBAL_NON_VOLUME,
		                  p < params::FIRST_GLOBAL_EXP);
	}
};

class Random {
public:
	int32_t below(int32_t n) { return static_cast<int32_t>(engine_() % static_cast<uint32_t>(n)); }
	// Any value, often an extreme
	int32_t value() {
		constexpr std::array<int32_t, 6> kExtremes = {kMin, kMax, 0, kMin + 1, -1, 1};
		return below(5) == 0 ? kExtremes.at(below(6)) : static_cast<int32_t>(engine_());
	}
	int32_t strength() {
		constexpr std::array<int32_t, 3> kExtremes = {-1073741824, 1073741824, 0};
		int32_t scale = below(4);
		return below(6) == 0 ? kExtremes.at(below(3)) : (value() >> 1) >> (scale * 3);
	}
	Polarity polarity() {
		constexpr std::array<Polarity, 3> kAll = {Polarity::BIPOLAR, Polarity::UNIPOLAR, Polarity::UNIPOLAR_LEGACY};
		return kAll.at(below(3));
	}
	PatchSource source() { return static_cast<PatchSource>(below(kNumPatchSources)); }
	// What a source may be at: Voice::combineExpressionValues() keeps aftertouch from 0 to one below the most there is
	int32_t valueOf(int32_t source) {
		const int32_t any = value();
		return source == util::to_underlying(PatchSource::AFTERTOUCH) ? any & (kMax - 1) : any;
	}

private:
	std::mt19937 engine_{20261226};
};
// Give the set random cables, few enough destinations that many cables share one, and random preset values.
// setupPatching() still has to be called.
void randomizePatch(Random& random, PatchCableSet& cables, ParamManager& manager) {
	cables.numPatchCables = 0;
	const int32_t count = 1 + random.below(kMaxNumPatchCables);
	// Few destinations, so many cables share one
	const int32_t num_params = 1 + random.below(params::kNumParams);
	while (cables.numPatchCables < count) {
		PatchCable& cable = cables.patchCables[cables.numPatchCables];
		ParamDescriptor destination;
		destination.setToHaveParamOnly(random.below(num_params));
		PatchSource from = random.source();
		if (cables.numPatchCables > 0 && random.below(4) == 0) {
			// Control the depth of a cable that goes to a param
			PatchCable const& controlled = cables.patchCables[random.below(cables.numPatchCables)];
			if (controlled.destinationParamDescriptor.isJustAParam()) {
				destination = controlled.destinationParamDescriptor;
				destination.addSource(controlled.from);
			}
		}
		if (cables.getPatchCableIndex(from, destination) != 255) {
			if (random.below(20) == 0) {
				break;
			}
			continue;
		}
		cable.setup(from, 0, random.strength());
		cable.destinationParamDescriptor = destination;
		cable.polarity = random.polarity();
		cables.numPatchCables++;
	}
	for (int32_t p = 0; p < params::kNumParams; p++) {
		manager.getPatchedParamSet()->params[p].setCurrentValueBasicForSetup(random.value());
	}
}
} // namespace

TEST_GROUP(PatcherTests){};

TEST(PatcherTests, ExpMatchesThePlainVersion) {
	Random random;
	for (int32_t i = 0; i < 2000000; i++) {
		int32_t preset = random.value();
		int32_t adjustment = random.value();
		LONGS_EQUAL(plainExp(preset, adjustment), getExp(preset, adjustment));
	}
}

TEST(PatcherTests, RandomPatchesMatchThePlainVersion) {
	Instruments world;
	Random random;
	Sound& sound = *world.synth;
	ParamManagerForTimeline& manager = world.synth_clip->paramManager;
	PatchCableSet& cables = *manager.getPatchCableSet();
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack =
	    world.stack(memory)->addTimelineCounter(world.synth_clip)->addOtherTwoThingsButNoNoteRow(world.synth, &manager);
	auto* voice = create<Voice>(sound);
	int32_t checked = 0;
	int32_t patched = 0;
	int32_t ranged = 0;
	int32_t unipolar_cables = 0;

	auto check = [&]() {
		PlainPatcher local{cables, manager, voice->sourceValues};
		for (int32_t p = 0; p < params::FIRST_GLOBAL; p++) {
			LONGS_EQUAL(local.finalValue(p), voice->paramFinalValues[p]);
			checked++;
		}
		PlainPatcher global{cables, manager, sound.globalSourceValues};
		for (int32_t p = params::FIRST_GLOBAL; p < params::kNumParams; p++) {
			LONGS_EQUAL(global.finalValue(p), sound.paramFinalValues[p - params::FIRST_GLOBAL]);
			checked++;
		}
	};

	for (int32_t patch = 0; patch < 1500; patch++) {
		randomizePatch(random, cables, manager);
		CHECK(cables.setupPatching(stack->addParamCollection(&cables, manager.getPatchCableSetSummary())));
		for (int32_t c = 0; c < cables.numUsablePatchCables; c++) {
			ranged += !cables.patchCables[c].destinationParamDescriptor.isJustAParam();
			unipolar_cables += cables.patchCables[c].isAdditiveUnipolar();
		}
		patched += cables.numUsablePatchCables;

		for (int32_t s = 0; s < kNumPatchSources; s++) {
			voice->sourceValues[s] = random.valueOf(s);
		}
		for (auto& value : sound.globalSourceValues) {
			value = random.value();
		}
		voice->patcher.performInitialPatching(sound, manager);
		sound.patcher.performInitialPatching(sound, manager);
		check();

		for (int32_t render = 0; render < 6; render++) {
			uint32_t changed = 0;
			// Between renders, an edit can change a cable's polarity or strength without setting up patching again
			if (cables.numUsablePatchCables > 0 && random.below(3) == 0) {
				PatchCable& cable = cables.patchCables[random.below(cables.numUsablePatchCables)];
				const int32_t edit = random.below(3); // Its polarity, its strength, or both
				if (edit != 1) {
					cable.polarity = random.polarity();
				}
				if (edit != 0) {
					cable.param.setCurrentValueBasicForSetup(random.strength());
				}
				changed |= 1U << util::to_underlying(cable.from);
			}
			for (int32_t s = 0; s < kNumPatchSources; s++) {
				if (random.below(3) == 0) {
					changed |= 1U << s;
					voice->sourceValues[s] = random.valueOf(s);
					if (s < std::ssize(sound.globalSourceValues)) {
						sound.globalSourceValues[s] = random.value();
					}
				}
			}
			sound.patcher.performPatching(changed, sound, manager);
			voice->patcher.performPatching(changed, sound, manager);
			check();
		}
	}
	CHECK(patched > 1000);
	CHECK(ranged > 100);
	CHECK(unipolar_cables > 100);
	voice->~Voice();
	delugeDealloc(voice);
}

// The voices of a sound, given one SharedPatching for each render as Sound::render() does, each with its own local
// sources, and one of them with a locked note. Values the first voice shares have to be right for the others.
TEST(PatcherTests, VoicesSharingPatchingMatchThePlainVersion) {
	constexpr int32_t kNumGlobalSources = util::to_underlying(kFirstLocalSource);
	Instruments world;
	Random random;
	Sound& sound = *world.synth;
	ParamManagerForTimeline& manager = world.synth_clip->paramManager;
	PatchCableSet& cables = *manager.getPatchCableSet();
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack =
	    world.stack(memory)->addTimelineCounter(world.synth_clip)->addOtherTwoThingsButNoNoteRow(world.synth, &manager);
	std::array<Voice*, 4> voices{};
	for (auto*& voice : voices) {
		voice = create<Voice>(sound);
	}
	int32_t shared_values = 0;
	int32_t locked = 0;

	for (int32_t patch = 0; patch < 1500; patch++) {
		randomizePatch(random, cables, manager);
		CHECK(cables.setupPatching(stack->addParamCollection(&cables, manager.getPatchCableSetSummary())));
		const int32_t locked_voice = random.below(6); // Sometimes none
		for (int32_t v = 0; v < std::ssize(voices); v++) {
			Voice& voice = *voices.at(v);
			voice.noteLocks.clear();
			for (int32_t i = 0; v == locked_voice && i < 4; i++) {
				locked += voice.noteLocks.set(random.below(params::FIRST_GLOBAL), random.value());
			}
			for (int32_t s = 0; s < kNumPatchSources; s++) {
				voice.sourceValues[s] = (s < kNumGlobalSources) ? voices[0]->sourceValues[s] : random.valueOf(s);
			}
			voice.patcher.performInitialPatching(sound, manager);
		}
		for (int32_t render = 0; render < 6; render++) {
			uint32_t changed = 0;
			std::array<int32_t, kNumGlobalSources> global{};
			for (int32_t s = 0; s < kNumGlobalSources; s++) {
				bool change = random.below(2) == 0;
				global.at(s) = change ? random.value() : voices[0]->sourceValues[s];
				changed |= static_cast<uint32_t>(change) << s;
			}
			SharedPatching shared;
			for (auto* voice : voices) {
				uint32_t voice_changed = changed;
				std::copy(global.begin(), global.end(), voice->sourceValues.begin());
				for (int32_t s = kNumGlobalSources; s < kNumPatchSources; s++) {
					if (random.below(3) == 0) {
						voice->sourceValues[s] = random.valueOf(s);
						voice_changed |= 1U << s;
					}
				}
				voice->patcher.performPatching(voice_changed, sound, manager, &shared);
				PlainPatcher plain{cables, manager, voice->sourceValues, &voice->noteLocks};
				for (int32_t p = 0; p < params::FIRST_GLOBAL; p++) {
					LONGS_EQUAL(plain.finalValue(p), voice->paramFinalValues[p]);
				}
			}
			for (int32_t p = 0; p < params::FIRST_GLOBAL; p++) {
				shared_values += shared.has(p);
			}
		}
	}
	CHECK(shared_values > 100);
	CHECK(locked > 100);
	for (auto* voice : voices) {
		voice->~Voice();
		delugeDealloc(voice);
	}
}

// Note patched to the filter, its depth controlled by Y, and envelope 2 patched to the filter too. As the envelope
// moves, each voice's cutoff keeps the depth its own Y gives, not the last voice's.
TEST(PatcherTests, VoicesKeepTheirOwnCableDepths) {
	Instruments world;
	Sound& sound = *world.synth;
	ParamManagerForTimeline& manager = world.synth_clip->paramManager;
	PatchCableSet& cables = *manager.getPatchCableSet();
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack =
	    world.stack(memory)->addTimelineCounter(world.synth_clip)->addOtherTwoThingsButNoNoteRow(world.synth, &manager);
	manager.getPatchedParamSet()->params[params::LOCAL_LPF_FREQ].setCurrentValueBasicForSetup(0);
	cables.numPatchCables = 0;
	cables.patchCables[cables.numPatchCables++].setup(PatchSource::NOTE, params::LOCAL_LPF_FREQ, 0x20000000);
	cables.patchCables[cables.numPatchCables++].setup(PatchSource::ENVELOPE_1, params::LOCAL_LPF_FREQ, 0x10000000);
	PatchCable& depth = cables.patchCables[cables.numPatchCables++];
	depth.setup(PatchSource::Y, params::LOCAL_LPF_FREQ, 0x30000000);
	depth.destinationParamDescriptor.setToHaveParamAndSource(params::LOCAL_LPF_FREQ, PatchSource::NOTE);
	CHECK(cables.setupPatching(stack->addParamCollection(&cables, manager.getPatchCableSetSummary())));

	std::array<Voice*, 2> voices{create<Voice>(sound), create<Voice>(sound)};
	for (auto* voice : voices) {
		voice->sourceValues.fill(0);
		voice->sourceValues[util::to_underlying(PatchSource::NOTE)] = 0x60000000;
		voice->sourceValues[util::to_underlying(PatchSource::Y)] = (voice == voices[0]) ? 0x70000000 : -0x70000000;
		voice->patcher.performInitialPatching(sound, manager);
	}
	const int32_t before = voices[0]->paramFinalValues[params::LOCAL_LPF_FREQ];
	CHECK(before != voices[1]->paramFinalValues[params::LOCAL_LPF_FREQ]);
	// The envelope is patched again, at the value it had
	voices[0]->patcher.performPatching(1 << util::to_underlying(PatchSource::ENVELOPE_1), sound, manager);
	const int32_t after = voices[0]->paramFinalValues[params::LOCAL_LPF_FREQ];
	for (auto* voice : voices) {
		voice->~Voice();
		delugeDealloc(voice);
	}
	LONGS_EQUAL(before, after);
}

// Voices starting one after another from the values their sound keeps, as presets change, one (maybe a global one)
// glides through the param LPF, clips with their own presets take turns, and some notes are locked. What the sound
// keeps is for the presets themselves, not the glide or the locks, so that the next note can use it.
TEST(PatcherTests, NotesStartingFromKeptValuesMatchThePlainVersion) {
	Instruments world;
	Random random;
	Sound& sound = *world.synth;
	std::array<ParamManagerForTimeline*, 2> managers{&world.synth_clip->paramManager, nullptr};
	ParamManagerForTimeline other;
	CHECK(other.cloneParamCollectionsFrom(managers[0], false, true) == Error::NONE);
	managers[1] = &other;
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* voice = create<Voice>(sound);
	int32_t wrong = 0;
	int32_t wrong_global = 0;
	int32_t wrongly_kept = 0;
	int32_t locked = 0;
	int32_t gliding = 0;
	int32_t gliding_global = 0;

	for (int32_t patch = 0; patch < 300; patch++) {
		for (auto* manager : managers) {
			auto* stack = world.stack(memory)
			                  ->addTimelineCounter(world.synth_clip)
			                  ->addOtherTwoThingsButNoNoteRow(world.synth, manager);
			PatchCableSet& cables = *manager->getPatchCableSet();
			randomizePatch(random, cables, *manager);
			CHECK(cables.setupPatching(stack->addParamCollection(&cables, manager->getPatchCableSetSummary())));
		}
		for (int32_t note = 0; note < 20; note++) {
			ParamManagerForTimeline& manager = *managers.at(random.below(2));
			for (int32_t i = random.below(3); i > 0; i--) {
				manager.getPatchedParamSet()->params[random.below(params::FIRST_GLOBAL)].setCurrentValueBasicForSetup(
				    random.value());
			}
			sound.paramLPF.p = PARAM_LPF_OFF;
			if (random.below(4) == 0) {
				sound.paramLPF.p = random.below(params::kNumParams);
				sound.paramLPF.currentValue = random.value();
				(sound.paramLPF.p < params::FIRST_GLOBAL ? gliding : gliding_global)++;
			}
			voice->noteLocks.clear();
			for (int32_t i = random.below(4) == 0 ? 3 : 0; i > 0; i--) {
				locked += voice->noteLocks.set(random.below(params::FIRST_GLOBAL), random.value());
			}
			for (int32_t s = 0; s < kNumPatchSources; s++) {
				voice->sourceValues[s] = random.valueOf(s);
			}
			for (auto& value : sound.globalSourceValues) {
				value = random.value();
			}
			voice->patcher.performInitialPatching(sound, manager, &sound.unpatchedVoiceValues);
			PlainPatcher plain{*manager.getPatchCableSet(), manager, voice->sourceValues, &voice->noteLocks,
			                   &sound.paramLPF};
			for (int32_t p = 0; p < params::FIRST_GLOBAL; p++) {
				wrong += plain.finalValue(p) != voice->paramFinalValues[p];
				wrongly_kept += sound.unpatchedVoiceValues.presets[p] != manager.getPatchedValueForRender(p);
			}
			sound.patcher.performInitialPatching(sound, manager);
			PlainPatcher global{*manager.getPatchCableSet(), manager, sound.globalSourceValues, nullptr,
			                    &sound.paramLPF};
			for (int32_t p = params::FIRST_GLOBAL; p < params::kNumParams; p++) {
				wrong_global += global.finalValue(p) != sound.paramFinalValues[p - params::FIRST_GLOBAL];
			}
		}
	}
	sound.paramLPF.p = PARAM_LPF_OFF;
	voice->~Voice();
	delugeDealloc(voice);
	LONGS_EQUAL(0, wrong);
	LONGS_EQUAL(0, wrong_global);
	LONGS_EQUAL(0, wrongly_kept);
	CHECK(locked > 100);
	CHECK(gliding > 100);
	CHECK(gliding_global > 100);
}

// A sound's first note, before it has kept anything: a preset value of 0 mustn't pass for one it has kept.
TEST(PatcherTests, FirstNoteWithPresetsAtZero) {
	Instruments world;
	Sound& sound = *world.synth;
	ParamManagerForTimeline& manager = world.synth_clip->paramManager;
	PatchCableSet& cables = *manager.getPatchCableSet();
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack =
	    world.stack(memory)->addTimelineCounter(world.synth_clip)->addOtherTwoThingsButNoNoteRow(world.synth, &manager);
	cables.numPatchCables = 0;
	CHECK(cables.setupPatching(stack->addParamCollection(&cables, manager.getPatchCableSetSummary())));
	auto* voice = create<Voice>(sound);
	int32_t wrong = 0;
	for (bool all : {false, true}) {
		sound.unpatchedVoiceValues = {};
		for (int32_t p = 0; p < params::FIRST_GLOBAL; p++) {
			manager.getPatchedParamSet()->params[p].setCurrentValueBasicForSetup((all || p % 2 == 1) ? 0 : 12345678);
		}
		voice->patcher.performInitialPatching(sound, manager, &sound.unpatchedVoiceValues);
		CHECK(sound.unpatchedVoiceValues.filled);
		PlainPatcher plain{cables, manager, voice->sourceValues};
		for (int32_t p = 0; p < params::FIRST_GLOBAL; p++) {
			wrong += plain.finalValue(p) != voice->paramFinalValues[p];
		}
	}
	voice->~Voice();
	delugeDealloc(voice);
	LONGS_EQUAL(0, wrong);
}

// Many cables pushing a param the same way hold it at that end of its range. A total which wrapped would throw it to
// the other.
TEST(PatcherTests, ExpTotalsSaturate) {
	Instruments world;
	Sound& sound = *world.synth;
	ParamManagerForTimeline& manager = world.synth_clip->paramManager;
	PatchCableSet& cables = *manager.getPatchCableSet();
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack =
	    world.stack(memory)->addTimelineCounter(world.synth_clip)->addOtherTwoThingsButNoNoteRow(world.synth, &manager);
	auto* voice = create<Voice>(sound);
	constexpr std::array<PatchSource, 10> kSources = {
	    PatchSource::LFO_GLOBAL_1, PatchSource::LFO_GLOBAL_2, PatchSource::ENVELOPE_0,  PatchSource::ENVELOPE_1,
	    PatchSource::ENVELOPE_2,   PatchSource::ENVELOPE_3,   PatchSource::LFO_LOCAL_1, PatchSource::LFO_LOCAL_2,
	    PatchSource::VELOCITY,     PatchSource::NOTE};
	for (int32_t p :
	     {static_cast<int32_t>(params::LOCAL_LPF_FREQ), static_cast<int32_t>(params::LOCAL_OSC_A_WAVE_INDEX)}) {
		for (Polarity polarity : {Polarity::BIPOLAR, Polarity::UNIPOLAR}) {
			for (int32_t sign : {1, -1}) {
				manager.getPatchedParamSet()->params[p].setCurrentValueBasicForSetup(sign > 0 ? kMax : kMin);
				voice->sourceValues.fill(kMax);
				cables.numPatchCables = 0;
				int32_t last = 0;
				for (PatchSource source : kSources) {
					PatchCable& cable = cables.patchCables[cables.numPatchCables++];
					cable.setup(source, p, sign * 1073741824);
					cable.polarity = polarity;
					CHECK(cables.setupPatching(stack->addParamCollection(&cables, manager.getPatchCableSetSummary())));
					voice->patcher.performInitialPatching(sound, manager);
					const int32_t value = voice->paramFinalValues[p];
					LONGS_EQUAL((PlainPatcher{cables, manager, voice->sourceValues}).finalValue(p), value);
					// Another cable the same way never brings it back
					CHECK(cables.numPatchCables == 1 || (sign > 0 ? value >= last : value <= last));
					last = value;
				}
			}
		}
	}
	voice->~Voice();
	delugeDealloc(voice);
}

// Notes started at any time and played through Sound::render(), with square LFOs, which change all at once and then
// hold. A note starting as one changes has to hear of it, and voices only share what this render worked out.
TEST(PatcherTests, RenderedVoicesMatchThePlainVersion) {
	{
		Instruments world;
		Random random;
		Sound& sound = *world.synth;
		ParamManagerForTimeline& manager = world.synth_clip->paramManager;
		PatchedParamSet& preset = *manager.getPatchedParamSet();
		PatchCableSet& cables = *manager.getPatchCableSet();
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		auto* stack = world.stack(memory)
		                  ->addTimelineCounter(world.synth_clip)
		                  ->addOtherTwoThingsButNoNoteRow(world.synth, &manager);
		preset.params[params::LOCAL_ENV_0_SUSTAIN].setCurrentValueBasicForSetup(kMax);
		// Only noise, as SIMDe reads the oscillators' tables in a way that UBSan stops at
		preset.params[params::LOCAL_OSC_A_VOLUME].setCurrentValueBasicForSetup(kMin);
		preset.params[params::LOCAL_OSC_B_VOLUME].setCurrentValueBasicForSetup(kMin);
		preset.params[params::LOCAL_NOISE_VOLUME].setCurrentValueBasicForSetup(kMax);
		for (auto [lfo, rate] :
		     {std::pair{LFO1_ID, params::GLOBAL_LFO_FREQ_1}, std::pair{LFO3_ID, params::GLOBAL_LFO_FREQ_2}}) {
			sound.lfoConfig[lfo].waveType = LFOType::SQUARE;
			sound.lfoConfig[lfo].syncLevel = SYNC_LEVEL_NONE;
			preset.params[rate].setCurrentValueBasicForSetup(0x60000000);
		}
		constexpr std::array<int32_t, 5> kParams = {params::LOCAL_PITCH_ADJUST, params::LOCAL_LPF_FREQ,
		                                            params::LOCAL_PAN, params::LOCAL_OSC_A_PHASE_WIDTH,
		                                            params::LOCAL_LPF_RESONANCE};
		constexpr std::array<PatchSource, 5> kSources = {PatchSource::LFO_GLOBAL_1, PatchSource::LFO_GLOBAL_2,
		                                                 PatchSource::ENVELOPE_1, PatchSource::VELOCITY,
		                                                 PatchSource::NOTE};
		int32_t flips = 0;
		int32_t checked = 0;
		int32_t wrong = 0; // Counted, as a failure while voices play would leave them behind
		for (int32_t patch = 0; patch < 30; patch++) {
			cables.numPatchCables = 0;
			for (int32_t p : kParams) {
				for (PatchSource source : kSources) {
					if (random.below(3) == 0) {
						PatchCable& cable = cables.patchCables[cables.numPatchCables++];
						cable.setup(source, p, random.strength() >> 2);
						cable.polarity = random.polarity();
					}
				}
			}
			CHECK(cables.setupPatching(stack->addParamCollection(&cables, manager.getPatchCableSetSummary())));
			sound.patcher.performInitialPatching(sound, manager);
			for (int32_t render = 0; render < 300; render++) {
				if (random.below(20) == 0) {
					sound.killAllVoices();
					// The next note starts from the new value, not what the sound kept for the one before
					preset.params[kParams.at(random.below(std::ssize(kParams)))].setCurrentValueBasicForSetup(
					    random.value() >> 2);
				}
				if (random.below(3) == 0 && sound.voices().size() < 4) {
					std::array<int16_t, kNumExpressionDimensions> mpe{};
					const int32_t note = 40 + random.below(40);
					sound.noteOnPostArpeggiator(stack->addSoundFlags(), note, note, 1 + random.below(127), mpe.data(),
					                            0, 0, 0);
				}
				const int32_t lfo = sound.globalSourceValues[0];
				std::vector<Voice*> rendering; // All but new ones, which sit this one out
				for (auto const& voice : sound.voices()) {
					if (voice->justCreated) {
						rendering.push_back(voice.get());
					}
				}
				std::array<StereoSample, 64> output{};
				std::array<int32_t, 64> reverb{};
				sound.render(stack, output, reverb.data(), 0);
				flips += sound.globalSourceValues[0] != lfo;
				for (auto const& voice : sound.voices()) {
					if (std::ranges::find(rendering, voice.get()) == rendering.end()) {
						continue;
					}
					auto sources = voice->sourceValues;
					std::ranges::copy(sound.globalSourceValues, sources.begin());
					PlainPatcher plain{cables, manager, sources};
					for (int32_t p : kParams) {
						wrong += plain.finalValue(p) != voice->paramFinalValues[p];
						checked++;
					}
				}
			}
			sound.killAllVoices();
		}
		LONGS_EQUAL(0, wrong);
		CHECK(flips > 100);
		CHECK(checked > 10000);
	}
	AudioEngine::VoicePool::get().clear(); // Its storage is made with its first voice, and kept
}

// Whether a param has a unipolar cable, which is looked up rather than going through the cables, stays right as cables
// are added, deleted and change polarity.
TEST(PatcherTests, UnipolarCablesToParamsAreKnown) {
	Instruments world;
	Random random;
	ParamManagerForTimeline& manager = world.synth_clip->paramManager;
	PatchCableSet& cables = *manager.getPatchCableSet();
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack = world.stack(memory)
	                  ->addTimelineCounter(world.synth_clip)
	                  ->addOtherTwoThingsButNoNoteRow(world.synth, &manager)
	                  ->addParamCollection(&cables, manager.getPatchCableSetSummary());
	int32_t found = 0;
	for (int32_t edit = 0; edit < 5000; edit++) {
		const int32_t kind = random.below(edit % 200 < 100 ? 3 : 5); // Fills up, then empties
		if (kind == 0 && cables.numPatchCables < kMaxNumPatchCables) {
			ParamDescriptor destination;
			destination.setToHaveParamOnly(random.below(params::kNumParams));
			if (cables.numPatchCables > 0 && random.below(4) == 0) {
				PatchCable const& controlled = cables.patchCables[random.below(cables.numPatchCables)];
				if (controlled.destinationParamDescriptor.isJustAParam()) {
					destination = controlled.destinationParamDescriptor;
					destination.addSource(controlled.from);
				}
			}
			const uint8_t c = cables.getPatchCableIndex(random.source(), destination, stack, true);
			if (c != 255) {
				cables.patchCables[c].polarity = random.polarity();
			}
		}
		else if (kind < 3 && cables.numPatchCables > 0) {
			cables.patchCables[random.below(cables.numPatchCables)].polarity = random.polarity();
		}
		else if (cables.numPatchCables > 0) {
			CHECK(cables.deletePatchCable(stack, random.below(cables.numPatchCables)));
		}
		for (int32_t p = 0; p < params::kNumParams; p++) {
			bool expected = false;
			for (int32_t c = 0; c < cables.numPatchCables; c++) {
				PatchCable const& cable = cables.patchCables[c];
				expected |= cable.isAdditiveUnipolar() && cable.destinationParamDescriptor.isSetToParamWithNoSource(p);
			}
			found += expected;
			CHECK_EQUAL(expected, cables.hasAdditiveUnipolarCableTo(p));
		}
	}
	CHECK(found > 1000);
}
