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

/// @file
/// @brief audio::pool::OwnedPool: a voice pool with its storage inside it, for specs and bench cases that hold a pool
/// of a fixed polyphony. An instrument allocates its pools' storage instead, sized by its polyphony.
export module deluge.instruments.modern.audio.pool:owned_pool;

import std.compat;
import :bank_shapes;
import :stage;
import :voice_pool;

export namespace deluge::instruments::modern::audio::pool {} // namespace deluge::instruments::modern::audio::pool

namespace deluge::instruments::modern::audio::pool::detail {
/// The storage an OwnedPool's pool lives in, a base so it is made before the pool.
template <std::size_t kBytes, std::size_t kAlign>
struct PoolStorage {
	alignas(kAlign) std::array<std::byte, kBytes> pool_storage{};
};
} // namespace deluge::instruments::modern::audio::pool::detail

export namespace deluge::instruments::modern::audio::pool {

/// @brief A VoicePool of kPolyphony over its own storage.
template <class Chain, std::size_t kPolyphony, std::size_t kMaxBlock = 128,
          template <class> class PartStateT = NoPartState, LookAhead kLook = LookAhead::ByChain>
class OwnedPool : private detail::PoolStorage<VoicePool<Chain, kMaxBlock, PartStateT, kLook>::storage_bytes(kPolyphony),
                                              VoicePool<Chain, kMaxBlock, PartStateT, kLook>::kStorageAlign>,
                  public VoicePool<Chain, kMaxBlock, PartStateT, kLook> {
	using Pool = VoicePool<Chain, kMaxBlock, PartStateT, kLook>;
	using Storage = detail::PoolStorage<Pool::storage_bytes(kPolyphony), Pool::kStorageAlign>;

public:
	/// @brief An empty pool; @p costs are its chain's cycles per sample per bank width.
	explicit OwnedPool(CostTable costs = {}) : Pool{std::span<std::byte>{Storage::pool_storage}, kPolyphony, costs} {}
};

} // namespace deluge::instruments::modern::audio::pool
