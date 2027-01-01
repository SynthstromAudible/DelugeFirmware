// Parameter values through the firmware's own controls, read where its sound engine reads them (render_values.h),
// against values recorded from main (recording.h, recorded/): each gold knob of a synth, a kit's drum, a kit, an audio
// output, the song and a MIDI clip, swept through its range, MIDI CCs learned to parameters of each kind, absolute and
// relative, and a parameter number which is portamento to a sound and the mod FX rate to a kit or audio output. A
// change to the parameter code should leave each value as it's recorded; a fix which changes one re-records it in its
// own diff.
#include "CppUTest/TestHarness.h"
#include "gui/views/view.h"
#include "instruments.h"
#include "modulation/params/param_descriptor.h"
#include "recording.h"
#include "render_values.h"
#include "util/functions.h"
#include <format>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {
// The positions of a gold knob each value is recorded at: the ends of its range, its middle and either side of it.
constexpr std::array<int32_t, 7> kPositions{-64, -32, -1, 0, 1, 32, 64};
// A route's knob runs from -192 to 64, with no strength at -64 (View::calculateKnobPosForModEncoderTurn()).
constexpr std::array<int32_t, 7> kRoutePositions{-192, -128, -65, -64, -63, 0, 64};
// A MIDI CC's knob stops at 63.
constexpr std::array<int32_t, 7> kMidiPositions{-64, -32, -1, 0, 1, 32, 63};

// A parameter's name as a song file gives it (params::paramNameForFile()), which stays when parameters are renumbered,
// or, for one a file doesn't name, as the song's tempo isn't, its display name in brackets.
std::string nameOf(params::Kind kind, int32_t p) {
	const int32_t id = kind == params::Kind::PATCHED     ? p
	                   : kind == params::Kind::SEQUENCER ? params::SEQUENCER_START + p
	                                                     : params::UNPATCHED_START + p;
	const std::string_view name = params::paramNameForFile(kind, id);
	if (name == "none") {
		return std::format("[{}]", params::getParamDisplayName(kind, p));
	}
	return std::string(name);
}

