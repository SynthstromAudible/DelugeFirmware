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

#include "processing/players/published_source.h"
#include "project/lane_play.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace deluge::players {
namespace lane_play = project::lane_play;

/// @brief What a host build writes into a bound set's manager cursors: no played value a scene could take for it.
inline constexpr int32_t kPoison = 0x5EED5EED;

/// @brief Where and how a player is played: the timeline position and direction, the lane facts aside.
struct Position {
	int32_t pos{};
	int32_t length{2147483647};
	bool reversed{};
	bool pingponged{};
	bool may_interpolate{true};
};

/// @brief Which of an instance's sets a slot is in, for whoever reacts to its changes.
enum class SetKind : uint8_t { UNPATCHED, PATCHED, CABLES, ARP, EXPRESSION, CCS };

/// @brief Told when a slot's played value changes (not at a bind, whose switch work covers it).
class ChangeSink {
public:
	virtual void changed(SetKind kind, int32_t key, int32_t old_value, int32_t new_value) = 0;

protected:
	~ChangeSink() = default;
};

/// @brief One played slot: a lane's key, its cursor, and what the set last saw of the lane.
struct PlayedSlot {
	int32_t key{};
	lane_play::PlayState state{};
	const project::ParamNode* lane_data{}; ///< the lane's nodes when last looked at (compared, never read)
	int32_t lane_size{};
	int32_t base{};             ///< the published base when last looked at
	bool float_interpolation{}; ///< the lane interpolates in float
	bool stale{}; ///< derived by a bind and not yet stepped at a node (or taken); all-zero, so a set clears by memset
#ifdef DELUGE_HOST
	mutable int32_t unpoisoned{}; ///< host: the manager cursor's value the poison last covered (restored at unbind)
	mutable bool poisoned{};
#endif
};

/// @brief Each slot's key and cursor, kept across a rebind.
template <std::size_t N>
struct Cursors {
	std::array<int32_t, N> keys{};
	std::array<lane_play::PlayState, N> states{};
	int32_t count{};
};

/// @brief One set's played values: a slot per param in the engine's layout, each slot's play state stepped over the
///        lane its key names in the bound source. The slots are its owner's (PlayedSet): nothing is allocated.
class PlayedSetCore {
public:
	PlayedSetCore(const PlayedSetCore&) = delete;
	PlayedSetCore& operator=(const PlayedSetCore&) = delete;

	/// @brief Bind to @p source with a slot per key in @p keys, and derive every slot at @p at: an automated lane seeks
	///        there, any other lane takes its base. Overrides and latches are cleared.
	/// @param float_slots Whether each slot interpolates in float (indexed like @p keys; empty for none).
	void bind(const PublishedSource& source, std::span<const int32_t> keys, const Position& at,
	          std::span<const bool> float_slots = {});
	/// @brief Bind to nothing: the slots keep their values and are no longer stepped.
	void unbind() {
#ifdef DELUGE_HOST
		restore_cursors(); // a set no player plays again holds what a device's cursor would (never the sentinel)
#endif
		source_ = {};
		count_ = 0;
		automated_ = 0;
	}
	[[nodiscard]] bool bound() const { return source_.bound(); }
	[[nodiscard]] const PublishedSource& source() const { return source_; }
	[[nodiscard]] int32_t count() const { return count_; }
	/// @brief Whether it has followed every publish of its source (nothing published since it last looked).
	[[nodiscard]] bool current() const { return !source_.bound() || source_.generation() == generation_; }
	[[nodiscard]] int32_t key(int32_t slot) const { return slots_[slot].key; }

	/// @brief Follow what the source plays now, if it changed since the last look: a lane whose nodes changed (newly
	///        automated, recorded, edited, republished) keeps its cursor, which meets the new nodes at the next one it
	///        reaches, as a manager's does (an edit that moves the cursor at once says so by command); one that lost
	///        its nodes plays its base, and any other lane takes a new base.
	void follow(const Position& at);

