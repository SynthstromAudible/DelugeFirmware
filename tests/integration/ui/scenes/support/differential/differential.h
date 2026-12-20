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
/// @brief The differential driver: one input sequence played into a legacy root view and into the scene that ports
///        it, a frame recorded after every step on each side, and the first step where the two differ.
///
/// Legacy and the scene act on the same song, so they cannot run in lockstep: a run plays the whole sequence into
/// legacy, puts the song back, then plays it into the scene. The README beside this file says how a view's spec
/// writes its two sides and its cases.

#include "support/popup_capture.h"
#include "ui/shell/profile.h"
#include "ui/widgets/core/input.h"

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

namespace deluge::ui::test::differential {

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

/// @brief A gesture: the steps one deliberate action takes (a tap is a press and a release; a chord holds one button
///        while it does the rest).
using Gesture = std::vector<Step>;

/// @brief What one frame field a case declares as a known difference, each with the D-row that accepts it.
struct Mask {
	static constexpr size_t kColumns = 18;
	static constexpr size_t kRows = 8;
	std::bitset<kColumns * kRows> pads; ///< pad cells left out of the comparison
	uint16_t pads_d_row = 0;            ///< the D-row the masked pads stand for
	uint16_t oled_d_row = 0;            ///< non-zero: the OLED is left out, for this D-row
	/// Non-empty: the OLED is left out (for `oled_d_row`) only in the frames whose legacy model contains this text.
	std::string_view oled_when{};
	/// Non-zero: the OLED is left out (for `oled_d_row`) only from a frame whose legacy model counts at least this many
	/// edit pad presses (`presses=N`) up to the next frame whose legacy model counts none.
	uint8_t oled_latch_presses = 0;
	/// Non-empty: the masked pads are left out only in the frames whose legacy model contains this text.
	std::string_view pads_when{};
	/// Non-empty: the frames whose models, both sides', contain this text are left out whole; one side's alone is
	/// compared.
	std::string_view skip_when{};
	uint16_t model_d_row = 0; ///< non-zero: the model digest is left out, for this D-row
	/// Non-empty: the model digest is left out (for `model_d_row`) only in the frames whose legacy model contains this
	/// text.
	std::string_view model_when{};
	/// Non-zero: the model digest's repaint `stale=` field is left out, for this D-row, in the frames whose legacy
	/// model contains `stale_when` (every frame when it is empty); the rest of the model is still compared.
	uint16_t stale_d_row = 0;
	std::string_view stale_when{};
	/// Non-empty: the `stale=` field is left out too (for `stale_d_row`) in the frame after one whose legacy model
	/// contains this text: its stale rows are read against that frame's pads, which a pads mask left uncompared.
	std::string_view stale_after_when{};
	uint16_t popups_d_row = 0; ///< non-zero: the popups are left out, for this D-row
	/// Non-zero: the frames from step `stop_at_step` on (up to `resume_at_step`) are left out, for this D-row; the
	/// steps still run.
	uint16_t stop_d_row = 0;
	size_t stop_at_step = 0;   ///< the first step `stop_d_row` leaves out
	size_t resume_at_step = 0; ///< non-zero: the first step compared again after `stop_at_step`
	/// @brief An OLED rectangle left out of the comparison, the rest of the panel still compared.
	struct OledArea {
		uint8_t x0 = 0; ///< the first column left out
		uint8_t x1 = 0; ///< one past the last column left out
		uint8_t y0 = 0; ///< the first row left out
		uint8_t y1 = 0; ///< one past the last row left out
	};
	/// Non-zero: `oled_areas`' pixels are left out, for this D-row, in the frames whose legacy model contains
	/// `oled_area_when` (every frame when it is empty). An empty area leaves nothing out.
	uint16_t oled_area_d_row = 0;
	std::array<OledArea, 2> oled_areas{};
	std::string_view oled_area_when{};
	/// Non-empty: `oled_areas` are left out only in the frame after each step this names.
	std::span<const size_t> oled_area_steps{};
	/// Non-zero: `press_screen_area`'s pixels are left out, for this D-row, in the frames whose legacy model contains
	/// `press_screen_when`, from the first of them to count an edit pad press (`presses=N`) until a frame without
	/// `press_screen_when`: a press held, and after its release. An empty area leaves nothing out.
	uint16_t press_screen_d_row = 0;
	OledArea press_screen_area{};
	std::string_view press_screen_when{};
	/// Non-zero: the param editor's value line is left out, for this D-row, in the frame after each step
	/// `value_line_steps` names; the rest of the panel is still compared.
	uint16_t value_line_d_row = 0;
	std::span<const size_t> value_line_steps{};
	/// Non-zero: the pads, model, `stale=` and popups masks hold only from this step's frame on (up to
	/// `masks_until_step`); the frames before are compared whole in those fields.
	size_t masks_from_step = 0;
	/// Non-zero: the pads, model, `stale=` and popups masks hold only in the frames before this step's.
	size_t masks_until_step = 0;