// What a knob reaches: the kind of parameter, and the parameter by name.
std::string reached(ModelStackWithAutoParam const* stack) {
	const params::Kind kind = stack->paramCollection->getParamKind();
	switch (kind) {
	case params::Kind::PATCHED:
		return "patched " + nameOf(kind, stack->paramId);
	case params::Kind::UNPATCHED_SOUND:
		return "unpatched-sound " + nameOf(kind, stack->paramId);
	case params::Kind::UNPATCHED_GLOBAL:
		return "unpatched-global " + nameOf(kind, stack->paramId);
	case params::Kind::SEQUENCER:
		return "sequencer " + nameOf(kind, stack->paramId);
	case params::Kind::PATCH_CABLE: {
		ParamDescriptor route;
		route.data = stack->paramId;
		return std::format("route {}->{}", sourceToString(route.getTopLevelSource()),
		                   nameOf(params::Kind::PATCHED, route.getJustTheParam()));
	}
	case params::Kind::MIDI:
		return std::format("midi CC{}", stack->paramId);
	default:
		return std::format("kind {} param {}", static_cast<int32_t>(kind), stack->paramId);
	}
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
// then up one detent at a time to the top. Records what it reaches and the value rendered at each of its positions
// above. A knob with nothing assigned isn't recorded.
void sweepKnob(Recording& recording, std::string const& key, ModControllable& controls, int32_t k) {
	// A turn stops at the middle of a knob's range on its way through (ContinuousEncoder::stopAtCenter()).
	for (int32_t turn = 0; turn < 3; ++turn) {
		view.modEncoderAction(k, -256);
	}
	ModelStackWithAutoParam* stack = controls.getParamFromModEncoder(k, &view.activeModControllableModelStack);
	if (stack == nullptr || stack->autoParam == nullptr) {
		return;
	}
	const std::string what = reached(stack);
	std::span<const int32_t> positions = positionsFor(stack->paramCollection->getParamKind());
	std::array<int64_t, 7> values{};
	size_t next = 0;
	for (int32_t position = positions.front(); position <= positions.back(); ++position) {
		if (position != positions.front()) {
			view.modEncoderAction(k, 1);
		}
		if (position == positions[next]) {
			stack = controls.getParamFromModEncoder(k, &view.activeModControllableModelStack);
			values.at(next++) = render_values::of(stack);
		}
	}
	// At the top, a further turn changes nothing.
	view.modEncoderAction(k, 1);
	stack = controls.getParamFromModEncoder(k, &view.activeModControllableModelStack);
	LONGLONGS_EQUAL(values.back(), render_values::of(stack));
	std::string line = what;
	for (int64_t value : values) {
		line += std::format(" {}", value);
	}
	recording.check(key, line);
}

// Sweeps each gold knob of what a clip, or the song, has active, in each of its modes, recording each as the owner's
// mode and knob.
void sweepKnobs(Recording& recording, char const* owner, TimelineCounter* counter) {
	view.setActiveModControllableTimelineCounter(counter);
	ModControllable* controls = view.activeModControllableModelStack.modControllable;
	CHECK(controls != nullptr);
	uint8_t* mode = controls->getModKnobMode();
	CHECK(mode != nullptr);
	for (int32_t m = 0; m < kNumModButtons; ++m) {
		*mode = m;
		for (int32_t k = 0; k < kNumPhysicalModKnobs; ++k) {
			sweepKnob(recording, std::format("{} mode {} knob {}", owner, m, k), *controls, k);
		}
	}
	*mode = 0;
	view.setActiveModControllableTimelineCounter(nullptr);
}

// A CC's values as learned knobs are tested with: each end, the middle and either side of it, and between.
constexpr std::array<uint8_t, 9> kAbsoluteCCs{0, 1, 32, 63, 64, 65, 96, 126, 127};
// A relative controller's steps: up, down past where it began, and bigger steps each way.
constexpr std::array<uint8_t, 9> kRelativeCCs{1, 1, 127, 127, 127, 10, 118, 2, 126};

// A parameter a CC is learned to, named by its owner and the parameter's name, and how the sound engine reads it.
struct LearnedTarget {
	std::string name;
	ModControllableAudio* owner;
	ParamDescriptor descriptor;
	std::function<int64_t()> read;
};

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

// The route every patched parameter is reached through, in the tests of routes.
constexpr PatchSource kRouteSource = PatchSource::LFO_GLOBAL_1;

// Every parameter a CC can be learned to, on each instrument, each named by its owner and the parameter's name:
// every patched, unpatched and sequencer parameter of a synth and of a drum, a route from LFO 1 to each of the synth's
// patched parameters, every unpatched and sequencer parameter of a kit, and every unpatched parameter of an audio
// output.
std::vector<LearnedTarget> learnedTargets(Instruments& world) {
	std::vector<LearnedTarget> targets;
	auto unpatched = [&targets](char const* owner, render_values::Owner kind_of_owner, ModControllableAudio& controls,
	                            ParamManager& manager) {
		const params::Kind kind = manager.getUnpatchedParamSet()->getParamKind();
		const int32_t count =
		    kind == params::Kind::UNPATCHED_SOUND ? params::UNPATCHED_SOUND_MAX_NUM : params::UNPATCHED_GLOBAL_MAX_NUM;
		for (int32_t p = 0; p < count; ++p) {
			targets.push_back({
			    .name = std::format("{} {}", owner, nameOf(kind, p)),
			    .owner = &controls,
			    .descriptor = only(params::UNPATCHED_START + p),
			    .read = [kind_of_owner, &controls, &manager,
			             p] { return render_values::unpatched(kind_of_owner, controls, manager, p); },
			});
		}
		// A sound's or a kit's arp, in its sequencer collection
		if (SequencerParamSet* sequencer = manager.getSequencerParamSet()) {
			for (int32_t p = 0; p < sequencer->getNumParams(); ++p) {
				targets.push_back({
				    .name = std::format("{} {}", owner, nameOf(params::Kind::SEQUENCER, p)),
				    .owner = &controls,
				    .descriptor = only(params::SEQUENCER_START + p),
				    .read = [&manager, p] { return render_values::sequencer(manager, p); },
				});
			}
		}
	};
	auto sound = [&targets, &unpatched](char const* owner, Sound& sound, ParamManager& manager) {
		for (int32_t p = 0; p < params::kNumParams; ++p) {
			targets.push_back({
			    .name = std::format("{} {}", owner, nameOf(params::Kind::PATCHED, p)),
			    .owner = &sound,
			    .descriptor = only(p),
			    .read = [&sound, &manager, p] { return render_values::patched(sound, manager, p); },
			});
		}
		unpatched(owner, render_values::Owner::SOUND, sound, manager);
	};
	sound("synth", *world.synth, world.synth_clip->paramManager);
	sound("drum", *world.drum, world.row->paramManager);
	for (int32_t p = 0; p < params::kNumParams; ++p) {
		targets.push_back({
		    .name = std::format("synth {}->{}", sourceToString(kRouteSource), nameOf(params::Kind::PATCHED, p)),
		    .owner = world.synth,
		    .descriptor = route(kRouteSource, p),
		    .read = [&world, p] { return render_values::patched(*world.synth, world.synth_clip->paramManager, p); },
		});
	}
	unpatched("kit", render_values::Owner::KIT, *world.kit, world.kit_clip->paramManager);
	unpatched("audio", render_values::Owner::AUDIO_OUTPUT, *world.audio, world.audio_clip->paramManager);
	return targets;
}

// Sends each CC value in turn, on a CC learned to each target, and reads the target after each.
std::vector<int64_t> sendLearned(Instruments& world, LearnedTarget const& target, bool relative,
                                 std::span<const uint8_t> values) {
	constexpr uint8_t learned_cc = 40;
	CHECK(target.owner->learnKnob(&world.cable, target.descriptor, learned_cc, 0, 0, world.song));
	target.owner->midi_knobs.back().relative = relative;
	std::vector<int64_t> read;
	for (uint8_t value : values) {
		world.cc(learned_cc, value);
		read.push_back(target.read());
	}
	return read;
}
} // namespace