	/// @brief [interaction] As follow(), the bases alone: a slot with no nodes takes a new published base, and the
	/// lanes
	///        and the publish itself are left for the render's follow (off the render a lane reads the model's).
	void follow_bases();
	[[nodiscard]] int32_t value(int32_t slot) const { return slots_[slot].state.value; }
	[[nodiscard]] bool automated(int32_t slot) const { return slots_[slot].lane_size != 0; }
	/// @brief Slot @p slot's cursor, to change: it may move now, so the ticks look at it.
	[[nodiscard]] lane_play::PlayState& state(int32_t slot) {
		mark_moving(slot);
		return slots_[slot].state;
	}
	[[nodiscard]] const lane_play::PlayState& state(int32_t slot) const { return slots_[slot].state; }
	[[nodiscard]] bool float_interpolation(int32_t slot) const { return slots_[slot].float_interpolation; }
	/// @brief Whether slot @p slot's cursor has been stepped at a node (or taken) since a bind derived it: a seek after
	///        a switch and a manager's grab differ until then.
	[[nodiscard]] bool synced(int32_t slot) const { return !slots_[slot].stale; }
	void set_synced(int32_t slot) { slots_[slot].stale = false; }
	/// @brief Copy each slot's key and cursor into @p keys and @p states (at least count() long).
	void copy_cursors(std::span<int32_t> keys, std::span<lane_play::PlayState> states) const;
	/// @brief Take each slot's cursor from the kept slot of the same key, where there is one.
	/// @return How many slots took another value than they held.
	int32_t keep_from(std::span<const int32_t> keys, std::span<const lane_play::PlayState> states);
	/// @brief The slot lane @p key plays in, or -1.
	[[nodiscard]] int32_t slot_of(int32_t key) const;
	/// @brief Tell @p sink of each change to a slot's value, as a set of kind @p kind.
	void listen(ChangeSink* sink, SetKind kind) {
		sink_ = sink;
		kind_ = kind;
	}
	/// @brief Slot @p slot played @p before: tell the sink if its value is now another.
	void report(int32_t slot, int32_t before) const {
		if (sink_ != nullptr && slots_[slot].state.value != before) {
			sink_->changed(kind_, slots_[slot].key, before, slots_[slot].state.value);
		}
	}
	/// @brief [render] Recount which slots' lanes have nodes where the lanes come from the model, which a recording
	///        changes with no publish to follow.
	void recount_automation();
	/// @brief Whether any slot's lane is automated (has nodes), as the manager's summary says its set is.
	[[nodiscard]] bool any_automated() const { return automated_ != 0; }
	/// @brief Whether any of the first 32 slots is interpolating: the manager's check before it ticks by ticks.
	[[nodiscard]] bool interpolating_low() const;
	/// @brief Mirror a manager's interpolating flag (as its summary kept it: set at a step's end, read before the
	///        next step's tick by ticks) instead of reading the slots: @p now is the flag as it stands.
	void mirror_interpolating(bool now) { interpolating_flag_ = now ? 1 : 0; }
	/// @brief A step of the set ended: a mirrored flag takes what its slots now hold, as the manager's summary did.
	void note_stepped() {
		if (interpolating_flag_ >= 0) {
			interpolating_flag_ = -1;
			interpolating_flag_ = interpolating_low() ? 1 : 0;
		}
	}
	/// @brief [render] Count @p ticks off the countdown to the set's next event, as a manager's set does.
	/// @return Whether it ran out: the set steps now, and its steps bring the countdown in (bring_in).
	bool due(int32_t ticks) {
		ticks_til_next_ -= ticks;
		if (ticks_til_next_ > 0) {
			return false;
		}
		ticks_til_next_ = lane_play::kNoNextNode;
		return true;
	}
	/// @brief A lane stepped has its next event in @p ticks.
	void bring_in(int32_t ticks) { ticks_til_next_ = std::min(ticks_til_next_, ticks); }
	[[nodiscard]] int32_t ticks_til_next() const { return ticks_til_next_; }
	/// @brief The set steps at its next advance (its manager's countdown was cut short).
	void schedule_now() { ticks_til_next_ = 0; }
#ifdef DELUGE_HOST
	/// @brief Host test instrumentation: the manager's cursor of each slot whose base is held apart from it takes
	///        kPoison, so an interaction reader left reading a bound set's manager reads that, not a played value.
	void poison_cursors() const;
	/// @brief Host test instrumentation: put back what the poison covered in each manager cursor (an unbind).
	void restore_cursors() const;
#endif
	/// @brief Each slot carries on from its manager cursor as it stands (on host, what the poison covered where the
	///        cursor holds the sentinel).
	void adopt_cursors();
	/// @brief Each manager cursor takes its slot's state, the reverse of adopt_cursors(): a set released by a player
	///        whose switch work reads its manager (a MIDI clip's CCs: a later seek sends what differs from it) leaves
	///        it where it played, as next's manager, which stepped it, did.
	void return_cursors() const;
	/// @brief Turn each interpolating cursor round (a ping-pong), as a manager's set turns its interpolating params.
	void reverse_interpolations();
	/// @brief Move each interpolating cursor on by @p samples (or @p ticks), looking only at slots that may be moving.
	void tick_samples(int32_t samples, int32_t time_per_tick_inverse);
	void tick_ticks(int32_t ticks);

protected:
	PlayedSetCore(std::span<PlayedSlot> slots, std::span<uint32_t> moving) : slots_(slots), moving_(moving) {}
	~PlayedSetCore() = default;

private:
	void derive(PlayedSlot& slot, const Position& at);
	void mark_moving(int32_t slot) { moving_[static_cast<std::size_t>(slot) >> 5] |= 1u << (slot & 31); }
	template <class Tick>
	void tick_moving(Tick tick);

	std::span<PlayedSlot> slots_;
	std::span<uint32_t> moving_; ///< a bit per slot whose cursor may be interpolating
	ChangeSink* sink_{};
	SetKind kind_{SetKind::UNPATCHED};
	PublishedSource source_;
	int8_t interpolating_flag_{-1}; ///< a mirrored manager flag (-1: read the slots)
	uint32_t generation_{};
	int32_t count_{};
	int32_t automated_{};      ///< slots whose lane has nodes
	int32_t ticks_til_next_{}; ///< the countdown to the set's next event, as its manager's set kept it
};

/// @brief A PlayedSetCore with room for @p N slots.
template <std::size_t N>
class PlayedSet final : public PlayedSetCore {
public:
	PlayedSet() : PlayedSetCore(storage_, moving_) {}
	[[nodiscard]] Cursors<N> cursors() const {
		Cursors<N> kept;
		kept.count = count();
		copy_cursors(kept.keys, kept.states);
		return kept;
	}
	int32_t keep_from(const Cursors<N>& kept) {
		return PlayedSetCore::keep_from(std::span{kept.keys}.first(static_cast<std::size_t>(kept.count)),
		                                std::span{kept.states}.first(static_cast<std::size_t>(kept.count)));
	}

private:
	std::array<PlayedSlot, N> storage_{};
	std::array<uint32_t, (N + 31) / 32> moving_{};
};

/// @brief The kernel's context at @p at, for a lane that interpolates in float or not.
lane_play::Context play_context(const Position& at, bool float_interpolation);

} // namespace deluge::players