	/// @brief The param editor's value line: its third line of text.
	static constexpr OledArea kValueLine{.x0 = 32, .x1 = 96, .y0 = 32, .y1 = 42};

	/// @brief Leave the param editor's value line out while a press's value is on the screen, for @p d_row, in the
	///        frames whose legacy model contains @p when.
	/// @param d_row The D-row number. @param when The legacy model text that marks the param editor.
	void mask_press_screen(uint16_t d_row, std::string_view when) {
		press_screen_d_row = d_row;
		press_screen_area = kValueLine;
		press_screen_when = when;
	}

	/// @brief Leave pad (@p x, @p y) out, for @p d_row.
	/// @param x The column. @param y The row. @param d_row The D-row number.
	void mask_pad(size_t x, size_t y, uint16_t d_row) {
		pads.set(y * kColumns + x);
		pads_d_row = d_row;
	}
};

/// @brief A named input sequence, and what it masks.
struct Case {
	std::string name;
	std::vector<Step> steps;
	Mask mask{};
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
	std::string oled;                                                ///< the main panel, popups left out, as a PBM
	std::array<std::array<Rgb, Mask::kColumns>, Mask::kRows> pads{}; ///< [y][x], sidebar included
	std::string model;                                               ///< the side's model digest, as text
	std::string popups; ///< the popups the step raised or cancelled, one a line
	/// Pads a fixed oracle frame cannot speak for, left out of the comparison: what legacy lit there hid what lies
	/// under it.
	std::bitset<Mask::kColumns * Mask::kRows> pads_left_out{};
};

/// @brief The side of a run: a legacy view, or the scene that ports it.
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

/// @brief Where a run's two sides first disagree.
struct Divergence {
	size_t step = 0;          ///< the index of the step after which they differ
	std::string field;        ///< "oled", "pads", "model" or "popups"
	std::string legacy;       ///< legacy's value of that field
	std::string scene;        ///< the scene's value of that field
	std::string inputs;       ///< the steps up to and including that one
	std::string legacy_model; ///< legacy's model digest at that step, whatever the field
	std::string scene_model;  ///< the scene's model digest at that step, whatever the field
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

/// @brief A frame's pads as text: one row a line, top row first, each pad `rrggbb`, masked pads `------`.
/// @param f The frame. @param mask Which pads to print as masked.
/// @return The text.
[[nodiscard]] inline std::string describe_pads(const Frame& f, const Mask& mask) {
	std::string out;
	for (size_t row = 0; row < Mask::kRows; ++row) {
		const size_t y = Mask::kRows - 1 - row;
		for (size_t x = 0; x < Mask::kColumns; ++x) {
			if (mask.pads.test(y * Mask::kColumns + x) || f.pads_left_out.test(y * Mask::kColumns + x)) {
				out += "------ ";
				continue;
			}
			const Frame::Rgb& c = f.pads[y][x];
			out += std::format("{:02x}{:02x}{:02x} ", c.r, c.g, c.b);
		}
		out += '\n';
	}
	return out;
}

/// @brief @p model without its repaint digest's ` stale=../..` field.
[[nodiscard]] inline std::string without_stale(std::string model) {
	for (size_t at = model.find(" stale="); at != std::string::npos; at = model.find(" stale=", at)) {
		const size_t end = model.find_first_of(" \n;", at + 1);
		model.erase(at, end == std::string::npos ? std::string::npos : end - at);
	}
	return model;
}

/// @brief @p pbm, a plain PBM as `Frame::oled` holds it, with @p area's pixels cleared.
[[nodiscard]] inline std::string without_oled_area(std::string pbm, const Mask::OledArea& area) {
	// The header is "P1\n<w> <h>\n"; each row then holds its pixels as "0 " / "1 ", the last ending in a newline.
	size_t at = pbm.find('\n');
	at = at == std::string::npos ? at : pbm.find('\n', at + 1);
	for (size_t y = 0; at != std::string::npos && at + 1 < pbm.size(); ++y) {
		const size_t row = at + 1;
		at = pbm.find('\n', row);
		if (y < area.y0 || y >= area.y1) {
			continue;
		}
		for (size_t x = area.x0; x < area.x1 && row + (2 * x) < pbm.size() && pbm[row + (2 * x)] != '\n'; ++x) {
			pbm[row + (2 * x)] = '0';
		}
	}
	return pbm;
}

/// @brief @p pbm with every one of @p areas' pixels cleared.
[[nodiscard]] inline std::string without_oled_areas(std::string pbm, const std::array<Mask::OledArea, 2>& areas) {
	for (const Mask::OledArea& area : areas) {
		pbm = without_oled_area(std::move(pbm), area);
	}
	return pbm;
}

/// @brief The edit pad presses a model digest counts (its `presses=N`), 0 when it names none.
[[nodiscard]] inline int model_presses(std::string_view model) {
	constexpr std::string_view kKey = "presses=";
	const size_t at = model.find(kKey);
	if (at == std::string_view::npos) {
		return 0;
	}
	int n = 0;
	for (size_t i = at + kKey.size(); i < model.size() && model[i] >= '0' && model[i] <= '9'; ++i) {
		n = n * 10 + (model[i] - '0');
	}
	return n;
}

/// @brief The first field in which @p legacy and @p scene differ, under @p mask.
/// @param legacy_before Legacy's frame before @p legacy, none for the first.
/// @return "oled", "pads", "model" or "popups"; empty when they agree.
[[nodiscard]] inline std::string_view first_difference(const Frame& legacy, const Frame& scene, const Mask& mask,
                                                       const Frame* legacy_before = nullptr) {
	if (!mask.skip_when.empty() && legacy.model.find(mask.skip_when) != std::string::npos
	    && scene.model.find(mask.skip_when) != std::string::npos) {
		return {};
	}
	const bool oled_masked =
	    mask.oled_d_row != 0 && (mask.oled_when.empty() || legacy.model.find(mask.oled_when) != std::string::npos);
	const bool oled_area_masked =
	    mask.oled_area_d_row != 0
	    && (mask.oled_area_when.empty() || legacy.model.find(mask.oled_area_when) != std::string::npos);
	const bool press_screen_masked =
	    mask.press_screen_d_row != 0
	    && (mask.press_screen_when.empty() || legacy.model.find(mask.press_screen_when) != std::string::npos);
	if (!oled_masked) {
		std::string legacy_oled = legacy.oled;
		std::string scene_oled = scene.oled;
		if (oled_area_masked) {
			legacy_oled = without_oled_areas(std::move(legacy_oled), mask.oled_areas);
			scene_oled = without_oled_areas(std::move(scene_oled), mask.oled_areas);
		}
		if (press_screen_masked) {
			legacy_oled = without_oled_area(std::move(legacy_oled), mask.press_screen_area);
			scene_oled = without_oled_area(std::move(scene_oled), mask.press_screen_area);
		}
		if (legacy_oled != scene_oled) {
			return "oled";
		}
	}
	const bool pads_masked = mask.pads_when.empty() || legacy.model.find(mask.pads_when) != std::string::npos;
	for (size_t y = 0; y < Mask::kRows; ++y) {
		for (size_t x = 0; x < Mask::kColumns; ++x) {
			if (!(pads_masked && mask.pads.test(y * Mask::kColumns + x))
			    && !legacy.pads_left_out.test(y * Mask::kColumns + x) && !(legacy.pads[y][x] == scene.pads[y][x])) {
				return "pads";
			}
		}
	}
	const bool stale_after = !mask.stale_after_when.empty() && legacy_before != nullptr
	                         && legacy_before->model.find(mask.stale_after_when) != std::string::npos;
	const bool stale_masked =
	    mask.stale_d_row != 0
	    && (mask.stale_when.empty() || legacy.model.find(mask.stale_when) != std::string::npos || stale_after);
	const bool model_masked =
	    mask.model_d_row != 0 && (mask.model_when.empty() || legacy.model.find(mask.model_when) != std::string::npos);
	if (!model_masked
	    && (stale_masked ? without_stale(legacy.model) != without_stale(scene.model) : legacy.model != scene.model)) {
		return "model";
	}
	if (mask.popups_d_row == 0 && legacy.popups != scene.popups) {
		return "popups";
	}
	return {};
}

/// @brief @p mask as it holds in the frame after step @p step: outside its step window (`masks_from_step`,
///        `masks_until_step`) its pads, model, `stale=` and popups masks are dropped, and its OLED mask is dropped
///        while its press latch (`oled_latch_presses`) is not @p oled_latched, its OLED areas outside their steps
///        (`oled_area_steps`); its press screen mask is dropped while
///        @p press_screen_latched is false.
[[nodiscard]] inline Mask mask_at(const Mask& mask, size_t step, bool oled_latched, bool press_screen_latched = true) {
	Mask out = mask;
	const bool in_window = step >= mask.masks_from_step && (mask.masks_until_step == 0 || step < mask.masks_until_step);
	if (!in_window) {
		out.pads.reset();
		out.model_d_row = 0;
		out.stale_d_row = 0;
		out.popups_d_row = 0;
	}
	if (mask.oled_latch_presses != 0 && !oled_latched) {
		out.oled_d_row = 0;
	}
	if (!mask.oled_area_steps.empty() && !std::ranges::contains(mask.oled_area_steps, step)) {
		out.oled_area_d_row = 0;
	}
	if (!press_screen_latched) {
		out.press_screen_d_row = 0;
	}
	if (mask.value_line_d_row != 0 && std::ranges::contains(mask.value_line_steps, step)) {
		out.press_screen_d_row = mask.value_line_d_row;
		out.press_screen_area = Mask::kValueLine;
		out.press_screen_when = {};
	}
	return out;
}

/// @return For each of @p legacy's frames, whether @p mask's press latch holds there: set by a frame counting at least
///         `oled_latch_presses` edit pad presses, cleared by one counting none.
[[nodiscard]] inline std::vector<bool> oled_latches(const Mask& mask, std::span<const Frame> legacy) {
	std::vector<bool> out(legacy.size(), false);
	bool latched = false;
	for (size_t i = 0; i < legacy.size(); ++i) {
		const int presses = model_presses(legacy[i].model);
		if (mask.oled_latch_presses != 0 && presses >= mask.oled_latch_presses) {
			latched = true;
		}
		else if (presses == 0) {
			latched = false;
		}
		out[i] = latched;
	}
	return out;
}

/// @return For each of @p legacy's frames, whether @p mask's press screen holds there: set by a frame containing
///         `press_screen_when` and counting an edit pad press, cleared by one without `press_screen_when`.
[[nodiscard]] inline std::vector<bool> press_screen_latches(const Mask& mask, std::span<const Frame> legacy) {
	std::vector<bool> out(legacy.size(), false);
	bool latched = false;
	for (size_t i = 0; i < legacy.size(); ++i) {
		const bool in_view =
		    mask.press_screen_when.empty() || legacy[i].model.find(mask.press_screen_when) != std::string::npos;
		if (!in_view) {
			latched = false;
		}
		else if (model_presses(legacy[i].model) >= 1) {
			latched = true;
		}
		out[i] = latched;
	}
	return out;
}

/// @brief A difference from legacy's frames a run is expected to show, for a named reason: at @p step, @p field
///        differs, legacy's value there containing @p legacy and the scene's @p scene. The run carries on past it, so
///        the steps after it are still compared, and a run may have several; one that @p lingers is passed over until
///        @p field agrees again, and one that @p lasts ends the run.
struct NamedDifference {
	std::string_view run;    ///< the run's name, " (stopped)" or " (playing)" included
	size_t step;             ///< the step it differs at
	std::string_view field;  ///< "oled", "pads", "model" or "popups"
	std::string_view legacy; ///< text legacy's value of @p field contains there
	std::string_view scene;  ///< text the scene's value of @p field contains there
	bool lingers = false;    ///< it shows until @p field agrees again (a timed popup up on one side only)
	bool lasts = false;      ///< the sides part there for good (a value edited on one side only), so the run stops
	/// Non-zero: the scene's undo history holds this many more steps from here on (a menu's setting write, which main
	/// recorded no step for): the later models' `undo=` counts are compared this far apart, and while the scene's
	/// newest step is still of the added step's type (its `last=` here) the newest's type is legacy's; the rest as they
	/// are.
	uint8_t steps_added = 0;
};

/// @brief Whether @p named, for run @p run, is the difference @p field makes at @p step between @p legacy and
///        @p scene, those being the field's text on each side.
[[nodiscard]] inline bool names(const NamedDifference& named, std::string_view run, size_t step, std::string_view field,
                                std::string_view legacy, std::string_view scene) {
	return named.run == run && named.step == step && named.field == field && legacy.contains(named.legacy)
	       && scene.contains(named.scene);
}

/// @brief The text of @p frame's @p field a difference is reported and named by: `describe_pads` for the pads.
[[nodiscard]] inline std::string field_text(const Frame& frame, std::string_view field, const Mask& mask) {
	if (field == "oled") {
		return frame.oled;
	}
	if (field == "pads") {
		return describe_pads(frame, mask);
	}
	if (field == "model") {
		return frame.model;
	}
	return frame.popups;
}

/// @brief A run's named differences (`NamedDifference`), passed over as its frames are compared step by step.
class NamedMatcher {
public:
	/// @brief What a step's comparison comes to.
	enum class Verdict : uint8_t {
		Agrees,  ///< the frames agree, or differ as named: compare the next step
		Differs, ///< they differ, and not as named
		Ends,    ///< they differ as named by one that lasts: the run ends
	};