TEST_GROUP(GoldKnobValueTests){};

// Each of a synth's gold knobs, in each mode, reaches the parameter or route it's assigned
// (Sound::modKnobs), and renders as recorded at each position.
TEST(GoldKnobValueTests, ASynthsKnobsRenderAsRecorded) {
	Instruments world;
	Recording recording("gold_knobs_synth.txt");
	sweepKnobs(recording, "synth", world.synth_clip);
	recording.finish();
}

// A kit's clip turns its selected drum's knobs, without affect-entire, and the kit's own with it
// (InstrumentClip::getActiveModControllable()).
TEST(GoldKnobValueTests, AKitsDrumsKnobsAndItsOwnRenderAsRecorded) {
	Instruments world;
	Recording recording("gold_knobs_kit.txt");
	world.kit->selectedDrum = world.drum;
	world.kit_clip->affectEntire = false;
	sweepKnobs(recording, "drum", world.kit_clip);
	world.kit_clip->affectEntire = true;
	sweepKnobs(recording, "kit", world.kit_clip);
	recording.finish();
}

// An audio output's knobs, and the song's, which the session view turns with affect-entire on
// (Song::getActiveModControllable()), reach their unpatched parameters (GlobalEffectable::getParameterFromKnob()).
TEST(GoldKnobValueTests, AnAudioOutputsAndTheSongsKnobsRenderAsRecorded) {
	Instruments world;
	Recording recording("gold_knobs_audio_and_song.txt");
	sweepKnobs(recording, "audio", world.audio_clip);
	world.song->affectEntire = true;
	sweepKnobs(recording, "song", world.song);
	recording.finish();
}

