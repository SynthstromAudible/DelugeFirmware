// DOTT, the multiband compressor, as the compressor mode of a synth, a kit, its drums, an audio output and the song:
// its settings save with the song and load back, a song that never used it saves as before, a cloned output gets a
// DOTT of its own, and it runs only in DOTT mode with the compressor threshold up.
#include "CppUTest/TestHarness.h"
#include "dsp/compressor/multiband.h"
#include "instruments.h"
#include "model/clip/clip.h"
#include "processing/audio_output.h"
#include "song_files.h"
#include <array>
#include <cmath>
#include <format>
#include <string>

namespace {
using deluge::dsp::MultibandCompressor;

// Sets each of DOTT's settings away from its default, and from the other outputs' by seed.
void setAll(MultibandCompressor& dott, int32_t seed) {
	const auto knob = [&](int32_t n) { return static_cast<q31_t>((ONE_Q31 / 97) * (((seed * 13) + (n * 7)) % 97)); };
	dott.setCrossoverType(static_cast<uint8_t>(1 + (seed % 9)));
	dott.setSoftClipEnabled(false);
	dott.setAllRatios(knob(1));
	dott.setBlend(knob(2));
	dott.setAllAttacks(knob(3));
	dott.setAllReleases(knob(4));
	dott.setUpDownSkew(knob(5));
	dott.setCharacter(knob(6));
	dott.setVibe(knob(7));
	dott.setLowCrossoverKnob(knob(8));
	dott.setHighCrossoverKnob(knob(9));
	dott.setOutputGain(knob(10));
	dott.setVibePhaseOffset(1.5f + static_cast<float>(seed));
	dott.setFeelPhaseOffset(0.25f * static_cast<float>(seed));
	for (size_t band = 0; band < MultibandCompressor::kNumBands; band++) {
		dott.getBand(band).setOutputLevel(knob(11 + static_cast<int32_t>(band)));
		dott.getBand(band).setThresholdDown(knob(14 + static_cast<int32_t>(band)));
		dott.getBand(band).setRatioDown(knob(17 + static_cast<int32_t>(band)));
		dott.getBand(band).setRatioUp(knob(17 + static_cast<int32_t>(band)));
		dott.getBand(band).setBandwidth(knob(20 + static_cast<int32_t>(band)));
	}
}

// An output's compressor mode and each of its DOTT's settings, as a line of text
std::string describe(ModControllableAudio& output) {
	std::string text = std::format("mode {}", static_cast<int32_t>(output.compressorMode));
	MultibandCompressor* dott = output.multibandCompressor;
	if (dott == nullptr) {
		return text + " no DOTT";
	}
	text += std::format(" type {} clip {} ratio {} blend {} attack {} release {} skew {} character {} vibe {} xlow {} "
	                    "xhigh {} gain {} vibePhase {} characterPhase {}",
	                    dott->getCrossoverType(), dott->isSoftClipEnabled(), dott->getLinkedRatio(), dott->getBlend(),
	                    dott->getLinkedAttack(), dott->getLinkedRelease(), dott->getUpDownSkew(), dott->getCharacter(),
	                    dott->getVibe(), dott->getLowCrossoverKnob(), dott->getHighCrossoverKnob(),
	                    dott->getOutputGain(), dott->getVibePhaseOffset(), dott->getFeelPhaseOffset());
	for (size_t band = 0; band < MultibandCompressor::kNumBands; band++) {
		const auto& b = dott->getBand(band);
		text += std::format(" | band {} level {} threshold {} ratio {}/{} bandwidth {}", band, b.getOutputLevel(),
		                    b.getThresholdDown(), b.getRatioDown(), b.getRatioUp(), b.getBandwidth());
	}
	return text;
}

// The session clip of a song with the given output type.
Clip* clipFor(Song& song, OutputType type) {
	for (int32_t i = 0; i < song.sessionClips.getNumElements(); ++i) {
		Clip* clip = song.sessionClips.getClipAtIndex(i);
		if (clip->output->type == type) {
			return clip;
		}
	}
	FAIL("no clip of that type");
	return nullptr;
}

// The synth, kit, kit's sound drum, audio output and song's compressors
std::array<ModControllableAudio*, 5> compressorsOf(Song& song) {
	auto* kit = static_cast<Kit*>(clipFor(song, OutputType::KIT)->output);
	CHECK(kit->firstDrum != nullptr && kit->firstDrum->type == DrumType::SOUND);
	return {static_cast<SoundInstrument*>(clipFor(song, OutputType::SYNTH)->output), kit,
	        static_cast<SoundDrum*>(kit->firstDrum),
	        static_cast<AudioOutput*>(clipFor(song, OutputType::AUDIO)->output), &song.globalEffectable};
}

std::vector<StereoSample> sine(size_t count) {
	std::vector<StereoSample> out(count);
	for (size_t i = 0; i < count; i++) {
		auto s = static_cast<q31_t>(8388608.0 * std::sin(6.283185307179586 * 1000.0 * static_cast<double>(i) / 44100.));
		out[i] = {.l = s, .r = s};
	}
	return out;
}
} // namespace

