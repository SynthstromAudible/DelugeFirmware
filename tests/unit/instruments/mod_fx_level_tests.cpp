// The level the mod FX play at. Warble and dimension play wet only, and used to be up to 6 dB louder than the sound
// without them. A file from then has its volumes raised, or lowered, to make up for the change
// (ModControllableAudio::convertLegacyParams()), once: these types save with a version.
#include "CppUTest/TestHarness.h"
#include "instruments.h"
#include "loaded_song.h"
#include "model/mod_controllable/ModFXProcessor.h"
#include "util/functions.h"
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <vector>

namespace {
constexpr int32_t kMin = std::numeric_limits<int32_t>::min();
constexpr int32_t kMax = std::numeric_limits<int32_t>::max();
constexpr int32_t kStartVolume = 1 << 27;

class Effect {
public:
	explicit Effect(ModFXType type) : type_(type) {
		modfx().setupBuffer();
		set(params::UNPATCHED_MOD_FX_OFFSET, 0);
		set(params::UNPATCHED_MOD_FX_FEEDBACK, kMin);
	}
	void set(int32_t p, int32_t value) {
		params().getUnpatchedParamSet()->params[p].setCurrentValueBasicForSetup(value);
	}
	// Runs the effect, at no depth, and returns the volume it leaves for what follows.
	int32_t process(std::span<StereoSample> buffer) {
		int32_t volume = kStartVolume;
		modfx().processModFX(buffer, type_, 1 << 20, 0, &volume, &params(), true);
		return volume;
	}
	int32_t volumeAtFeedback(int32_t feedback) {
		set(params::UNPATCHED_MOD_FX_FEEDBACK, feedback);
		std::array<StereoSample, 1> buffer{};
		return process(buffer);
	}

private:
	ModFXProcessor& modfx() { return world_.synth->modfx; }
	ParamManager& params() { return world_.synth_clip->paramManager; }

	Instruments world_;
	ModFXType type_;
};

constexpr std::array<int32_t, 4> kFeedbacks{kMin, 0, 0x20000000, kMax};

void checkVolumes(ModFXType type, std::array<int32_t, 4> const& expected) {
	Effect effect(type);
	for (size_t i = 0; i < kFeedbacks.size(); ++i) {
		CHECK_EQUAL(expected[i], effect.volumeAtFeedback(kFeedbacks[i]));
	}
}

double power(std::span<const StereoSample> samples) {
	double sum = 0;
	for (StereoSample const& sample : samples) {
		sum += static_cast<double>(sample.l) * sample.l;
	}
	return sum;
}

using Kind = params::Kind;
constexpr int32_t kSynthVolume = params::GLOBAL_VOLUME_POST_FX;
constexpr double kWarbleGain = 5.02; // With no feedback
constexpr double kDimensionGain = 2.01;

int32_t position(int32_t userValue) {
	return static_cast<int32_t>((userValue * 85899345LL) + kMin);
}
// How much a volume knob's move turned the sound up, which goes by the knob's square.
double gainDb(int32_t before, int32_t after) {
	return 40 * std::log10((static_cast<double>(after) - kMin) / (static_cast<double>(before) - kMin));
}
void checkGain(double expected, int32_t before, int32_t after) {
	DOUBLES_EQUAL(expected, gainDb(before, after), 0.15);
}

AutoParam& unpatched(ParamManager& manager, int32_t p) {
	return manager.getUnpatchedParamSet()->params[p];
}
// Sets an unpatched param in an owner's preset and in one of its ParamManagers, which follows it.
void setUnpatched(ModControllableAudio& owner, ParamManager& manager, int32_t p, int32_t value) {
	*owner.getPresetValueStorage(manager.getUnpatchedParamSet()->getParamKind(), p) = value;
	parameterBaselinesChanged();
	unpatched(manager, p).setCurrentValueBasicForSetup(value);
}

// The world's synth with an effect, no feedback, and its volume here.
void setUpSynth(Instruments& world, ModFXType type, int32_t volume) {
	CHECK(world.synth->setModFXType(type));
	setUnpatched(*world.synth, world.synth_clip->paramManager, params::UNPATCHED_MOD_FX_FEEDBACK, kMin);
	turnPreset(*world.synth, world.synth_clip->paramManager, kSynthVolume, volume);
}
AutoParam& synthVolume(ParamManager& manager) {
	return manager.getPatchedParamSet()->params[kSynthVolume];
}
int32_t synthPresetVolume(Sound const& sound) {
	return sound.getPresetValue(Kind::PATCHED, kSynthVolume);
}
int32_t userVolume(int32_t userValue) {
	return getParamFromUserValue(kSynthVolume, userValue);
}

std::string saveOld(Song& song) {
	return without(save(song), R"(modFXVersion="2")");
}

ModControllableAudio& ownerOf(Clip& clip) {
	return *static_cast<ModControllableAudio*>(clip.output->toModControllable());
}

// Everything with a mod FX in a song, and its ParamManager: the synth, the kit, its drum, the audio track and the song.
struct Owner {
	ModControllableAudio* owner;
	ParamManager* params;

