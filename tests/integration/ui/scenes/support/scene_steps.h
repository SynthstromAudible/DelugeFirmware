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

/// @file
/// @brief The input and frame vocabulary of the scene specs: a step a spec plays, the frame a side reads back, and
///        the side that plays steps into a view.

#include "support/popup_capture.h"
#include <algorithm>
#include <array>
#include <bitset>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
import deluge.ui.widgets.core.input;
import deluge.ui.shell.profile;

namespace deluge::ui::test::scene_steps {

/// @brief The pad grid's columns, sidebar included, and rows.
inline constexpr size_t kPadColumns = 18;
inline constexpr size_t kPadRows = 8;

/// @brief A step's popups as a frame holds them: each popup's text after `popup `, each cancel as `cancel`, one a line;
///        nothing else a capture records (a banner, an error, the working animation) is compared.
[[nodiscard]] inline std::string popups_text(const std::vector<deluge::ui::scenes::spec::PopupEvent>& events) {
	using Kind = deluge::ui::scenes::spec::PopupEvent::Kind;
	std::string out;
	for (const deluge::ui::scenes::spec::PopupEvent& e : events) {
		if (e.kind == Kind::POPUP || e.kind == Kind::PERSISTENT) {
			out += "popup " + e.text + '\n';
		}
		else if (e.kind == Kind::CANCEL) {
			out += "cancel\n";
		}
	}
	return out;
}

/// @brief One input event, as a parity script would write it.
struct Step {
	/// @brief What the step presses or turns.
	enum class Kind : uint8_t { Button, Pad, Encoder };
	Kind kind = Kind::Button;
	ui::shell::ButtonId button = ui::shell::ButtonId::None; ///< Kind::Button
	uint8_t x = 0;                                          ///< Kind::Pad: the column, sidebar included
	uint8_t y = 0;                                          ///< Kind::Pad: the row, 0 at the bottom
	bool down = false;                                      ///< Kind::Button and Kind::Pad: press or release
	widgets::core::EncoderRole encoder{};                   ///< Kind::Encoder
	int8_t detents = 0;                                     ///< Kind::Encoder: signed
	/// Every kind: how long the run waits after the step before it reads the frame, so a hold's timer runs out.
	uint16_t wait_ms = 0;

	/// @brief A button press or release.
	/// @param b The button. @param on True to press.
	/// @return The step.
	[[nodiscard]] static Step press(ui::shell::ButtonId b, bool on) {
		return Step{.kind = Kind::Button, .button = b, .down = on};
	}
	/// @brief A pad strike or release.
	/// @param x The column. @param y The row. @param on True to strike.
	/// @return The step.
	[[nodiscard]] static Step pad(uint8_t x, uint8_t y, bool on) {
		return Step{.kind = Kind::Pad, .x = x, .y = y, .down = on};
	}
	/// @brief An encoder turn.
	/// @param role The encoder. @param delta Signed detents.
	/// @return The step.
	[[nodiscard]] static Step turn(widgets::core::EncoderRole role, int8_t delta) {
		return Step{.kind = Kind::Encoder, .encoder = role, .detents = delta};
	}
	/// @brief This step, the frame after it read @p ms later.
	/// @param ms The wait. @return The step.
	[[nodiscard]] Step then_wait(uint16_t ms) const {
		Step out = *this;
		out.wait_ms = ms;
		return out;
	}
	[[nodiscard]] bool operator==(const Step&) const = default;
};

/// @brief What the surfaces and the model show after one step.
struct Frame {
	/// @brief One pad's colour, as the device would light it.
	struct Rgb {
		uint8_t r = 0;
		uint8_t g = 0;
		uint8_t b = 0;
		[[nodiscard]] bool operator==(const Rgb&) const = default;
	};
	std::string oled;                                          ///< the main panel, popups left out, as a PBM
	std::array<std::array<Rgb, kPadColumns>, kPadRows> pads{}; ///< [y][x], sidebar included
	std::string model;                                         ///< the side's model digest, as text
	std::string popups;                                        ///< the popups the step raised or cancelled, one a line
};

/// @brief The side of a run: a scene on a shell of its own over fake surfaces, or the app, its scenes on the app's
///        shell.
class Side {
public:
	virtual ~Side() = default;
	/// @brief Put the song back to the case's start and enter the view; the side may settle until `kFirstFrameMs`.
	virtual void enter() = 0;
	/// @brief Feed one step.
	/// @param step The step. @param at_ms The step's time, the same on both sides.
	virtual void feed(const Step& step, uint32_t at_ms) = 0;
	/// @brief Read what the view shows now.
	/// @param at_ms The time of the step just fed.
	/// @return The frame.
	[[nodiscard]] virtual Frame frame(uint32_t at_ms) = 0;
};

/// @brief A step's wait as `describe` appends it: nothing for none.
[[nodiscard]] inline std::string wait_text(const Step& s) {
	return s.wait_ms == 0 ? std::string{} : std::format(" then {} ms", s.wait_ms);
}

/// @brief One step, written as a parity script line would name it.
/// @param s The step.
/// @return Its text.
[[nodiscard]] inline std::string describe(const Step& s) {
	switch (s.kind) {
	case Step::Kind::Button:
		return std::format("button {} {}", static_cast<int>(s.button), s.down ? "down" : "up") + wait_text(s);
	case Step::Kind::Pad:
		return std::format("pad {} {} {}", s.x, s.y, s.down ? "down" : "up") + wait_text(s);
	case Step::Kind::Encoder:
		return std::format("encoder {} {:+}", static_cast<int>(s.encoder), s.detents) + wait_text(s);
	}
	return {};
}

/// @brief The time of the frame before the first step: a side may use the time before it to settle (a scene's
///        waveform reads), and steps follow it a millisecond apart, too close for any blink to change phase.
inline constexpr uint32_t kFirstFrameMs = 1000;

/// @brief A frame's pads as text: one row a line, top row first, each pad `rrggbb`.
/// @param f The frame.
/// @return The text.
[[nodiscard]] inline std::string describe_pads(const Frame& f) {
	std::string out;
	for (size_t row = 0; row < kPadRows; ++row) {
		for (const Frame::Rgb& c : f.pads[kPadRows - 1 - row]) {
			out += std::format("{:02x}{:02x}{:02x} ", c.r, c.g, c.b);
		}
		out += '\n';
	}
	return out;
}

/// @brief Every frame @p side shows for @p steps: the one before the first step, then one after each.
/// @param steps The input sequence. @param side The side to play it into.
/// @return The frames, one more than the steps.
[[nodiscard]] inline std::vector<Frame> record(std::span<const Step> steps, Side& side) {
	std::vector<Frame> frames;
	frames.reserve(steps.size() + 1);
	side.enter();
	uint32_t at = kFirstFrameMs;
	frames.push_back(side.frame(at));
	for (const Step& step : steps) {
		at += 1;
		side.feed(step, at);
		at += step.wait_ms; // a held pad's wait passes before its frame
		frames.push_back(side.frame(at));
	}
	return frames;
}

} // namespace deluge::ui::test::scene_steps
