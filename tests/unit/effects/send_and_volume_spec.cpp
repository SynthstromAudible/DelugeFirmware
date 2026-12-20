#include "dsp/core/fixed_point_names.h"
#include "dsp/core/stereo_sample.h"
#include "effects/send_and_volume.h"

#include "dsp/core/buffer_view.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "support/printers/fixed_point_printer.h"

#include <cppspec.hpp>

using namespace deluge::effects;
using deluge::dsp::StereoSample;

namespace {

std::vector<StereoSample> constant(size_t frames, int32_t l, int32_t r) {
	return std::vector<StereoSample>(
	    frames, StereoSample{.l = deluge::dsp::Q<31>::from_raw(l), .r = deluge::dsp::Q<31>::from_raw(r)});
}

bool same(const std::vector<StereoSample>& a, const std::vector<StereoSample>& b) {
	return std::ranges::equal(a, b, [](StereoSample x, StereoSample y) { return x.l == y.l && x.r == y.r; });
}

constexpr int32_t kVolume = 134217728; // unity post-FX and post-reverb volume

/// A volume word as the send and volume takes it.
constexpr deluge::dsp::Q<27> q27(int32_t word) {
	return deluge::dsp::Q<27>::from_raw(word);
}
/// A send or pan word as the send and volume takes it.
constexpr deluge::dsp::Q<31> q31(int32_t word) {
	return deluge::dsp::Q<31>::from_raw(word);
}

} // namespace

// clang-format off
describe send_and_volume("the reverb send, post-FX volume and pan", ${
	it("sends nothing at a send of 0", _ {
		SendAndVolume s;
		std::vector<StereoSample> block = constant(16, 1 << 28, 1 << 28);
		std::vector<int32_t> reverb(16, 0);
		const bool sent = s.process(block, deluge::dsp::typed_view(std::span{reverb}), {.post_fx_volume = q27(kVolume), .post_reverb_volume = q27(kVolume)});
		expect(sent).to_be_false();
		expect(std::ranges::all_of(reverb, [](int32_t v) { return v == 0; })).to_be_true();
	});
	it("adds the send to the reverb", _ {
		SendAndVolume s;
		std::vector<StereoSample> block = constant(16, 1 << 28, 1 << 28);
		std::vector<int32_t> reverb(16, 0);
		const bool sent = s.process(block, deluge::dsp::typed_view(std::span{reverb}),
		                            {.post_fx_volume = q27(kVolume), .post_reverb_volume = q27(kVolume), .reverb_send = q31(1 << 30)});
		expect(sent).to_be_true();
		expect(reverb[0]).not_().to_equal(0);
	});
	it("ignores pan when rendering in mono", _ {
		SendAndVolume panned;
		SendAndVolume centred;
		std::vector<StereoSample> a = constant(16, 1 << 28, 1 << 28);
		std::vector<StereoSample> b = constant(16, 1 << 28, 1 << 28);
		std::vector<int32_t> reverb(16, 0);
		(void)panned.process(a, deluge::dsp::typed_view(std::span{reverb}), {.post_fx_volume = q27(kVolume), .post_reverb_volume = q27(kVolume), .pan = q31(1 << 29),
		                                 .stereo = false});
		(void)centred.process(b, deluge::dsp::typed_view(std::span{reverb}), {.post_fx_volume = q27(kVolume), .post_reverb_volume = q27(kVolume), .stereo = false});
		expect(same(a, b)).to_be_true();
	});
	it("scales both channels alike at the centre and favours one side when panned in stereo", _ {
		SendAndVolume s;
		std::vector<StereoSample> block = constant(16, 1 << 28, 1 << 28);
		std::vector<int32_t> reverb(16, 0);
		(void)s.process(block, deluge::dsp::typed_view(std::span{reverb}), {.post_fx_volume = q27(kVolume), .post_reverb_volume = q27(kVolume)});
		expect(block[0].l.raw()).to_equal(block[0].r.raw());
		SendAndVolume right;
		std::vector<StereoSample> panned = constant(16, 1 << 28, 1 << 28);
		(void)right.process(panned, deluge::dsp::typed_view(std::span{reverb}), {.post_fx_volume = q27(kVolume), .post_reverb_volume = q27(kVolume), .pan = q31(1 << 29)});
		expect(panned[0].r).to_be_greater_than(panned[0].l);
	});
	it("pans a stereo signal to exact gains at a mid pan", _ {
		SendAndVolume s;
		std::vector<StereoSample> block = constant(4, 1 << 28, 1 << 28);
		std::vector<int32_t> reverb(4, 0);
		(void)s.process(block, deluge::dsp::typed_view(std::span{reverb}), {.post_fx_volume = q27(kVolume), .post_reverb_volume = q27(kVolume), .pan = q31(0x10000000)});
		expect(block[0].l.raw()).to_equal(201326592);
		expect(block[0].r.raw()).to_equal(268435424);
	});
	it("ramps a panned stereo signal by exact steps", _ {
		SendAndVolume s{q27(100000000)};
		std::vector<StereoSample> block = constant(4, 1 << 28, 1 << 28);
		std::vector<int32_t> reverb(4, 0);
		(void)s.process(block, deluge::dsp::typed_view(std::span{reverb}),
		                {.post_fx_volume = q27(kVolume), .post_reverb_volume = q27(kVolume), .pan = q31(0x10000000), .ramp = true});
		const std::vector<int32_t> left{block[0].l.raw(), block[1].l.raw(), block[2].l.raw(), block[3].l.raw()};
		const std::vector<int32_t> right{block[0].r.raw(), block[1].r.raw(), block[2].r.raw(), block[3].r.raw()};
		expect(left).to_equal(std::vector<int32_t>{214158240, 226989888, 239821536, 252653184});
		expect(right).to_equal(std::vector<int32_t>{285544288, 302653152, 319762016, 336870848});
	});
	it("ramps from a primed volume without a jump", _ {
		SendAndVolume s{std::nullopt};
		s.prime(q27(kVolume));
		std::vector<StereoSample> block = constant(16, 1 << 28, 1 << 28);
		std::vector<int32_t> reverb(16, 0);
		(void)s.process(block, deluge::dsp::typed_view(std::span{reverb}), {.post_fx_volume = q27(kVolume), .post_reverb_volume = q27(kVolume), .ramp = true});
		expect(block.front().l.raw()).to_equal(block.back().l.raw());
	});
	it("ramps from the last block's volume", _ {
		SendAndVolume s{std::nullopt};
		s.prime(q27(kVolume / 2));
		std::vector<StereoSample> block = constant(16, 1 << 28, 1 << 28);
		std::vector<int32_t> reverb(16, 0);
		(void)s.process(block, deluge::dsp::typed_view(std::span{reverb}), {.post_fx_volume = q27(kVolume), .post_reverb_volume = q27(kVolume), .ramp = true});
		expect(block.front().l).to_be_less_than(block.back().l);
	});
	it("leaves a primed volume alone once it has one", _ {
		SendAndVolume s{q27(kVolume)};
		s.prime(q27(kVolume / 2));
		std::vector<StereoSample> block = constant(16, 1 << 28, 1 << 28);
		std::vector<int32_t> reverb(16, 0);
		(void)s.process(block, deluge::dsp::typed_view(std::span{reverb}), {.post_fx_volume = q27(kVolume), .post_reverb_volume = q27(kVolume), .ramp = true});
		expect(block.front().l.raw()).to_equal(block.back().l.raw());
	});
});

CPPSPEC_SPEC(send_and_volume)