	[[nodiscard]] int32_t volume() const {
		return owner->asSound() != nullptr ? synthVolume(*params).getCurrentValue()
		                                   : unpatched(*params, params::UNPATCHED_VOLUME).getCurrentValue();
	}
	[[nodiscard]] int32_t presetVolume() const {
		return owner->asSound() != nullptr ? synthPresetVolume(*owner->asSound())
		                                   : owner->getPresetValue(Kind::UNPATCHED_GLOBAL, params::UNPATCHED_VOLUME);
	}
};
std::array<Owner, 5> ownersIn(Song& song, InstrumentClip& synth, InstrumentClip& kit, AudioClip& audio) {
	NoteRow* row = kit.noteRows.getElement(0);
	return {{{&ownerOf(synth), &synth.paramManager},
	         {&ownerOf(kit), &kit.paramManager},
	         {static_cast<SoundDrum*>(row->drum), &row->paramManager},
	         {&ownerOf(audio), &audio.paramManager},
	         {&song.globalEffectable, &song.paramManager}}};
}

// A kit with an effect which the knob for its depth turns off at 0.
void setUpKit(Instruments& world, ModFXType type, int32_t depth) {
	world.kit->modFXType_ = type;
	world.kit->currentModFXParam = ModFXParam::DEPTH;
	ParamManager& manager = world.kit_clip->paramManager;
	setUnpatched(*world.kit, manager, params::UNPATCHED_MOD_FX_FEEDBACK, kMin);
	setUnpatched(*world.kit, manager, params::UNPATCHED_MOD_FX_DEPTH, depth);
	setUnpatched(*world.kit, manager, params::UNPATCHED_VOLUME, position(25));
}
} // namespace

TEST_GROUP(ModFXLevelTests){};

TEST(ModFXLevelTests, FlangerAndPhaserKeepTheirVolume) {
	checkVolumes(ModFXType::FLANGER, {134217726, 130862826, 120482796, 54360424});
	checkVolumes(ModFXType::PHASER, {67108863, 65431413, 60241398, 27180212});
}

TEST(ModFXLevelTests, WarbleAndDimensionVolumeIgnoresFeedback) {
	checkVolumes(ModFXType::WARBLE, {75297382, 75297382, 75297382, 75297382});
	checkVolumes(ModFXType::DIMENSION, {75297382, 75297382, 75297382, 75297382});
}

