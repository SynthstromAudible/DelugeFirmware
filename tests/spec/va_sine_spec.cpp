#include "dsp/fixed/osc/analog/cores/sine.h"

#include "cppspec.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

// The virtual analog engine's sines feed back without a loop: y = sin(θ + β·y) with no delay in it is Kepler's
// equation, a sine read at a warped phase, and the cores read it at a cheap warp of the same shape (cores/sine.h).
// These check that it sounds like the equation solved directly (its harmonics' levels, in dB, which is what's heard),
// and colour, and the slope bound the FM warp's band limiting relies on.

namespace {

namespace analog = deluge::dsp::fixed::analog;
using analog::BlockParams;

constexpr double kTau = 6.283185307179586;

/// y = sin u, u = θ + β sin u, by Newton's method (steps capped, for β near 1 where the slope nearly vanishes)
double exact(double theta, double beta) {
	double u = theta + (beta * std::sin(theta));
	for (int i = 0; i < 400; i++) {
		const double slope = std::max(1. - (beta * std::cos(u)), 1e-12);
		const double step = std::clamp((u - (beta * std::sin(u)) - theta) / slope, -0.25, 0.25);
		u -= step;
	}
	return std::sin(u);
}

/// Core @p C at @p points phases across a cycle (θ = 2πj / points), at @p colour and @p shape
template <class C>
std::vector<double> render(float colour, float shape, int points = 4096) {
	const BlockParams params{.timbre = {0.f, 0.f}, .colour = {colour, colour}, .shape = {shape, shape}};
	const typename C::Coeffs coeffs = C::coeffs(params);
	const auto step = static_cast<uint32_t>(0x1p32 / points);
	std::vector<double> out;
	for (int j = 0; j < points; j += 4) {
		alignas(16) std::array<uint32_t, 4> phases{};
		for (uint32_t lane = 0; lane < 4; lane++) {
			phases[lane] = (static_cast<uint32_t>(j) + lane) * step;
		}
		alignas(16) std::array<float, 4> values{};
		C::evaluate(coeffs, analog::Lanes<>{Argon<uint32_t>::Load(phases.data())}).StoreTo(values.data());
		out.insert(out.end(), values.begin(), values.end());
	}
	return out;
}

/// The exact solution at the same phases as render()
std::vector<double> solution(double beta, int points = 4096) {
	std::vector<double> out;
	for (int j = 0; j < points; j++) {
		out.push_back(exact(kTau * j / points, beta));
	}
	return out;
}

double worst_difference(const std::vector<double>& a, const std::vector<double>& b) {
	double worst = 0;
	for (size_t i = 0; i < a.size(); i++) {
		worst = std::max(worst, std::abs(a[i] - b[i]));
	}
	return worst;
}

/// The wave's nth harmonic's level (its sine term: the waves are odd)
double harmonic(const std::vector<double>& wave, int n) {
	double sum = 0;
	const auto points = static_cast<double>(wave.size());
	for (size_t j = 0; j < wave.size(); j++) {
		sum += wave[j] * std::sin(kTau * n * static_cast<double>(j) / points);
	}
	return std::abs(sum) * 2. / points;
}

/// The worst difference, in dB, between two waves' harmonics 2 to @p last, each against its own fundamental: over the
/// harmonics @p reference has above @p floor dB
double worst_harmonic_db(const std::vector<double>& wave, const std::vector<double>& reference, int last = 6,
                         double floor = -40.) {
	const double wave_fundamental = harmonic(wave, 1);
	const double reference_fundamental = harmonic(reference, 1);
	double worst = 0;
	for (int n = 2; n <= last; n++) {
		const double want = 20. * std::log10(harmonic(reference, n) / reference_fundamental);
		if (want < floor) {
			continue;
		}
		const double got = 20. * std::log10(harmonic(wave, n) / wave_fundamental);
		worst = std::max(worst, std::abs(got - want));
	}
	return worst;
}

double rms(const std::vector<double>& wave) {
	double sum = 0;
	for (const double y : wave) {
		sum += y * y;
	}
	return std::sqrt(sum / static_cast<double>(wave.size()));
}

/// The wave's steepest slope, over the plain sine's (2π a cycle)
double steepest(const std::vector<double>& wave) {
	double worst = 0;
	for (size_t j = 0; j < wave.size(); j++) {
		worst = std::max(worst, std::abs(wave[(j + 1) % wave.size()] - wave[j]));
	}
	return worst * static_cast<double>(wave.size()) / kTau;
}

} // namespace

