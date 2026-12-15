#pragma once

#include "project/owner_key.h"

#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace deluge::project {

/// @brief One owner key, written by the interaction tier and read by the render without a lock.
///
/// The key is kept as four words behind a sequence count, odd while a write is under way. A read that overlaps a
/// write returns no key rather than waiting: the render must not block, and a change of focus is redrawn anyway.
class OwnerKeyCell {
public:
	/// @brief [interaction] Hold @p key, or nothing.
	void store(const std::optional<OwnerKey>& key) {
		const Words words = pack(key);
		const uint32_t seq = seq_.load(std::memory_order_relaxed);
		seq_.store(seq + 1, std::memory_order_relaxed);
		std::atomic_thread_fence(std::memory_order_release);
		for (std::size_t i = 0; i < words.size(); ++i) {
			words_[i].store(words[i], std::memory_order_relaxed);
		}
		seq_.store(seq + 2, std::memory_order_release);
	}

	/// @brief [render] or [interaction] The key held.
	/// @return None when the cell holds none, or when a write overlapped the read.
	[[nodiscard]] std::optional<OwnerKey> load() const {
		const uint32_t seq = seq_.load(std::memory_order_acquire);
		if ((seq & 1U) != 0) {
			return std::nullopt;
		}
		Words words{};
		for (std::size_t i = 0; i < words.size(); ++i) {
			words[i] = words_[i].load(std::memory_order_relaxed);
		}
		std::atomic_thread_fence(std::memory_order_acquire);
		if (seq_.load(std::memory_order_relaxed) != seq) {
			return std::nullopt;
		}
		return unpack(words);
	}

private:
	/// @brief The key's words: flags and kind, the owner's id, its row, the clip id.
	using Words = std::array<uint32_t, 4>;
	static constexpr uint32_t kHeld = 1U << 0;
	static constexpr uint32_t kHasClip = 1U << 1;
	static constexpr uint32_t kKindShift = 8;

	static constexpr Words pack(const std::optional<OwnerKey>& key) {
		if (!key.has_value()) {
			return {};
		}
		const uint32_t flags =
		    kHeld | (key->clip_id.has_value() ? kHasClip : 0U) | (static_cast<uint32_t>(key->owner.kind) << kKindShift);
		return {flags, key->owner.id, std::bit_cast<uint32_t>(key->owner.row), key->clip_id.value_or(0)};
	}

	static constexpr std::optional<OwnerKey> unpack(const Words& words) {
		if ((words[0] & kHeld) == 0) {
			return std::nullopt;
		}
		return OwnerKey{
		    .owner = {.kind = static_cast<OwnerId::Kind>(words[0] >> kKindShift),
		              .id = words[1],
		              .row = std::bit_cast<int32_t>(words[2])},
		    .clip_id = (words[0] & kHasClip) != 0 ? std::optional<uint32_t>{words[3]} : std::nullopt,
		};
	}

	std::atomic<uint32_t> seq_{0};
	std::array<std::atomic<uint32_t>, 4> words_{};
};

} // namespace deluge::project
