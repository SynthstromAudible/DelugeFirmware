// The resources library's WAV reader: PCM 16/24/32-bit and float, channel 0, a clm chunk's cycle size, and the
// files it refuses.

#include "plugin/resources/wav_reader.h"

#include <cppspec.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string_view>
#include <vector>

namespace {

namespace res = deluge::plugin::resources;

void put_u16(std::vector<std::byte>& out, uint32_t v) {
	out.push_back(static_cast<std::byte>(v & 0xFF));
	out.push_back(static_cast<std::byte>((v >> 8) & 0xFF));
}
void put_u32(std::vector<std::byte>& out, uint32_t v) {
	put_u16(out, v & 0xFFFF);
	put_u16(out, v >> 16);
}
void put_tag(std::vector<std::byte>& out, std::string_view tag) {
	for (const char c : tag) {
		out.push_back(static_cast<std::byte>(c));
	}
}

struct Wav {
	uint16_t format = 1; ///< 1 PCM, 3 float.
	uint16_t bits = 16;
	uint16_t channels = 1;
	std::vector<uint32_t> frames; ///< Each sample's raw bits, channel by channel.
	std::string_view clm;         ///< A clm chunk's text, if any.
	bool data = true;             ///< Whether a data chunk is written.
	uint32_t data_extra = 0;      ///< Bytes the data chunk claims beyond what it holds.
};

[[nodiscard]] std::vector<std::byte> wav_bytes(const Wav& w) {
	std::vector<std::byte> body;
	put_tag(body, "WAVE");
	put_tag(body, "fmt ");
	put_u32(body, 16);
	put_u16(body, w.format);
	put_u16(body, w.channels);
	put_u32(body, 44100);
	put_u32(body, 44100U * w.channels * (w.bits / 8U));
	put_u16(body, w.channels * (w.bits / 8U));
	put_u16(body, w.bits);
	if (!w.clm.empty()) {
		put_tag(body, "clm ");
		put_u32(body, static_cast<uint32_t>(w.clm.size()));
		put_tag(body, w.clm);
		if (w.clm.size() % 2 != 0) {
			body.push_back(std::byte{0});
		}
	}
	if (w.data) {
		const uint32_t bytes = static_cast<uint32_t>(w.frames.size()) * (w.bits / 8U);
		put_tag(body, "data");
		put_u32(body, bytes + w.data_extra);
		for (const uint32_t s : w.frames) {
			for (uint32_t k = 0; k < w.bits / 8U; ++k) {
				body.push_back(static_cast<std::byte>((s >> (8 * k)) & 0xFF));
			}
		}
	}
	std::vector<std::byte> out;
	put_tag(out, "RIFF");
	put_u32(out, static_cast<uint32_t>(body.size()));
	out.insert(out.end(), body.begin(), body.end());
	return out;
}

[[nodiscard]] uint32_t float_bits(float f) {
	uint32_t u = 0;
	std::memcpy(&u, &f, sizeof u);
	return u;
}

} // namespace

// clang-format off
describe wav_reader("the resources library's WAV reader", ${
	it("reads 16-bit, 24-bit, 32-bit and float PCM, channel 0", _ {
		const std::vector<Wav> cases{
		    {.format = 1, .bits = 16, .frames = {0x4000, 0xC000}},
		    {.format = 1, .bits = 24, .frames = {0x400000, 0xC00000}},
		    {.format = 1, .bits = 32, .frames = {0x40000000, 0xC0000000}},
		    {.format = 3, .bits = 32, .frames = {float_bits(0.5f), float_bits(-0.5f)}},
		    {.format = 1, .bits = 16, .channels = 2, .frames = {0x4000, 0x1111, 0xC000, 0x2222}},
		};
		for (const Wav& w : cases) {
			const auto read = res::read_wav(wav_bytes(w));
			expect(read.has_value()).to_equal(true);
			expect(read->samples.size()).to_equal(std::size_t{2});
			expect(read->samples[0]).to_be_within(1e-6f).of(0.5f);
			expect(read->samples[1]).to_be_within(1e-6f).of(-0.5f);
			expect(read->cycle_size).to_equal(uint32_t{2048});
		}
	});

	it("takes a clm chunk's cycle size", _ {
		const auto read = res::read_wav(wav_bytes({.frames = {0, 0, 0, 0}, .clm = "<!>256 10000000 wavetable"}));
		expect(read.has_value()).to_equal(true);
		expect(read->cycle_size).to_equal(uint32_t{256});
	});

	it("refuses a file with no data chunk, a truncated one, or a format it does not read", _ {
		expect(res::read_wav(wav_bytes({.frames = {0, 0}, .data = false})).has_value()).to_equal(false);
		expect(res::read_wav(wav_bytes({.frames = {0, 0}, .data_extra = 64})).has_value()).to_equal(false);
		expect(res::read_wav(wav_bytes({.bits = 8, .frames = {0, 0}})).has_value()).to_equal(false);
		expect(res::read_wav(wav_bytes({.format = 2, .frames = {0, 0}})).has_value()).to_equal(false);
		std::vector<std::byte> riff = wav_bytes({.frames = {0, 0}});
		riff[0] = std::byte{'X'};
		expect(res::read_wav(riff).has_value()).to_equal(false);
		expect(res::read_wav({}).has_value()).to_equal(false);
		std::vector<std::byte> cut = wav_bytes({.frames = {0, 0}});
		cut.resize(20); // inside the fmt chunk
		expect(res::read_wav(cut).has_value()).to_equal(false);
	});
});
// clang-format on

CPPSPEC_SPEC(wav_reader)
