/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once

#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <cstring>

// What the pads and LEDs look like, for the remote control (remote_control.h). PIC (pic.h) says what it's told to show,
// so this follows everything, scrolling included. No hardware or UI here, so the host specs cover it.

namespace deluge::hid::remote_control {

class Panel {
public:
	static constexpr size_t kColumns = 18; // With the sidebar
	static constexpr size_t kRows = 8;
	static constexpr size_t kColumnPairs = kColumns / 2;
	static constexpr size_t kNumLeds = 36;
	static constexpr size_t kNumKnobs = 2;
	static constexpr size_t kLedsPerKnob = 4;

	/// The first byte of what the computer's sent, and what follows it
	enum class Message : uint8_t {
		COLOURS =
		    0x44,    ///< Which pair of columns, then red, green and blue (halved) for each pad: up one, then the other
		LEDS = 0x45, ///< The buttons' LEDs, 7 to a byte from the lowest bit. Then the brightness (halved) of the 4 by
		             ///< the lower gold knob from the bottom up, and of the upper one's
		FLASHES = 0x46, ///< Pads flashing once: column * 8 + row, then the colour (bit 0 red, 1 green, 2 blue, 0 white)
	};

	static constexpr size_t kMaxFlashes = 32;
	/// Of one from nextMessage()
	static constexpr size_t kMaxMessageLength = 1 + 2 * kMaxFlashes;

	// ---- What the PIC's told

	/// colours are red, green and blue for each pad: up the left column, then the right
	void setColumnPair(size_t pair, uint8_t const* colours) {
		if (pair < kColumnPairs && memcmp(colours_[pair * 2], colours, kPairBytes) != 0) {
			memcpy(colours_[pair * 2], colours, kPairBytes);
			dirtyPairs_ |= 1 << pair;
		}
	}

	/// leftwards is the way the pads move
	void setupHorizontalScroll(bool leftwards, bool withSidebar) {
		scrollLeftwards_ = leftwards;
		scrollWidth_ = withSidebar ? kColumns : kColumns - 2;
	}

	/// Moves a row along by one, with this colour coming in at the end
	void scrollRow(size_t row, uint8_t r, uint8_t g, uint8_t b) {
		if (row >= kRows || scrollWidth_ == 0) {
			return;
		}
		size_t const last = scrollWidth_ - 1;
		for (size_t i = 0; i < last; i++) {
			size_t const to = scrollLeftwards_ ? i : last - i;
			memcpy(colours_[to][row], colours_[scrollLeftwards_ ? to + 1 : to - 1][row], 3);
		}
		uint8_t* const end = colours_[scrollLeftwards_ ? last : 0][row];
		end[0] = r;
		end[1] = g;
		end[2] = b;
		dirtyPairs_ |= (1 << (scrollWidth_ / 2)) - 1;
	}

	/// Moves everything by one row, with these colours (for each column) coming in. downwards is the way the pads move
	void scrollVertically(bool downwards, uint8_t const* colours) {
		for (size_t x = 0; x < kColumns; x++) {
			auto& column = colours_[x];
			memmove(column[downwards ? 0 : 1], column[downwards ? 1 : 0], (kRows - 1) * 3);
			memcpy(column[downwards ? kRows - 1 : 0], &colours[x * 3], 3);
		}
		dirtyPairs_ = kAllPairs;
	}

	void flash(size_t pad, uint8_t colour) {
		if (mirroring_ && pad < kRows * (kColumns - 2) && numFlashes_ < kMaxFlashes) {
			flashes_[numFlashes_++] = {static_cast<uint8_t>(pad), static_cast<uint8_t>(colour & 7)};
		}
	}

	void setLed(size_t led, bool on) {
		if (led < kNumLeds && leds_[led] != on) {
			leds_[led] = on;
			ledsDirty_ = true;
		}
	}

	void setKnobLeds(size_t knob, std::array<uint8_t, kLedsPerKnob> const& brightness) {
		if (knob < kNumKnobs && knobs_[knob] != brightness) {
			knobs_[knob] = brightness;
			ledsDirty_ = true;
		}
	}

	// ---- What the computer's sent

	/// Changes are kept either way, for when it's next on, but flashes aren't
	void setMirroring(bool on) {
		mirroring_ = on;
		if (!on) {
			numFlashes_ = 0;
		}
	}

	void sendEverything() {
		dirtyPairs_ = kAllPairs;
		ledsDirty_ = true;
	}

	/// Writes the next message there is to send, from its Message on, and returns its length. 0 if nothing's changed.
	/// out has room for kMaxMessageLength
	size_t nextMessage(uint8_t* out) {
		uint8_t* const start = out;
		if (dirtyPairs_ != 0) {
			size_t pair = 0;
			while (((dirtyPairs_ >> pair) & 1) == 0) {
				pair++;
			}
			dirtyPairs_ &= ~(1 << pair);
			*out++ = static_cast<uint8_t>(Message::COLOURS);
			*out++ = pair;
			uint8_t const* colours = colours_[pair * 2][0];
			for (size_t i = 0; i < kPairBytes; i++) {
				*out++ = halve(colours[i]);
			}
		}
		else if (ledsDirty_) {
			ledsDirty_ = false;
			*out++ = static_cast<uint8_t>(Message::LEDS);
			for (size_t i = 0; i < kNumLeds; i += 7) {
				uint8_t bits = 0;
				for (size_t j = 0; j < 7 && i + j < kNumLeds; j++) {
					bits |= leds_[i + j] << j;
				}
				*out++ = bits;
			}
			for (auto const& knob : knobs_) {
				for (uint8_t brightness : knob) {
					*out++ = halve(brightness);
				}
			}
		}
		else if (numFlashes_ != 0) {
			*out++ = static_cast<uint8_t>(Message::FLASHES);
			for (size_t i = 0; i < numFlashes_; i++) {
				*out++ = flashes_[i].pad;
				*out++ = flashes_[i].colour;
			}
			numFlashes_ = 0;
		}
		return out - start;
	}

private:
	static constexpr size_t kPairBytes = 2 * kRows * 3;
	static constexpr uint16_t kAllPairs = (1 << kColumnPairs) - 1;
	static_assert(2 + kPairBytes <= kMaxMessageLength);

	struct Flash {
		uint8_t pad;
		uint8_t colour;
	};

	/// MIDI has 7 bits. What's lit at all stays lit
	static uint8_t halve(uint8_t value) { return value == 255 ? 127 : (value + 1) >> 1; }

	uint8_t colours_[kColumns][kRows][3]{};
	std::array<std::array<uint8_t, kLedsPerKnob>, kNumKnobs> knobs_{};
	std::array<Flash, kMaxFlashes> flashes_{};
	std::bitset<kNumLeds> leds_;
	size_t numFlashes_ = 0;
	size_t scrollWidth_ = 0;
	uint16_t dirtyPairs_ = 0;
	bool ledsDirty_ = false;
	bool scrollLeftwards_ = false;
	bool mirroring_ = false;
};

inline Panel panel;

} // namespace deluge::hid::remote_control