TEST(ModFXLevelTests, WarbleAndDimensionPlayAtPlusOneDb) {
	for (ModFXType type : {ModFXType::WARBLE, ModFXType::DIMENSION}) {
		Effect effect(type);
		constexpr size_t kSettle = 4096;
		std::vector<StereoSample> input(kSettle + 4000); // 40 cycles after it settles
		for (size_t i = 0; i < input.size(); ++i) {
			const double phase = 2 * std::numbers::pi * 441 * static_cast<double>(i) / 44100;
			input[i] = StereoSample::fromMono(static_cast<int32_t>((1 << 24) * std::sin(phase)));
		}
		std::vector<StereoSample> output = input;
		const double volume = static_cast<double>(effect.process(output)) / kStartVolume;
		const double gain = power(std::span(output).subspan(kSettle)) / power(std::span(input).subspan(kSettle));
		DOUBLES_EQUAL(1.0, (10 * std::log10(gain)) + (20 * std::log10(volume)), 0.2);
	}
}

TEST(ModFXLevelTests, OldLevelOverNew) {
	DOUBLES_EQUAL(5.02, modfx::legacyLevelDB(ModFXType::WARBLE, kMin), 0.01);
	DOUBLES_EQUAL(4.80, modfx::legacyLevelDB(ModFXType::WARBLE, 0), 0.01);
	DOUBLES_EQUAL(-2.83, modfx::legacyLevelDB(ModFXType::WARBLE, kMax), 0.01);
	DOUBLES_EQUAL(2.01, modfx::legacyLevelDB(ModFXType::DIMENSION, 0), 0.01);
	DOUBLES_EQUAL(0, modfx::legacyLevelDB(ModFXType::FLANGER, 0), 0);
}

TEST(ModFXLevelTests, OnlyWarbleAndDimensionSaveAVersion) {
	Instruments world;
	for (int32_t type = 0; type < kNumModFXTypes; ++type) {
		const auto modFXType = static_cast<ModFXType>(type);
		world.synth->modFXType_ = modFXType; // Without the memory the effect needs, as nothing plays
		const size_t expected = modFXType == ModFXType::WARBLE || modFXType == ModFXType::DIMENSION ? 1 : 0;
		CHECK_EQUAL(expected, occurrences(save(*world.song), R"(modFXVersion="2")"));

		CapturedJsonSerializer writer;
		world.synth->Sound::writeToFile(writer, false, &world.synth_clip->paramManager, &world.synth_clip->arpSettings);
		CHECK_EQUAL(expected, occurrences(writer.bytes, R"("modFXVersion")"));
	}
}

TEST(ModFXLevelTests, ANewLevelLoadsUnchanged) {
	Instruments world;
	setUpSynth(world, ModFXType::WARBLE, 30);
	const Loaded loaded(save(*world.song));
	CHECK_EQUAL(userVolume(30), synthVolume(loaded.synthParams()).getCurrentValue());
	CHECK_EQUAL(userVolume(30), synthPresetVolume(*loaded.synth()));
}

TEST(ModFXLevelTests, AnOldLevelIsConvertedOnce) {
	Instruments world;
	setUpSynth(world, ModFXType::WARBLE, 30);
	const Loaded loaded(saveOld(*world.song));
	const int32_t volume = synthVolume(loaded.synthParams()).getCurrentValue();
	checkGain(kWarbleGain, userVolume(30), volume);
	CHECK_EQUAL(volume, synthPresetVolume(*loaded.synth()));
	CHECK_EQUAL(0, loaded.synthParams().getPatchedParamSet()->getClipValueStorage(kSynthVolume)->getOffset());
	CHECK(loaded.synth()->isBoundToPresetValues(&loaded.synthParams()));
	CHECK_EQUAL(0, loaded.synth()->legacyConversions);

	const Loaded again(loaded.saveAgain());
	CHECK_EQUAL(volume, synthVolume(again.synthParams()).getCurrentValue());
	CHECK_EQUAL(volume, synthPresetVolume(*again.synth()));
}