// clang-format off
describe va_sine("Virtual analog sine cores", $ {
	it("are the plain sine with no feedback or colour", _ {
		std::vector<double> sine;
		for (int j = 0; j < 4096; j++) {
			sine.push_back(std::sin(kTau * j / 4096));
		}
		// The oscillator's cosine polynomial is good to 8e-6 (sine_internal::kCosine1). The warpers' is shorter, good to
		// 9.2e-4 (sine_internal::kCosine): it's only modulation, and a degree less is cheaper every sample
		expect(worst_difference(render<analog::SineCore>(0.f, 0.f), sine)).to_be_less_than(1e-4);
		expect(worst_difference(render<analog::FeedbackSineCore>(0.f, 0.f), sine)).to_be_less_than(1e-3);
	});

	it("sound like the zero-lag feedback equation across the knob", _ {
		for (const float beta : {0.1f, 0.2f, 0.3f, 0.35f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f, 0.85f, 0.9f, 0.95f, 1.f}) {
			const auto model = render<analog::FeedbackSineCore>(0.f, beta);
			const auto exact = solution(std::min(beta, 0.995f)); // (at 1 the exact zero crossing is vertical)
			// Its first 8 harmonics' levels within 1.5 dB where they're above −30 dB, 2.5 dB above −40
			expect(worst_harmonic_db(model, exact, 8, -30.)).to_be_less_than(1.5);
			expect(worst_harmonic_db(model, exact, 8, -40.)).to_be_less_than(2.5);
		}
		// Negative shape is the same feedback
		expect(worst_harmonic_db(render<analog::FeedbackSineCore>(0.f, -0.5f), solution(0.5), 8, -30.))
		    .to_be_less_than(1.5);
	});

	it("look like it too", _ {
		for (const float beta : {0.3f, 0.6f, 0.9f}) {
			expect(worst_difference(render<analog::FeedbackSineCore>(0.f, beta), solution(beta))).to_be_less_than(0.07);
		}
	});

	it("keep their level as colour moves: exactly with no feedback, near enough with it", _ {
		const double plain = rms(render<analog::SineCore>(0.f, 0.f));
		for (const float colour : {0.3f, 0.7f, 1.f}) {
			expect(rms(render<analog::SineCore>(colour, 0.f)) / plain).to_be_between(0.999, 1.001);
		}
		for (const float beta : {0.5f, 1.f}) {
			const double fed_back = rms(render<analog::SineCore>(0.f, beta));
			for (const float colour : {0.3f, 1.f}) {
				expect(rms(render<analog::SineCore>(colour, beta)) / fed_back).to_be_between(0.9, 1.1);
			}
		}
	});

	it("take a sine toward its cube with colour", _ {
		// sin³ at the sine's RMS: E[sin⁶] = 5/16 against ½
		std::vector<double> cube;
		for (int j = 0; j < 4096; j++) {
			cube.push_back(std::pow(std::sin(kTau * j / 4096), 3) * std::sqrt(0.5 / 0.3125));
		}
		// Within 1e-2: the cube's third harmonic comes from a polynomial good to 2.9e-2, at about 0.3 of it
		// (sine_internal::kCosine3)
		const auto coloured = render<analog::SineCore>(1.f, 0.f);
		expect(worst_difference(coloured, cube)).to_be_less_than(1e-2);
		// What that sounds like: the cube's third harmonic where it should be (⅓ of the fundamental, −9.5 dB), and what
		// the polynomial adds, a little of the fifth harmonic and up, all more than 43 dB down
		const double fundamental = harmonic(coloured, 1);
		expect(20. * std::log10(harmonic(coloured, 3) / fundamental)).to_be_between(-9.7, -9.4);
		for (int n = 2; n <= 20; n++) {
			if (n != 3) {
				expect(20. * std::log10((harmonic(coloured, n) / fundamental) + 1e-12)).to_be_less_than(-43.);
			}
		}
	});

	it("take colour one way: the plain sine below 0, not a mirror of above it, and full colour past 1", _ {
		const auto plain = render<analog::SineCore>(0.f, 0.f);
		for (const float below : {-0.3f, -1.f, -2.f}) {
			expect(worst_difference(render<analog::SineCore>(below, 0.f), plain)).to_equal(0.0);
			expect(worst_difference(render<analog::SineCore>(below, 0.6f), render<analog::SineCore>(0.f, 0.6f)))
			    .to_equal(0.0);
		}
		expect(worst_difference(render<analog::SineCore>(2.f, 0.f), render<analog::SineCore>(1.f, 0.f))).to_equal(0.0);
		// (And it does move between: halfway is neither end)
		expect(worst_difference(render<analog::SineCore>(0.5f, 0.f), plain)).to_be_greater_than(0.05);
		expect(worst_difference(render<analog::SineCore>(0.5f, 0.f), render<analog::SineCore>(1.f, 0.f)))
		    .to_be_greater_than(0.05);
	});

	it("leave colour to the warp in the warpers' core", _ {
		expect(worst_difference(render<analog::FeedbackSineCore>(0.8f, 0.6f), render<analog::FeedbackSineCore>(0.f, 0.6f)))
		    .to_equal(0.0);
	});

	it("are never steeper than the warpers' bound says, within the 1% FmWarp::slew() allows", _ {
		for (const float beta : {0.f, 0.4f, 0.8f, 1.f}) {
			const BlockParams params{.timbre = {0.f, 0.f}, .colour = {0.f, 0.f}, .shape = {beta, beta}};
			expect(steepest(render<analog::FeedbackSineCore>(0.f, beta)))
			    .to_be_less_than(
			        static_cast<double>(analog::FeedbackSineCore::steepest(analog::FeedbackSineCore::coeffs(params)))
			        * 1.01);
		}
	});
});

CPPSPEC_SPEC(va_sine)