	/// @param run The run's name. @param named The named differences, any run's.
	NamedMatcher(std::string_view run, std::span<const NamedDifference> named) : run_{run} {
		std::ranges::copy_if(named, std::back_inserter(unmet_), [&](const NamedDifference& n) { return n.run == run; });
	}

	/// @brief Weigh @p step, whose frames first differ in @p field (empty when they agree), that field's text being
	///        @p legacy and @p scene.
	Verdict see(size_t step, std::string_view field, std::string_view legacy, std::string_view scene) {
		if (field.empty()) {
			return Verdict::Agrees;
		}
		const auto met = std::ranges::find_if(
		    unmet_, [&](const NamedDifference& n) { return names(n, run_, step, field, legacy, scene); });
		if (met == unmet_.end()) {
			return Verdict::Differs;
		}
		const NamedDifference n = *met;
		unmet_.erase(met);
		if (n.lingers) {
			lingering_ = std::string{field};
		}
		steps_added_ += n.steps_added;
		if (n.steps_added != 0) {
			added_last_ = std::string{last_token(scene)};
		}
		return n.lasts ? Verdict::Ends : Verdict::Agrees;
	}

	/// @brief The named differences not yet met.
	[[nodiscard]] const std::vector<NamedDifference>& unmet() const { return unmet_; }