TEST(ModFXLevelTests, EachTypeAndFeedbackHasItsOwnGain) {
	struct Case {
		ModFXType type;
		int32_t feedback;
		double gain;
	};
	for (Case const& c : {Case{ModFXType::DIMENSION, kMin, kDimensionGain}, Case{ModFXType::WARBLE, 0, 4.80},
	                      Case{ModFXType::WARBLE, kMax, -2.83}, Case{ModFXType::FLANGER, kMin, 0}}) {
		Instruments world;
		setUpSynth(world, c.type, 30);
		setUnpatched(*world.synth, world.synth_clip->paramManager, params::UNPATCHED_MOD_FX_FEEDBACK, c.feedback);
		const Loaded loaded(saveOld(*world.song));
		checkGain(c.gain, userVolume(30), synthVolume(loaded.synthParams()).getCurrentValue());
		checkGain(c.gain, userVolume(30), synthPresetVolume(*loaded.synth()));
	}
}

TEST(ModFXLevelTests, AClipsOwnVolumeGainsTheSameDb) {
	Instruments world;
	setUpSynth(world, ModFXType::WARBLE, 30);
	turn(world.addSynthClip()->paramManager, kSynthVolume, 20);
	const Loaded loaded(saveOld(*world.song));
	checkGain(kWarbleGain, userVolume(20), synthVolume(loaded.synthParams(1)).getCurrentValue());
	checkGain(kWarbleGain, userVolume(30), synthPresetVolume(*loaded.synth()));
}

TEST(ModFXLevelTests, EachClipUsesItsOwnFeedback) {
	Instruments world;
	setUpSynth(world, ModFXType::WARBLE, 30);
	unpatched(world.addSynthClip()->paramManager, params::UNPATCHED_MOD_FX_FEEDBACK).setCurrentValueBasicForSetup(kMax);
	const Loaded loaded(saveOld(*world.song));
	checkGain(kWarbleGain, userVolume(30), synthVolume(loaded.synthParams(0)).getCurrentValue());
	checkGain(-2.83, userVolume(30), synthVolume(loaded.synthParams(1)).getCurrentValue());
}

TEST(ModFXLevelTests, AFadeStillEndsInSilence) {
	Instruments world;
	setUpSynth(world, ModFXType::WARBLE, 30);
	addNodes(synthVolume(world.synth_clip->paramManager), {{0, userVolume(30), true}, {48, kMin, true}});
	const Loaded loaded(saveOld(*world.song));
	AutoParam& volume = synthVolume(loaded.synthParams());
	checkGain(kWarbleGain, userVolume(30), volume.getClipValue());
	checkGain(kWarbleGain, userVolume(30), volume.getNodeValue(volume.nodeAt(0)));
	checkNodes({{0, volume.getClipValue(), true}, {48, kMin, true}}, volume);
}

TEST(ModFXLevelTests, AFullVolumeStopsAtTheMaximum) {
	Instruments world;
	setUpSynth(world, ModFXType::WARBLE, 40);
	const Loaded loaded(saveOld(*world.song));
	CHECK_EQUAL(kMax, synthVolume(loaded.synthParams()).getCurrentValue());
	CHECK_EQUAL(kMax, synthPresetVolume(*loaded.synth()));
}

TEST(ModFXLevelTests, KitsRowsAudioTracksAndTheSongConvert) {
	Instruments world;
	const auto owners = ownersIn(*world.song, *world.synth_clip, *world.kit_clip, *world.audio_clip);
	for (Owner const& each : owners) {
		if (each.owner->asSound() != nullptr) {
			turnPreset(*each.owner, *each.params, kSynthVolume, 25);
			continue;
		}
		static_cast<GlobalEffectable*>(each.owner)->currentModFXParam = ModFXParam::DEPTH;
		setUnpatched(*each.owner, *each.params, params::UNPATCHED_MOD_FX_DEPTH, position(25));
		setUnpatched(*each.owner, *each.params, params::UNPATCHED_VOLUME, position(25));
	}
	for (size_t i = 0; i < owners.size(); ++i) {
		for (Owner const& each : owners) {
			CHECK(each.owner->setModFXType(each.owner == owners[i].owner ? ModFXType::DIMENSION : ModFXType::NONE));
		}
		const Loaded loaded(saveOld(*world.song));
		const auto result =
		    ownersIn(*loaded.song, *loaded.clip(OutputType::SYNTH), *loaded.kitClip(), *loaded.audioClip());
		for (size_t j = 0; j < owners.size(); ++j) {
			const double gain = i == j ? kDimensionGain : 0;
			checkGain(gain, owners[j].volume(), result[j].volume());
			checkGain(gain, owners[j].presetVolume(), result[j].presetVolume());
			CHECK(result[j].owner->isBoundToPresetValues(result[j].params));
			CHECK_EQUAL(0, result[j].owner->legacyConversions);
		}
	}
}

