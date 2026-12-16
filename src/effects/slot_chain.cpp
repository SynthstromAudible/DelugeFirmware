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

#include "effects/slot_chain.h"

#include "dsp/core/vectorize.h"

#include "effects/slot_state.h"
#include "plugin/clap/hosted.h"
#include "plugin/events.h"
#include "plugin/instrument.h"
#include "plugin/plugin.h"
#include "plugin/types/param.h"
#include "serialization/value.h"

#include <array>
#include <clap/ext/params.h>
#include <clap/host.h>
#include <clap/plugin.h>
#include <clap/process.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

namespace deluge::effects {

namespace {

/// The most param events a slot is handed on one block: its pending params and the owner's.
constexpr std::size_t kSlotEvents = 64;
/// The most params a kind's state hands a kept slot.
constexpr std::size_t kPendingParams = 32;
/// The crossfade's piece: the outgoing chain's copy of the input lives on the stack.
constexpr std::size_t kFadePiece = 128;

[[nodiscard]] plugin::Status status_of(clap_process_status status) {
	switch (status) {
	case CLAP_PROCESS_CONTINUE:
	case CLAP_PROCESS_CONTINUE_IF_NOT_QUIET:
		return plugin::Status::Continue;
	case CLAP_PROCESS_TAIL:
		return plugin::Status::Tail;
	default:
		return plugin::Status::Sleep;
	}
}

/// The more active of two statuses: Continue over Tail over Sleep.
[[nodiscard]] plugin::Status busier(plugin::Status a, plugin::Status b) {
	return static_cast<uint8_t>(a) < static_cast<uint8_t>(b) ? a : b;
}

} // namespace

/// One slot's instance.
struct SlotChain::Slot {
	explicit Slot(plugin::clap::Hosted&& hosted) : fx{std::move(hosted)} {}
	plugin::clap::Hosted fx;
	plugin::Status last = plugin::Status::Continue; ///< Its last block's status (audio tier).
};

/// What the audio tier writes: each position's pending params and one block's gathered events.
struct SlotChain::Scratch {
	std::array<plugin::EventList<kPendingParams>, kMaxSlots> pending;
	plugin::EventList<kSlotEvents> block;
};

namespace {

/// The params @p state gives @p kind, read from a scratch instance made for it (never activated), as ParamValue
/// events into @p out. False when the instance cannot be made or take the state.
bool params_of(KindFactory factory, const clap_host_t* host, std::string_view kind, const serialization::Value& state,
               plugin::EventList<kPendingParams>& out) {
	std::optional<plugin::clap::Hosted> scratch = plugin::clap::Hosted::adopt(factory(host, kind));
	if (!scratch || !scratch->decode(state, plugin::CodecContext{})) {
		return false;
	}
	const clap_plugin_t* p = scratch->plugin();
	const auto* params = static_cast<const clap_plugin_params_t*>(p->get_extension(p, CLAP_EXT_PARAMS));
	if (params == nullptr) {
		return true;
	}
	const uint32_t n = params->count(p);
	for (uint32_t i = 0; i < n; ++i) {
		clap_param_info_t info{};
		double value = 0.0;
		if (!params->get_info(p, i, &info) || !params->get_value(p, info.id, &value)) {
			continue;
		}
		std::ignore =
		    out.push({.offset = 0,
		              .body = plugin::ParamValue{.id = plugin::ParamId{info.id}, .value = static_cast<float>(value)}});
	}
	return true;
}

} // namespace

SlotChain::SlotChain() : scratch_{std::make_unique<Scratch>()} {
}

SlotChain::SlotChain(SlotChain&& other) noexcept
    : entries_{std::exchange(other.entries_, {})}, scratch_{std::move(other.scratch_)}, state_{std::move(other.state_)},
      changed_{other.changed_} {
}

SlotChain& SlotChain::operator=(SlotChain&& other) noexcept {
	if (this != &other) {
		release();
		entries_ = std::exchange(other.entries_, {});
		scratch_ = std::move(other.scratch_);
		state_ = std::move(other.state_);
		changed_ = other.changed_;
	}
	return *this;
}

SlotChain::~SlotChain() {
	release();
}

void SlotChain::release() {
	for (Entry& e : entries_) {
		if (e.owned) {
			delete e.slot; // NOLINT(cppcoreguidelines-owning-memory): build's new
		}
		e = {};
	}
}

std::optional<SlotChain> SlotChain::build(const ChainState& next, SlotChain* previous, KindFactory factory,
                                          const clap_host_t* host, plugin::Activate activate) {
	SlotChain chain;
	chain.state_ = next;
	chain.state_.count = static_cast<uint8_t>(std::min<std::size_t>(next.count, kMaxSlots));
	for (std::size_t pos = 0; pos < chain.state_.count; ++pos) {
		const SlotState& s = chain.state_.slots[pos];
		if (s.kind.empty()) {
			continue;
		}
		bool kept = false;
		if (previous != nullptr) {
			for (std::size_t j = 0; j < previous->state_.count; ++j) {
				Entry& given = previous->entries_[j];
				const SlotState& was = previous->state_.slots[j];
				if (given.slot == nullptr || !given.owned || was.id != s.id || was.kind != s.kind) {
					continue;
				}
				chain.entries_[pos] = {.slot = given.slot, .owned = true};
				given.owned = false;
				if (!(was.state == s.state)) {
					std::ignore = params_of(factory, host, s.kind, s.state, chain.scratch_->pending[pos]);
				}
				kept = true;
				break;
			}
		}
		if (kept) {
			continue;
		}
		std::optional<plugin::clap::Hosted> made = plugin::clap::Hosted::adopt(factory(host, s.kind));
		if (!made) {
			continue; // a kind this build does not know: an empty slot, its state kept
		}
		if (!made->decode(s.state, plugin::CodecContext{})
		    || !made->activate(static_cast<double>(activate.sample_rate), 1, activate.max_block)) {
			chain.unwind(previous);
			return std::nullopt;
		}
		chain.entries_[pos] = {.slot = new Slot{std::move(*made)}, .owned = true}; // NOLINT(*-owning-memory)
	}
	chain.changed_ = previous == nullptr || !(previous->state_ == chain.state_);
	return chain;
}

void SlotChain::unwind(SlotChain* previous) {
	if (previous == nullptr) {
		return;
	}
	for (Entry& mine : entries_) {
		for (Entry& theirs : previous->entries_) {
			if (mine.slot != nullptr && theirs.slot == mine.slot && !theirs.owned) {
				theirs.owned = true;
				mine.owned = false;
			}
		}
	}
}

bool SlotChain::holds(const Slot* slot) const {
	return std::ranges::any_of(entries_, [slot](const Entry& e) { return e.slot == slot; });
}

plugin::Status SlotChain::run(std::span<float> left, std::span<float> right, const plugin::Transport& transport,
                              std::span<const SlotEvents> events, const SlotChain* skip, std::size_t begin,
                              std::size_t end) {
	plugin::Status status = plugin::Status::Sleep;
	const auto frames = static_cast<uint32_t>(left.size());
	for (std::size_t pos = begin; pos < std::min<std::size_t>(end, state_.count); ++pos) {
		Slot* slot = entries_[pos].slot;
		if (slot == nullptr || (skip != nullptr && skip->holds(slot))) {
			continue;
		}
		plugin::EventList<kSlotEvents>& block = scratch_->block;
		block.clear();
		for (const plugin::Event& e : scratch_->pending[pos].events()) {
			std::ignore = block.push(e);
		}
		scratch_->pending[pos].clear();
		const SlotId id = state_.slots[pos].id;
		for (const SlotEvents& given : events) {
			if (given.slot != id) {
				continue;
			}
			for (const plugin::Event& e : given.events) {
				std::ignore = block.push(e);
			}
		}
		if (!slot->fx.processing()) {
			std::ignore = slot->fx.start(); // CLAP's start_processing is an audio-thread call
		}
		const auto zero = [](float s) { return s == 0.f; };
		if (slot->last == plugin::Status::Sleep && std::ranges::all_of(left, zero)
		    && std::ranges::all_of(right, zero)) {
			// Asleep and fed silence: it would give silence; its params still land, in a block of 0 frames
			if (!block.events().empty()) {
				std::ignore = slot->fx.process_in_place(0, block.events(), {}, {}, transport);
			}
			continue;
		}
		slot->last = status_of(slot->fx.process_in_place(frames, block.events(), left, right, transport));
		status = busier(status, slot->last);
	}
	return status;
}

plugin::Status SlotChain::process(std::span<float> left, std::span<float> right, const plugin::Transport& transport,
                                  std::span<const SlotEvents> events) {
	return run(left, right, transport, events, nullptr);
}

plugin::clap::Hosted* SlotChain::slot(SlotId id) {
	for (std::size_t pos = 0; pos < state_.count; ++pos) {
		if (state_.slots[pos].id == id && entries_[pos].slot != nullptr) {
			return &entries_[pos].slot->fx;
		}
	}
	return nullptr;
}

uint32_t SlotChain::cost_per_sample() const {
	uint32_t cost = 0;
	for (std::size_t pos = 0; pos < state_.count; ++pos) {
		if (entries_[pos].slot != nullptr) {
			cost += entries_[pos].slot->fx.cost_per_sample();
		}
	}
	return cost;
}

plugin::Status crossfade(SlotChain* from, SlotChain* to, std::span<float> left, std::span<float> right,
                         const plugin::Transport& transport, std::span<const SlotEvents> events) {
	// The head both chains hold, slot for slot: it runs once and feeds both
	std::size_t shared = 0;
	if (from != nullptr && to != nullptr) {
		const std::size_t limit = std::min<std::size_t>(from->state_.count, to->state_.count);
		while (shared < limit && from->entries_[shared].slot == to->entries_[shared].slot) {
			++shared;
		}
	}
	const std::size_t n = left.size();
	std::array<float, kFadePiece> old_left{};
	std::array<float, kFadePiece> old_right{};
	plugin::Status status = plugin::Status::Sleep;
	for (std::size_t start = 0; start < n; start += kFadePiece) {
		const std::size_t m = std::min(kFadePiece, n - start);
		const std::span<float> l = left.subspan(start, m);
		const std::span<float> r = right.subspan(start, m);
		// The new chain's events land on its first piece
		const std::span<const SlotEvents> piece_events = start == 0 ? events : std::span<const SlotEvents>{};
		if (shared > 0) {
			status = to->run(l, r, transport, piece_events, nullptr, 0, shared);
		}
		std::ranges::copy(l, old_left.begin());
		std::ranges::copy(r, old_right.begin());
		if (from != nullptr) {
			std::ignore = from->run({old_left.data(), m}, {old_right.data(), m}, transport, {}, to, shared);
		}
		if (to != nullptr) {
			status = busier(status, to->run(l, r, transport, piece_events, nullptr, shared));
		}
		// Equal gain: the outputs are correlated; the new chain alone at the block's last sample. The ramp multiplies
		// by 1/n (NEON has no divide).
		const float inv_n = 1.f / static_cast<float>(n);
		DELUGE_VECTORIZE_FLOAT_LOOP
		for (std::size_t i = 0; i < m; ++i) {
			const float t = static_cast<float>(start + i + 1) * inv_n;
			l[i] = (l[i] * t) + (old_left[i] * (1.f - t));
			r[i] = (r[i] * t) + (old_right[i] * (1.f - t));
		}
	}
	return status;
}

} // namespace deluge::effects
