#include "ui/scenes/keyboard/layouts/velocity_drums.h"

#include "ui/scenes/keyboard/layout.h"
#include "ui/scenes/keyboard/notes.h"

import std.compat;

import deluge.ui.gfx.color;
import deluge.ui.gfx.palette;
import deluge.base.numeric.divide;
import deluge.base.text.number_format;

namespace deluge::ui::scenes::keyboard {

namespace {

namespace colors = deluge::ui::gfx::colors;
using base::numeric::divide;
using base::numeric::trunc_div;

/// @brief Whether @p a is before @p b on a clock that wraps.
constexpr bool earlier(uint32_t a, uint32_t b) {
	return static_cast<int32_t>(a - b) < 0;
}

} // namespace

uint32_t VelocityDrumsLayout::velocity_at(int32_t x, int32_t y, uint32_t edge_x, uint32_t edge_y) const {
	if (edge_x == 1) {
		return ctx_->settings.default_velocity * 2;
	}
	const bool odd_pad = edge_x % 2 == 1;
	const uint32_t x_limit = kWidth - 2 - edge_x; // the end of the second-to-last pad in a row (the regular pads)
	const bool x_adjust = odd_pad && static_cast<uint32_t>(x) > x_limit;
	const uint32_t local_x = x_adjust ? x - x_limit : static_cast<uint32_t>(divide(x, edge_x).remainder);
	if (edge_y == 1) {
		return static_cast<uint32_t>(trunc_div((local_x + 1) * 200, edge_x + x_adjust));
	}
	if (odd_pad && static_cast<uint32_t>(x) > kWidth - 2 - edge_x) {
		edge_x += 1;
	}
	uint32_t position = local_x + 1;
	position += static_cast<uint32_t>(divide(y, edge_y).remainder) * (edge_x + x_adjust);
	const auto step = static_cast<uint32_t>(trunc_div(0xFFFF, (edge_x + x_adjust) * edge_y));
	return (position * step) >> 8;
}

void VelocityDrumsLayout::evaluate(std::span<const PressedPad> presses) {
	notes_ = NotesState{};
	uint32_t active = 0;
	std::array<uint32_t, kMaxActiveNotes> on_times{};
	const uint32_t offset = state().drums.scroll_offset;
	const auto& zoom = kZoom[state().drums.zoom_level];
	const auto edge_x = static_cast<uint32_t>(zoom[0]);
	const auto edge_y = static_cast<uint32_t>(zoom[1]);
	const auto pads_per_row = static_cast<uint32_t>(trunc_div(kWidth, edge_x));
	const auto highest = static_cast<uint32_t>(highest_clip_note());
	const bool odd_pad = edge_x % 2 == 1 && edge_x > 1;
	for (const PressedPad& p : presses) {
		// The sidebar plays nothing.
		if (!p.active || p.x >= kWidth) {
			continue;
		}
		const auto x = static_cast<uint32_t>(p.x);
		const auto y = static_cast<uint32_t>(p.y);
		const bool x_adjust_note = odd_pad && x == kWidth - 1;
		const uint32_t note = static_cast<uint32_t>(trunc_div(x, edge_x)) - x_adjust_note
		                      + static_cast<uint32_t>(trunc_div(y, edge_y)) * pads_per_row + offset;
		if (note > highest) {
			continue; // an unlit pad
		}
		const uint32_t press_velocity = velocity_at(p.x, p.y, edge_x, edge_y) >> 1; // 0-127
		const uint8_t idx = notes_.enable(static_cast<uint8_t>(note), static_cast<uint8_t>(press_velocity));
		// `enable` returns `count` when the note could not be added (full, or past the keyboard's range).
		if (idx >= notes_.count) {
			continue;
		}
		if ((active & (1u << idx)) == 0) {
			active |= 1u << idx;
			on_times[idx] = p.time_last_press;
		}
		// The same note again: the later press's velocity.
		else if (earlier(on_times[idx], p.time_last_press)) {
			notes_.notes[idx].velocity = static_cast<uint8_t>(press_velocity);
			on_times[idx] = p.time_last_press;
		}
		// A note pressed just now becomes the selected drum.
		if (static_cast<int32_t>(ctx_->now_ms - on_times[idx]) < static_cast<int32_t>(ctx_->hold_ms)
		    && ctx_->notes != nullptr) {
			ctx_->notes->select_drum({.clip = ctx_->clip.clip, .note = static_cast<int32_t>(note), .kit = true});
		}
	}
}

void VelocityDrumsLayout::vertical(int32_t offset) {
	const auto edge_x = kZoom[state().drums.zoom_level][0];
	horizontal(offset * static_cast<int32_t>(trunc_div(kWidth, edge_x)), false, {}, false);
}

void VelocityDrumsLayout::horizontal(int32_t offset, bool shift, std::span<const PressedPad>, bool encoder_pressed) {
	project::KeyboardDrumsState& s = state().drums;
	bool zoom_changed = false;
	if (shift || encoder_pressed) {
		if (s.zoom_level + offset < kMinZoom || s.zoom_level + offset > kMaxZoom) {
			return;
		}
		s.zoom_level += offset;
		zoom_changed = true;
		popup("Zoom Level: " + deluge::base::text::int_text(s.zoom_level + 1));
		offset = 0; // the scroll is only put back in range
	}
	const auto& zoom = kZoom[s.zoom_level];
	const auto full_pads = static_cast<int32_t>(trunc_div(kHeight, zoom[1]) * trunc_div(kWidth, zoom[0]));
	const int32_t highest = std::max<int32_t>(0, highest_clip_note() + 1 - full_pads);
	const int32_t next = std::clamp(s.scroll_offset + offset, lowest_clip_note(), highest);
	if (next != s.scroll_offset || zoom_changed) {
		s.scroll_offset = next;
	}
}

void VelocityDrumsLayout::render(PadImage& image) {
	const auto highest = static_cast<uint32_t>(highest_clip_note());
	const uint32_t offset = state().drums.scroll_offset;
	const uint32_t hue_offset = ctx_->clip.colour_offset + 60;
	const auto& zoom = kZoom[state().drums.zoom_level];
	const auto edge_x = static_cast<uint32_t>(zoom[0]);
	const auto edge_y = static_cast<uint32_t>(zoom[1]);
	const uint32_t area_1 = edge_x * edge_y;
	const uint32_t area_2 = area_1 + edge_y;
	const bool odd_pad = edge_x % 2 == 1 && edge_x > 1;
	// Smaller pads dim more: a large lit area changing much is unpleasant.
	const float dim = std::min(0.25 + 0.65 * area_1 / 128, 0.75);
	const float initial = area_1 == 2 ? 0.25 : area_1 < 6 ? 0.045 : 0.015;
	const float step_1 = edge_x > 1 ? std::exp(-std::log(initial) / (area_1 - 1)) : 1;
	const float step_2 = odd_pad ? std::exp(-std::log(initial) / (area_2 - 1)) : 1;
	const auto pads_per_row = static_cast<uint32_t>(trunc_div(kWidth, edge_x));
	const auto pads_per_col = static_cast<uint32_t>(trunc_div(kHeight, edge_y));
	uint32_t note = offset;
	for (uint32_t pad_y = 0; pad_y < pads_per_col; ++pad_y) {
		const uint32_t y = pad_y * edge_y;
		for (uint32_t pad_x = 0; pad_x < pads_per_row; ++pad_x) {
			const uint32_t x = pad_x * edge_x;
			const gfx::Color colour =
			    gfx::Color::from_hue(static_cast<int32_t>((note * 14 + (note % 2 == 1 ? 107 : 0) + hue_offset) % 192));
			const bool enabled = notes_.enabled(static_cast<uint8_t>(note));
			const float brightness = enabled ? dim : 1;
			if (edge_x > 1) {
				const bool disabled = note > highest;
				const bool x_adjust = odd_pad && pad_x == pads_per_row - 1;
				const uint32_t width = edge_x + x_adjust;
				const uint32_t area = x_adjust ? area_2 : area_1;
				const float step = x_adjust ? step_2 : step_1;
				float intensity = initial;
				uint32_t x2 = 0;
				uint32_t y2 = 0;
				for (uint32_t i = 0; i < area; ++i) {
					image[y + y2][x + x2] =
					    disabled ? colors::black : colour.transform([brightness, intensity](uint8_t c) {
						    return c * brightness * intensity;
					    });
					if (++x2 == width) {
						x2 = 0;
						y2++;
					}
					intensity = disabled || i == area - 1 ? 1 : intensity * step;
				}
			}
			else if (note > highest) {
				image[y][x] = colors::black;
			}
			else {
				image[y][x] = enabled ? colour.transform([brightness](uint8_t c) { return c * brightness; }) : colour;
			}
			note++;
		}
	}
}

} // namespace deluge::ui::scenes::keyboard