TEST(ModFXLevelTests, AnEffectTurnedOffLeavesTheVolume) {
	Instruments world;
	setUpKit(world, ModFXType::WARBLE, kMin);
	{
		const Loaded loaded(saveOld(*world.song));
		CHECK_EQUAL(position(25),
		            unpatched(loaded.kitClip()->paramManager, params::UNPATCHED_VOLUME).getCurrentValue());
		CHECK_EQUAL(position(25),
		            ownerOf(*loaded.kitClip()).getPresetValue(Kind::UNPATCHED_GLOBAL, params::UNPATCHED_VOLUME));
	}
	// Automated, it's on somewhere
	addNodes(unpatched(world.kit_clip->paramManager, params::UNPATCHED_MOD_FX_DEPTH),
	         {{0, kMin, false}, {48, 0, false}});
	const Loaded loaded(saveOld(*world.song));
	checkGain(kWarbleGain, position(25),
	          unpatched(loaded.kitClip()->paramManager, params::UNPATCHED_VOLUME).getCurrentValue());
}

TEST(ModFXLevelTests, ASoundsDepthAtZeroStillConverts) {
	Instruments world;
	setUpSynth(world, ModFXType::WARBLE, 30);
	turnPreset(*world.synth, world.synth_clip->paramManager, params::GLOBAL_MOD_FX_DEPTH, 0);
	const Loaded loaded(saveOld(*world.song));
	checkGain(kWarbleGain, userVolume(30), synthVolume(loaded.synthParams()).getCurrentValue());
}

// As loading a synth from the browser leaves it (StorageManager::loadInstrumentFromFile()).
TEST(ModFXLevelTests, APresetConverts) {
	Instruments world;
	setUpSynth(world, ModFXType::WARBLE, 30);
	world.synth->legacyConversions = ModControllableAudio::kLegacyModFXLevel;

	ParamManagerForTimeline manager;
	auto* preset = static_cast<SoundInstrument*>(StorageManager::createNewInstrument(OutputType::SYNTH, &manager));
	CHECK(preset != nullptr);
	preset->setupAsBlankSynth(&manager);
	CHECK(preset->name.set("NO CLIP") == Error::NONE);
	CHECK(preset->setModFXType(ModFXType::WARBLE));
	unpatched(manager, params::UNPATCHED_MOD_FX_FEEDBACK).setCurrentValueBasicForSetup(kMin);
	turn(manager, kSynthVolume, 30);
	world.song->addOutput(preset);
	world.song->backUpParamManager(preset, nullptr, &manager, true);
	preset->legacyConversions = ModControllableAudio::kLegacyModFXLevel;

	world.song->convertLegacyParams(preset);
	ParamManager* backup = world.song->getBackedUpParamManagerPreferablyWithClip(preset, nullptr);
	CHECK(backup != nullptr);
	checkGain(kWarbleGain, userVolume(30), synthVolume(*backup).getCurrentValue());
	checkGain(kWarbleGain, userVolume(30), synthPresetVolume(*preset));
	CHECK(preset->isBoundToPresetValues(backup));
	CHECK_EQUAL(0, preset->legacyConversions);

	CHECK_EQUAL(userVolume(30), synthVolume(world.synth_clip->paramManager).getCurrentValue());
	CHECK_EQUAL(userVolume(30), synthPresetVolume(*world.synth));
}
