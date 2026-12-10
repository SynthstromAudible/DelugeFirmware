#pragma once

#include "project/owner_key.h"

#include <atomic>
#include <cstdint>
#include <optional>

namespace deluge {

/// @brief An owner key the interaction tier sets and the render reads lock-free: a sequence count around the key's
///        words. The render never waits: a read that overlaps a store (the render interrupted the interaction tier
///        mid-store) finds no key, as a change of focus is redrawn anyway.
class OwnerKeyCell {
public:
	/// @brief [interaction] Hold @p key (none: hold nothing).
	void store(const std::optional<project::OwnerKey>& key) {
		const uint32_t seq = seq_.load(std::memory_order_relaxed);
		seq_.store(seq + 1, std::memory_order_relaxed); // odd: a store is under way
		std::atomic_thread_fence(std::memory_order_release);
		held_.store(key.has_value(), std::memory_order_relaxed);
		if (key) {
			kind_.store(static_cast<uint8_t>(key->owner.kind), std::memory_order_relaxed);
			id_.store(key->owner.id, std::memory_order_relaxed);
			row_.store(key->owner.row, std::memory_order_relaxed);
			has_clip_.store(key->clip_id.has_value(), std::memory_order_relaxed);
			clip_.store(key->clip_id.value_or(0), std::memory_order_relaxed);
		}
		seq_.store(seq + 2, std::memory_order_release);
	}

	/// @brief [render] or [interaction] The key held; none when it holds none, or when a store was under way.
	[[nodiscard]] std::optional<project::OwnerKey> load() const {
		const uint32_t before = seq_.load(std::memory_order_acquire);
		if ((before & 1) != 0) {
			return std::nullopt;
		}
		const bool held = held_.load(std::memory_order_relaxed);
		const project::OwnerKey key{
		    .owner = {.kind = static_cast<project::OwnerId::Kind>(kind_.load(std::memory_order_relaxed)),
		              .id = id_.load(std::memory_order_relaxed),
		              .row = row_.load(std::memory_order_relaxed)},
		    .clip_id = has_clip_.load(std::memory_order_relaxed)
		                   ? std::optional<uint32_t>{clip_.load(std::memory_order_relaxed)}
		                   : std::nullopt};
		std::atomic_thread_fence(std::memory_order_acquire);
		if (!held || seq_.load(std::memory_order_relaxed) != before) {
			return std::nullopt;
		}
		return key;
	}

private:
	std::atomic<uint32_t> seq_{0};
	std::atomic<bool> held_{false};
	std::atomic<uint8_t> kind_{0};
	std::atomic<uint32_t> id_{0};
	std::atomic<int32_t> row_{0};
	std::atomic<bool> has_clip_{false};
	std::atomic<uint32_t> clip_{0};
};

} // namespace deluge
