#pragma once
// Hand-written engine data for the engine view specs: the shapes an engine's drawing function would hand a view,
// computed here so the views are tested without any engine. Each mirrors a sketch on the canvas's engine boards.

#include <cmath>
#include <cstdint>
#include <vector>
import deluge.ui.widgets.core.peaks;
import deluge.ui.widgets.oled.fields;

namespace deluge::ui::views::oled::test {

inline constexpr float kTau = 6.2831853f;
inline constexpr float kPi = 3.14159265f;

/// @p n samples of one cycle of @p fn(u), u in 0..1.
template <typename Fn>
std::vector<float> wave(int32_t n, Fn fn) {
	std::vector<float> s(static_cast<size_t>(n));
	for (int32_t i = 0; i < n; i++) {
		s[static_cast<size_t>(i)] = fn(static_cast<float>(i) / static_cast<float>(n));
	}
	return s;
}

inline float frac(float x) {
	return x - std::floor(x);
}

/// A band-limited falling saw (12 harmonics), as the sketches draw it.
inline float saw(float u) {
	float a = 0.f;
	for (int h = 1; h <= 12; h++) {
		a += std::sin(static_cast<float>(h) * kTau * u) / static_cast<float>(h);
	}
	return a * 0.55f;
}

inline float tri(float u) {
	const float p = frac(u);
	return p < 0.25f ? 4.f * p : p < 0.75f ? 2.f - (4.f * p) : (4.f * p) - 4.f;
}

inline float square(float u, float width) {
	return frac(u) < width ? 0.8f : -0.8f;
}

/// A fold: what passes ±1 reflects back.
inline float fold(float v, float drive) {
	const float x = v * drive;
	const float m = frac((x + 1.f) / 4.f) * 4.f;
	return m < 2.f ? m - 1.f : 3.f - m;
}

/// The sketch's warp row: a saw whose phase another oscillator modulates, folded.
inline float warped_saw(float u) {
	return fold(saw(u + (0.12f * std::sin(kTau * 2.f * u))) * 0.8f, 1.6f);
}

/// Frame-major frames morphing a sine into a saw, back to front.
inline std::vector<float> sine_to_saw_table(int32_t count, int32_t len) {
	std::vector<float> s;
	for (int32_t k = 0; k < count; k++) {
		const float p = static_cast<float>(k) / static_cast<float>(count - 1);
		for (int32_t i = 0; i < len; i++) {
			const float u = static_cast<float>(i) / static_cast<float>(len);
			s.push_back(((1.f - p) * std::sin(kTau * u)) + (p * saw(u)));
		}
	}
	return s;
}

inline float sine_to_saw(float u, float p) {
	return ((1.f - p) * std::sin(kTau * u)) + (p * saw(u));
}

/// A flat read through @p table at @p position, @p n points.
inline std::vector<widgets::oled::ReadPoint> flat_read(float position, int32_t n) {
	std::vector<widgets::oled::ReadPoint> r;
	for (int32_t i = 0; i < n; i++) {
		const float x = static_cast<float>(i) / static_cast<float>(n - 1);
		r.push_back({.x = x, .frame = position, .value = sine_to_saw(x, position)});
	}
	return r;
}

/// The rotating wavetable's read: x = frac(1/2 + u cos t), frame = mirror(position + u sin t), u = phase - 1/2.
inline std::vector<widgets::oled::ReadPoint> tilted_read(float position, float angle, int32_t n) {
	std::vector<widgets::oled::ReadPoint> r;
	for (int32_t i = 0; i < n; i++) {
		const float u = (static_cast<float>(i) / static_cast<float>(n - 1)) - 0.5f;
		const float x = frac(0.5f + (u * std::cos(angle)));
		float y = std::fabs(position + (u * std::sin(angle)));
		y = std::fmod(y, 2.f);
		y = y > 1.f ? 2.f - y : y;
		r.push_back({.x = x, .frame = y, .value = sine_to_saw(x, y)});
	}
	return r;
}

/// A plucked string's shape: three harmonics weighted by where it was struck.
inline std::vector<float> plucked(int32_t n, float strike) {
	return wave(n, [strike](float u) {
		float y = 0.f;
		for (int h = 1; h <= 6; h++) {
			const float hf = static_cast<float>(h);
			y += std::sin(hf * kPi * strike) / (hf * hf) * std::sin(hf * kPi * u);
		}
		return y * 0.9f;
	});
}

/// The Helmholtz corner at @p at: two straight segments.
inline std::vector<float> bowed(int32_t n, float at) {
	return wave(n, [at](float u) {
		const float peak = 4.f * at * (1.f - at) * 0.8f;
		return u < at ? peak * u / at : peak * (1.f - u) / (1.f - at);
	});
}

inline std::vector<float> lens(int32_t n) {
	return wave(n, [](float u) { return 4.f * u * (1.f - u) * 0.8f; });
}

/// A decaying drum hit's peaks, two hits across the width.
inline std::vector<widgets::core::PeakCol> hit_peaks(int32_t n) {
	std::vector<widgets::core::PeakCol> p(static_cast<size_t>(n));
	for (int32_t x = 0; x < n; x++) {
		const float env = std::exp(-static_cast<float>(x % (n / 2)) / static_cast<float>(n / 2) * 2.5f);
		const float h = (0.25f + (0.75f * env)) * (0.6f + (0.4f * std::fabs(std::sin(static_cast<float>(x) * 0.9f))));
		const auto a = static_cast<int32_t>(h * 8388607.f);
		p[static_cast<size_t>(x)] = {.min24 = -a, .max24 = a, .valid = true};
	}
	return p;
}

} // namespace deluge::ui::views::oled::test
