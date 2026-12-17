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

#include "project/model_memory.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <utility>
#include <vector>

namespace deluge::project {

/// @brief An ordered map whose memory comes from the host's model hooks.
template <class Key, class T, class Compare = std::less<Key>>
using model_map = std::map<Key, T, Compare, ModelAllocator<std::pair<const Key, T>>>;

namespace detail {
/// @brief A stamp no StampedMap has taken: every map's stamps come from one sequence, so no two changes share one.
inline uint32_t next_map_stamp() noexcept {
	static std::atomic<uint32_t> last{0};
	return last.fetch_add(1, std::memory_order_relaxed) + 1;
}
} // namespace detail

/// @brief A model_map with a stamp that every change to which entries it holds renews: an insert, an erase, an extract,
///        a clear, a subscript (which may insert) and an assignment. A reader that kept a pointer to an entry looks it
///        up again only when the stamp has moved; a find, a walk or a write to a value keeps it. A copy takes a stamp
///        of its own. The map is held privately: only the members here change it, so no change bypasses the stamp.
template <class Key, class T, class Compare = std::less<Key>>
class StampedMap : private model_map<Key, T, Compare> {
	using base = model_map<Key, T, Compare>;

public:
	using typename base::const_iterator;
	using typename base::iterator;
	using typename base::key_type;
	using typename base::mapped_type;
	using typename base::node_type;
	using typename base::size_type;
	using typename base::value_type;

	using base::at;
	using base::begin;
	using base::cbegin;
	using base::cend;
	using base::contains;
	using base::count;
	using base::empty;
	using base::end;
	using base::equal_range;
	using base::find;
	using base::lower_bound;
	using base::size;
	using base::upper_bound;

	StampedMap() = default;
	StampedMap(const StampedMap& other) : base(other) {}
	StampedMap(StampedMap&& other) noexcept : base(std::move(other)) { other.renew(); }
	StampedMap& operator=(const StampedMap& other) {
		base::operator=(other);
		renew();
		return *this;
	}
	StampedMap& operator=(StampedMap&& other) noexcept {
		base::operator=(std::move(other));
		renew();
		other.renew();
		return *this;
	}
	~StampedMap() = default;

	friend bool operator==(const StampedMap& a, const StampedMap& b) {
		return static_cast<const base&>(a) == static_cast<const base&>(b);
	}

	/// @brief The stamp of the map's last change to which entries it holds.
	[[nodiscard]] uint32_t stamp() const { return stamp_; }

	template <class... Args>
	decltype(auto) operator[](Args&&... args) {
		renew();
		return base::operator[](std::forward<Args>(args)...);
	}
	template <class... Args>
	decltype(auto) emplace(Args&&... args) {
		renew();
		return base::emplace(std::forward<Args>(args)...);
	}
	template <class... Args>
	decltype(auto) try_emplace(Args&&... args) {
		renew();
		return base::try_emplace(std::forward<Args>(args)...);
	}
	template <class... Args>
	decltype(auto) insert(Args&&... args) {
		renew();
		return base::insert(std::forward<Args>(args)...);
	}
	template <class... Args>
	decltype(auto) insert_or_assign(Args&&... args) {
		renew();
		return base::insert_or_assign(std::forward<Args>(args)...);
	}
	template <class... Args>
	decltype(auto) erase(Args&&... args) {
		renew();
		return base::erase(std::forward<Args>(args)...);
	}
	template <class... Args>
	decltype(auto) extract(Args&&... args) {
		renew();
		return base::extract(std::forward<Args>(args)...);
	}
	void clear() noexcept {
		renew();
		base::clear();
	}
	void swap(StampedMap& other) noexcept {
		base::swap(other);
		renew();
		other.renew();
	}

private:
	void renew() noexcept { stamp_ = detail::next_map_stamp(); }

	uint32_t stamp_{detail::next_map_stamp()};
};

/// @brief A vector whose memory comes from the host's model hooks.
template <class T>
using model_vector = std::vector<T, ModelAllocator<T>>;

/// @brief Why a fallible model-container operation failed.
enum class AllocError : uint8_t {
	OUT_OF_MEMORY, ///< the host could not supply the memory (or an element's construction failed)
};

} // namespace deluge::project