TEST_GROUP(CompressorModeTests){};

// DOTT's mode and settings on a synth, a kit, its drum (whose DOTT is kept while it's back on the single-band
// compressor), an audio output and the song save, and load back as they were.
TEST(CompressorModeTests, DottSettingsLoadBackAsSaved) {
	Instruments world;
	const auto compressors = compressorsOf(*world.song);
	for (size_t i = 0; i < compressors.size(); i++) {
		CHECK(compressors[i]->setCompressorMode(CompressorMode::MULTIBAND));
		setAll(*compressors[i]->multibandCompressor, static_cast<int32_t>(i));
	}
	CHECK(world.drum->setCompressorMode(CompressorMode::SINGLE));

	std::array<std::string, 5> saved;
	std::ranges::transform(compressors, saved.begin(), [](ModControllableAudio* c) { return describe(*c); });
	std::string text = save(*world.song);
	Song* loaded = load(text);
	std::array<std::string, 5> read;
	std::ranges::transform(compressorsOf(*loaded), read.begin(), [](ModControllableAudio* c) { return describe(*c); });
	loaded->~Song();
	delugeDealloc(loaded);

	for (size_t i = 0; i < saved.size(); i++) {
		STRCMP_EQUAL(saved[i].c_str(), read[i].c_str());
	}
	CHECK(saved[2].starts_with("mode 0 type"));
}

// A song which never had DOTT saves no trace of it, so it saves as before.
TEST(CompressorModeTests, ASongWithoutDottSavesAsBefore) {
	Instruments world;
	const std::string text = save(*world.song);
	CHECK_EQUAL(std::string::npos, text.find("multibandCompressor"));
	CHECK_EQUAL(std::string::npos, text.find("dott"));
}

// An audio output cloned from one in DOTT mode, as duplicating its clip to a new track does, gets DOTT with the same
// settings but its own processor.
TEST(CompressorModeTests, ACloneGetsADottOfItsOwn) {
	Instruments world;
	CHECK(world.audio->setCompressorMode(CompressorMode::MULTIBAND));
	setAll(*world.audio->multibandCompressor, 3);
	AudioOutput* clone = world.song->createNewAudioOutput(nullptr);
	CHECK(clone != nullptr);
	clone->cloneFrom(world.audio);

	CHECK(clone->multibandCompressor != nullptr);
	CHECK(clone->multibandCompressor != world.audio->multibandCompressor);
	STRCMP_EQUAL(describe(*world.audio).c_str(), describe(*clone).c_str());
}

// DOTT changes the sound only in DOTT mode with the compressor threshold above 0. A synth's compressor is a
// single-band one until it's switched.
TEST(CompressorModeTests, DottRunsOnlyInItsModeWithTheThresholdUp) {
	Instruments world;
	ModControllableAudio& synth = *world.synth;
	CHECK(synth.compressorMode == CompressorMode::SINGLE);
	CHECK(synth.multibandCompressor == nullptr);

	const auto in = sine(256);
	auto out = in;
	synth.processMultibandCompressor(out, ONE_Q31 / 2);
	CHECK(std::ranges::equal(in, out, [](auto a, auto b) { return a.l == b.l && a.r == b.r; }));
	CHECK(synth.multibandCompressor == nullptr); // nothing allocated until DOTT is chosen

	CHECK(synth.setCompressorMode(CompressorMode::MULTIBAND));
	synth.multibandCompressor->setAllRatios(ONE_Q31);
	synth.processMultibandCompressor(out, 0);
	CHECK(std::ranges::equal(in, out, [](auto a, auto b) { return a.l == b.l && a.r == b.r; }));

	synth.processMultibandCompressor(out, ONE_Q31 / 2);
	CHECK_FALSE(std::ranges::equal(in, out, [](auto a, auto b) { return a.l == b.l && a.r == b.r; }));
}