	/// @brief `first_difference`, the field a lingering difference left differing passed over: the other fields are
	///        still compared, and it lingers until that field agrees.
	std::string_view first_difference(const Frame& legacy, const Frame& scene_frame, const Mask& mask,
	                                  const Frame* legacy_before) {
		const Frame scene = with_steps_removed(scene_frame, legacy, steps_added_, added_last_);
		if (lingering_.empty()) {
			return differential::first_difference(legacy, scene, mask, legacy_before);
		}
		if (differential::first_difference(legacy, with_field(legacy, scene, lingering_), mask, legacy_before)
		        .empty()) {
			lingering_.clear();
			return differential::first_difference(legacy, scene, mask, legacy_before);
		}
		return differential::first_difference(legacy, with_field(scene, legacy, lingering_), mask, legacy_before);
	}

private:
	static constexpr std::string_view kUndo = "undo=";
	static constexpr std::string_view kLast = "last=";

	/// @brief Where the token that starts with @p key begins in @p text, at or after @p from (a word's start, not
	///        inside another key), or npos.
	[[nodiscard]] static size_t key_at(std::string_view text, std::string_view key, size_t from = 0) {
		for (size_t at = text.find(key, from); at != std::string_view::npos; at = text.find(key, at + 1)) {
			if (at == 0 || text[at - 1] == ' ') {
				return at;
			}
		}
		return std::string_view::npos;
	}

