#pragma once
/// @file
/// @brief A hand on the arranger's root view for behaviour specs: pads, buttons and turns fed through the scene side of
///        the arranger rig on a running clock, and the arrangement read back as plain facts.

#include "definitions_cxx.hpp"
#include "model/clip/clip.h"
#include "model/output.h"
#include "model/song/song.h"
#include "model/topology/topology_snapshot.h"
#include "support/arranger_rig.h"
#include "support/scene_steps.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
import deluge.ui.widgets.core.input;
import deluge.ui.shell.profile;

namespace deluge::ui::test::arranger_behaviour {

namespace ar = deluge::ui::test::arranger;
namespace script = deluge::ui::test::scene_steps;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

/// @brief The pad columns beside the main pads: the status pads and the audition pads.
inline constexpr uint8_t kStatus = 16;
inline constexpr uint8_t kAudition = 17;

/// @brief Longer than a short press: a pad held this long no longer taps.
inline constexpr uint32_t kLongMs = 600;

/// @brief One instance as the arrangement holds it.
struct Inst {
	uint32_t id = 0;
	int32_t pos = 0;
	int32_t length = 0;
	bool has_clip = false;
	bool session_clip = false; ///< the clip is a session clip, not an arrangement-only one
	uint32_t clip_id = 0;
	[[nodiscard]] bool operator==(const Inst&) const = default;
};

/// @return The instances of the track at @p index in the song's order, first to last.
[[nodiscard]] inline std::vector<Inst> insts(int32_t index) {
	std::vector<Inst> out;
	for (const deluge::model::InstanceView& v : ar::instances(index)) {
		out.push_back({.id = std::to_underlying(v.id),
		               .pos = v.pos,
		               .length = v.length,
		               .has_clip = v.clip != nullptr,
		               .session_clip = v.clip != nullptr && !v.clip->isArrangementOnlyClip(),
		               .clip_id = v.clip != nullptr ? v.clip->id() : 0});
	}
	return out;
}

/// @return The instance of @p list starting at @p pos, none if there is none.
[[nodiscard]] inline std::optional<Inst> at_pos(const std::vector<Inst>& list, int32_t pos) {
	const auto found = std::ranges::find(list, pos, &Inst::pos);
	return found == list.end() ? std::nullopt : std::optional{*found};
}
/// @return The instance of @p list with @p id, none if there is none.
[[nodiscard]] inline std::optional<Inst> with_id(const std::vector<Inst>& list, uint32_t id) {
	const auto found = std::ranges::find(list, id, &Inst::id);
	return found == list.end() ? std::nullopt : std::optional{*found};
}
/// @return Whether @p text holds @p part.
[[nodiscard]] inline bool contains(std::string_view text, std::string_view part) {
	return text.find(part) != std::string_view::npos;
}

/// @return Every track's instances, in the song's order, as one string: what an edit to the arrangement changes.
[[nodiscard]] inline std::string arrangement() {
	std::string out;
	const int32_t n = currentSong->getNumOutputs();
	for (int32_t t = 0; t < n; ++t) {
		out += std::format("[t{}:", std::to_underlying(ar::track(t)));
		for (const Inst& i : insts(t)) {
			out += std::format(" i{}@{}+{}c{}{}", i.id, i.pos, i.length, i.clip_id,
			                   i.has_clip ? (i.session_clip ? 's' : 'a') : '-');
		}
		out += ']';
	}
	return out;
}

/// @return The tracks' ids in the song's order.
[[nodiscard]] inline std::vector<uint32_t> track_order() {
	std::vector<uint32_t> out;
	for (int32_t t = 0; t < currentSong->getNumOutputs(); ++t) {
		out.push_back(std::to_underlying(ar::track(t)));
	}
	return out;
}

/// @return The arrangement's scroll, in ticks.
[[nodiscard]] inline int32_t x_scroll() {
	return currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT];
}
/// @return The arrangement's zoom, in ticks a column.
[[nodiscard]] inline int32_t x_zoom() {
	return currentSong->persistentView.xZoom[NAVIGATION_ARRANGEMENT];
}
/// @return The first track the rows show.
[[nodiscard]] inline int32_t y_scroll() {
	return currentSong->persistentView.arrangementYScroll;
}
/// @return Whether the arrangement follows the play cursor.
[[nodiscard]] inline bool following() {
	return currentSong->persistentView.arrangerAutoScrollModeActive;
}

/// @brief A hand on the arranger: each gesture is fed a millisecond after the frame before it, the rig's step, and the
///        frame is read as long after as the gesture waits.
class Hand {
public:
	explicit Hand(ar::AppSide& side) : side_(side) { (void)side_.frame(at_); }

	/// @brief Time passes with nothing pressed.
	void wait(uint32_t ms) {
		at_ += ms;
		(void)side_.frame(at_);
	}
	void down(uint8_t x, uint8_t y, uint32_t then_ms = 0) { feed(script::Step::pad(x, y, true), then_ms); }
	void up(uint8_t x, uint8_t y, uint32_t then_ms = 0) { feed(script::Step::pad(x, y, false), then_ms); }
	/// @brief A pad struck and let go at once.
	void tap(uint8_t x, uint8_t y) {
		down(x, y);
		up(x, y);
	}
	/// @brief A pad struck, held past a tap, and let go.
	void hold(uint8_t x, uint8_t y, uint32_t ms = kLongMs) {
		down(x, y, ms);
		up(x, y);
	}
	void press(ButtonId b, uint32_t then_ms = 0) { feed(script::Step::press(b, true), then_ms); }
	void release(ButtonId b, uint32_t then_ms = 0) { feed(script::Step::press(b, false), then_ms); }
	void tap(ButtonId b) {
		press(b);
		release(b);
	}
	void turn(EncoderRole role, int8_t detents, uint32_t then_ms = 0) {
		feed(script::Step::turn(role, detents), then_ms);
	}
	/// @brief The horizontal turn.
	void scroll(int8_t detents) { turn(EncoderRole::Horizontal, detents); }
	/// @brief The vertical turn.
	void rows(int8_t detents) { turn(EncoderRole::Vertical, detents); }
	/// @brief The horizontal turn with X held: the zoom.
	void zoom(int8_t detents) {
		press(ButtonId::XEnc);
		scroll(detents);
		release(ButtonId::XEnc);
	}
	/// @brief The horizontal turn with SHIFT held: time inserted or deleted at the screen's left edge.
	void shift_time(int8_t detents) {
		press(ButtonId::Shift);
		scroll(detents);
		release(ButtonId::Shift);
	}
	/// @brief BACK: one step undone.
	void undo() { tap(ButtonId::Back); }
	/// @brief SHIFT and BACK: one step redone.
	void redo() {
		press(ButtonId::Shift);
		tap(ButtonId::Back);
		release(ButtonId::Shift);
	}
	/// @brief The clock now, in the rig's milliseconds.
	[[nodiscard]] uint32_t now() const { return at_; }

private:
	void feed(const script::Step& step, uint32_t then_ms) {
		at_ += 1;
		side_.feed(step, at_);
		at_ += then_ms;
		(void)side_.frame(at_);
	}

	ar::AppSide& side_;
	uint32_t at_ = script::kFirstFrameMs;
};

} // namespace deluge::ui::test::arranger_behaviour