// A MIDI clip's knobs, each assigned a CC as the user assigns one, reach their CCs and send as recorded.
TEST(GoldKnobValueTests, AMidiClipsKnobsSendAsRecorded) {
	Instruments world;
	Recording recording("gold_knobs_midi.txt");
	InstrumentClip* clip = world.addMidiClip();
	auto* midi = static_cast<MIDIInstrument*>(clip->output);
	for (size_t knob = 0; knob < midi->modKnobCCAssignments.size(); ++knob) {
		midi->modKnobCCAssignments.at(knob) = static_cast<int8_t>(70 + knob);
	}
	sweepKnobs(recording, "MIDI", clip);
	recording.finish();
}

namespace {
// What each of learnedTargets() renders at as a CC learned to it sends each value, each in a song of its own.
std::vector<std::pair<std::string, std::vector<int64_t>>> readLearned(bool relative, std::span<const uint8_t> values) {
	std::vector<std::pair<std::string, std::vector<int64_t>>> read;
	for (size_t i = 0;; ++i) {
		Instruments world;
		std::vector<LearnedTarget> targets = learnedTargets(world);
		if (i == targets.size()) {
			return read;
		}
		read.emplace_back(targets.at(i).name, sendLearned(world, targets.at(i), relative, values));
	}
}

} // namespace

TEST_GROUP(LearnedCCValueTests){};

// An absolute CC learned to each parameter of each instrument renders as recorded at each value.
TEST(LearnedCCValueTests, AbsoluteCCsRenderAsRecorded) {
	Recording recording("learned_cc_absolute.txt");
	for (auto const& [name, values] : readLearned(false, kAbsoluteCCs)) {
		recording.check(name, values);
	}
	recording.finish();
}

// A relative CC learned to each parameter of each instrument renders as recorded after each step.
TEST(LearnedCCValueTests, RelativeCCsRenderAsRecorded) {
	Recording recording("learned_cc_relative.txt");
	for (auto const& [name, values] : readLearned(true, kRelativeCCs)) {
		recording.check(name, values);
	}
	recording.finish();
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
	using render_values::Owner;
	auto values = [](Owner owner, ModControllable& controls, ParamManager& manager) {
		std::vector<int64_t> all;
		for (int32_t p = 0; p < manager.getUnpatchedParamSet()->getNumParams(); ++p) {
			all.push_back(render_values::unpatched(owner, controls, manager, p));
		}
		return all;
	};
	const std::vector<int64_t> synth_before = values(Owner::SOUND, *world.synth, synth);
	const std::vector<int64_t> kit_before = values(Owner::KIT, *world.kit, kit);
	const std::vector<int64_t> audio_before = values(Owner::AUDIO_OUTPUT, *world.audio, audio);
	const int32_t number = params::UNPATCHED_START + params::UNPATCHED_PORTAMENTO;
	world.learn(*world.synth, 30, number);
	world.learn(*world.kit, 30, number);
	world.learn(*world.audio, 30, number);
	world.cc(30, 100);
	// Recorded from main: the value CC 100 sets an unpatched parameter to.
	constexpr int64_t at_cc_100 = 1207959552;

	std::vector<int64_t> synth_after = values(Owner::SOUND, *world.synth, synth);
	std::vector<int64_t> kit_after = values(Owner::KIT, *world.kit, kit);
	std::vector<int64_t> audio_after = values(Owner::AUDIO_OUTPUT, *world.audio, audio);
	LONGLONGS_EQUAL(at_cc_100, synth_after.at(params::UNPATCHED_PORTAMENTO));
	LONGLONGS_EQUAL(at_cc_100, kit_after.at(params::UNPATCHED_MOD_FX_RATE));
	LONGLONGS_EQUAL(at_cc_100, audio_after.at(params::UNPATCHED_MOD_FX_RATE));
	synth_after.at(params::UNPATCHED_PORTAMENTO) = synth_before.at(params::UNPATCHED_PORTAMENTO);
	kit_after.at(params::UNPATCHED_MOD_FX_RATE) = kit_before.at(params::UNPATCHED_MOD_FX_RATE);
	audio_after.at(params::UNPATCHED_MOD_FX_RATE) = audio_before.at(params::UNPATCHED_MOD_FX_RATE);
	CHECK(synth_after == synth_before);
	CHECK(kit_after == kit_before);
	CHECK(audio_after == audio_before);
}