	/// @brief Where the history's newest step type (`last=`, after its `undo=`; a model may name another) begins in
	///        @p text, or npos.
	[[nodiscard]] static size_t last_at(std::string_view text) {
		const size_t undo = key_at(text, kUndo);
		return undo == std::string_view::npos ? undo : key_at(text, kLast, undo);
	}

	/// @brief The history's `last=value` token in @p text, or empty.
	[[nodiscard]] static std::string_view last_token(std::string_view text) {
		const size_t at = last_at(text);
		if (at == std::string_view::npos) {
			return {};
		}
		const size_t end = text.find(' ', at);
		return text.substr(at, end == std::string_view::npos ? std::string_view::npos : end - at);
	}

	/// @brief @p frame with its model's `undo=` count less @p steps, the steps named differences added, and its newest
	///        step's type @p legacy's while it is the added steps' (@p added_last).
	[[nodiscard]] static Frame with_steps_removed(Frame frame, const Frame& legacy, uint32_t steps,
	                                              std::string_view added_last) {
		if (steps == 0 || key_at(frame.model, kUndo) == std::string::npos) {
			return frame;
		}
		if (const std::string_view last = last_token(frame.model); !last.empty() && last == added_last) {
			const std::string legacy_last{last_token(legacy.model)};
			frame.model.replace(last_at(frame.model), last.size(), legacy_last);
		}
		const size_t from = key_at(frame.model, kUndo) + kUndo.size(); // after the type's text, which may have moved it
		size_t to = from;
		uint32_t count = 0;
		while (to < frame.model.size() && std::isdigit(static_cast<unsigned char>(frame.model[to])) != 0) {
			count = (count * 10) + static_cast<uint32_t>(frame.model[to] - '0');
			++to;
		}
		if (count < steps) {
			return frame; // fewer steps than the named ones added: left as it is, so it differs where it should
		}
		frame.model.replace(from, to - from, std::to_string(count - steps));
		return frame;
	}

