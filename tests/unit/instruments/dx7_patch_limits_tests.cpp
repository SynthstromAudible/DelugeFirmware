// A DX7 patch's params are limited to what the engine takes as they're loaded (limitDxParams()): it looks its
// algorithms and envelopes up in tables by them.
#include "CppUTest/TestHarness.h"
#include "dsp/dx/engine.h"
#include "instruments.h"
#include "song_files.h"
#include "storage/DX7Cartridge.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>

namespace {
using Params = std::array<uint8_t, 156>;

struct Limit {
	size_t param;
	uint8_t highest;
};
constexpr Limit kLimits[] = {
    {0, 99},   {7, 99},   {11, 3},   {13, 7},   {14, 3},  {15, 7},  {16, 99}, {17, 1}, {18, 31}, // the first operator
    {19, 99},  {20, 14},                                                                         //
    {105, 99}, {125, 14},                                                                        // the last operator
    {126, 99}, {133, 99},                                                                        // pitch envelope
    {134, 31}, {135, 7},  {136, 1},                                                              // algorithm
    {137, 99}, {138, 99}, {139, 99}, {140, 99}, {141, 1}, {142, 5}, {143, 7},                    // LFO
};

void checkLimited(std::span<const uint8_t> params) {
	for (const Limit& limit : kLimits) {
		CHECK_COMPARE(static_cast<int>(params[limit.param]), <=, static_cast<int>(limit.highest));
	}
}

// A patch with each of those params at the highest it may be.
Params highestPatch() {
	Params params{};
	params.fill(1);
	for (const Limit& limit : kLimits) {
		params[limit.param] = limit.highest;
	}
	return params;
}

// The first patch of a sysex file with this data.
Params unpack(std::span<std::byte> sysex) {
	sysex[0] = std::byte{0xF0};
	sysex[1] = std::byte{0x43};
	sysex[sysex.size() - 2] = sysexChecksum(sysex.subspan(6, sysex.size() - 8));
	sysex[sysex.size() - 1] = std::byte{0xF7};

	auto cartridge = std::make_unique<DX7Cartridge>();
	CHECK(cartridge->load(sysex) == deluge::l10n::String::EMPTY_STRING);
	Params params{};
	cartridge->unpackProgram(params, 0);
	return params;
}
Params unpackSingleVoice(Params const& voice) {
	std::array<std::byte, kSmallSysexSize> sysex{};
	std::ranges::transform(std::span(voice).first(155), &sysex[6], [](uint8_t b) { return std::byte{b}; });
	return unpack(sysex);
}
} // namespace

TEST_GROUP(Dx7PatchLimitsTests) {
	DxEngine engine; // which making a DxPatch needs

	void setup() override {
		dxEngine = &engine;
	}
	void teardown() override {
		dxEngine = nullptr;
	}

	// A synth's patch as its preset or song loads it.
	Params loadSaved(Params const& saved) {
		static constexpr char kHex[] = "0123456789ABCDEF";
		std::string text = "<sound><osc1 dx7patch=\"";
		for (const uint8_t byte : saved) {
			text += kHex[byte >> 4];
			text += kHex[byte & 15];
		}
		text += "\" /></sound>";

		Instruments world;
		DxPatch patch;
		Source& source = world.synth->sources[0];
		source.dxPatch = &patch;
		XmlInMemory reader(text);
		STRCMP_EQUAL("sound", reader.readNextTagOrAttributeName());
		CHECK(world.synth->readFromFile(reader, world.song, nullptr, 0) == Error::NONE);
		source.dxPatch = nullptr; // it isn't the synth's to free
		Params loaded{};
		std::ranges::copy(patch.params, loaded.begin());
		return loaded;
	}
};

TEST(Dx7PatchLimitsTests, ACartridgesPatchIsLimited) {
	std::array<std::byte, kSysexSize> sysex{};
	std::ranges::fill(sysex, std::byte{0xFF});
	sysex[3] = std::byte{9};
	checkLimited(unpack(sysex));
}

TEST(Dx7PatchLimitsTests, ASingleVoicesPatchIsLimited) {
	Params voice{};
	voice.fill(0xFF);
	checkLimited(unpackSingleVoice(voice));
}

TEST(Dx7PatchLimitsTests, ASavedPatchIsLimited) {
	Params saved{};
	saved.fill(0xFF);
	const Params loaded = loadSaved(saved);
	checkLimited(loaded);
	CHECK_EQUAL(0xFF, loaded[155]); // the operators' switches aren't a DX7 param
}

TEST(Dx7PatchLimitsTests, APatchInRangeLoadsAsItIs) {
	Params patch = highestPatch();
	CHECK(loadSaved(patch) == patch);
	const Params voice = unpackSingleVoice(patch);
	CHECK(std::ranges::equal(std::span(voice).first(155), std::span(patch).first(155)));
}