	/// @brief @p frame with its @p field taken from @p from.
	[[nodiscard]] static Frame with_field(Frame frame, const Frame& from, std::string_view field) {
		if (field == "oled") {
			frame.oled = from.oled;
		}
		else if (field == "pads") {
			frame.pads = from.pads;
		}
		else if (field == "model") {
			frame.model = from.model;
		}
		else {
			frame.popups = from.popups;
		}
		return frame;
	}

	std::string_view run_;
	std::vector<NamedDifference> unmet_;
	std::string lingering_;
	uint32_t steps_added_ = 0;
	std::string added_last_;
};

/// @brief What `run` found: the first difference not named, and the named ones it did not meet.
struct NamedRun {
	std::optional<Divergence> divergence;
	std::vector<NamedDifference> unmet;
};

/// @brief The time of the frame before the first step: a side may use the time before it to settle (a scene's
///        waveform reads), and steps follow it a millisecond apart, too close for any blink to change phase.
inline constexpr uint32_t kFirstFrameMs = 1000;

/// @brief Play @p c into @p legacy, then into @p scene, and find the first step whose frames differ.
///
/// The frame before the first step is read at `kFirstFrameMs`; each step is fed a millisecond after the frame before
/// it, and its frame is read its `wait_ms` later: the same times on both sides.
/// @param c The case. @param legacy The legacy side. @param scene The scene side.
/// @param named The differences @p c is expected to show (`NamedDifference`), passed over as they are met.
/// @return The first difference not named, and those named it did not meet.
[[nodiscard]] inline NamedRun run_named(const Case& c, Side& legacy, Side& scene,
                                        std::span<const NamedDifference> named) {
	std::vector<Frame> recorded;
	recorded.reserve(c.steps.size() + 1);
	legacy.enter();
	uint32_t at = kFirstFrameMs;
	recorded.push_back(legacy.frame(at));
	for (const Step& step : c.steps) {
		at += 1;
		legacy.feed(step, at);
		at += step.wait_ms;
		recorded.push_back(legacy.frame(at));
	}

	const std::vector<bool> latched = oled_latches(c.mask, recorded);
	const std::vector<bool> press_screen = press_screen_latches(c.mask, recorded);
	NamedMatcher matcher{c.name, named};
	scene.enter();
	std::string inputs;
	at = kFirstFrameMs;
	for (size_t i = 0; i <= c.steps.size(); ++i) {
		if (i > 0) {
			at += 1;
			scene.feed(c.steps[i - 1], at);
			at += c.steps[i - 1].wait_ms;
			inputs += describe(c.steps[i - 1]) + '\n';
		}
		const Frame got = scene.frame(at);
		if (c.mask.stop_d_row != 0 && i >= c.mask.stop_at_step
		    && (c.mask.resume_at_step == 0 || i < c.mask.resume_at_step)) {
			continue;
		}
		const std::string_view field = matcher.first_difference(
		    recorded[i], got, mask_at(c.mask, i, latched[i], press_screen[i]), i > 0 ? &recorded[i - 1] : nullptr);
		const std::string legacy_text = field.empty() ? std::string{} : field_text(recorded[i], field, c.mask);
		const std::string scene_text = field.empty() ? std::string{} : field_text(got, field, c.mask);
		const NamedMatcher::Verdict verdict = matcher.see(i, field, legacy_text, scene_text);
		if (verdict == NamedMatcher::Verdict::Ends) {
			break;
		}
		if (verdict == NamedMatcher::Verdict::Differs) {
			return {.divergence = Divergence{.step = i,
			                                 .field = std::string{field},
			                                 .legacy = legacy_text,
			                                 .scene = scene_text,
			                                 .inputs = inputs,
			                                 .legacy_model = recorded[i].model,
			                                 .scene_model = got.model},
			        .unmet = matcher.unmet()};
		}
	}
	return {.unmet = matcher.unmet()};
}

/// @brief Play @p c into @p legacy, then into @p scene, and find the first step whose frames differ: `run_named` with
///        no difference named.
[[nodiscard]] inline std::optional<Divergence> run(const Case& c, Side& legacy, Side& scene) {
	return run_named(c, legacy, scene, {}).divergence;
}

/// @brief The report a spec compares with the empty string: empty when the case agrees, otherwise the case, the
///        step, the field, both values and the input that reached them.
/// @param c The case. @param d What `run` returned.
/// @return The report.
[[nodiscard]] inline std::string report(const Case& c, const std::optional<Divergence>& d) {
	if (!d) {
		return {};
	}
	std::string out = std::format("DIFFERENTIAL {} step={} field={}\n--- input\n{}--- legacy\n{}\n--- scene\n{}\n",
	                              c.name, d->step, d->field, d->inputs, d->legacy, d->scene);
	if (d->field != "model") {
		out += std::format("--- models\nlegacy {}\nscene  {}\n", d->legacy_model, d->scene_model);
	}
	return out;
}

/// @brief `report` for a `run_named`: empty when @p c differs from legacy only as named, every named difference met.
[[nodiscard]] inline std::string report_named(const Case& c, const NamedRun& r) {
	std::string out;
	for (const NamedDifference& n : r.unmet) {
		out += std::format("NAMED DIFFERENCE {} not met: step={} field={}\n", c.name, n.step, n.field);
	}
	return out + report(c, r.divergence);
}

/// @brief A seeded walk of @p length gestures drawn from @p alphabet.
///
/// The generator is a fixed 64-bit linear congruential one, so a seed walks the same steps on every platform and
/// standard library.
/// @param name The case's name; the seed is appended. @param seed The seed.
/// @param alphabet The gestures to draw from. @param length How many gestures.
/// @return The case.
[[nodiscard]] inline Case random_walk(std::string_view name, uint64_t seed, std::span<const Gesture> alphabet,
                                      size_t length) {
	Case c{.name = std::format("{} seed {}", name, seed)};
	uint64_t state = seed * 0x9E3779B97F4A7C15ull + 1;
	for (size_t i = 0; i < length && !alphabet.empty(); ++i) {
		state = state * 6364136223846793005ull + 1442695040888963407ull;
		const Gesture& g = alphabet[(state >> 33) % alphabet.size()];
		c.steps.insert(c.steps.end(), g.begin(), g.end());
	}
	return c;
}

} // namespace deluge::ui::test::differential
