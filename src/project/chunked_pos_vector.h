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
/// @brief ChunkedPosVector: a sorted sequence held in small shared chunks, so a write copies one chunk, not all.

#include "project/containers.h"
#include "project/edit_guard.h"
#include "project/lane_write_scope.h"
#include "project/model_memory.h"
#include "project/shared.h"
import std.compat;
import deluge.base.contract;

using namespace deluge::site::literals;

namespace deluge::project {

/// @brief A sequence sorted by `key_member` (by default the data member `T::pos`), held as runs of consecutive
/// elements in chunks of at most kMaxChunk, each a Shared payload, under a spine of the chunks and their running ends.
///
/// It offers the index-based interface OrderedPosVector does, so a caller reads and writes the elements by index
/// whatever chunk they sit in. An insert or erase of one element touches one chunk; a full chunk splits in half, and a
/// chunk left under a quarter full joins a neighbour with room. A reposition, a shift and a shrink move elements in
/// place and need no room; repeats, a growing resize and a many-element insert build the sequence afresh.
///
/// No chunk is ever empty: an erase that empties one takes it out of the spine. Walks over the spine rely on it.
///
/// It remembers the chunk its last search or index landed in, so a walk in order finds each next element there
/// without searching the spine. Every reader checks the remembered chunk before using it.
///
/// A copy is deep: each chunk is copied. share() makes a copy that holds the same chunks, and a write to an element
/// of a chunk another holder shares copies that chunk first, so neither holder sees the other's writes.
///
/// Every structural edit (insert, erase, reorder, a chunk replaced) runs under one EditGuard from its first read of
/// the sequence to its last write, its allocations included, as OrderedPosVector's do: the render walks these
/// sequences in place and may insert into one (a recording) at any instruction outside a guard. Only memory let go
/// of is released after the guard.
template <typename T, auto key_member = &T::pos>
requires std::is_member_object_pointer_v<decltype(key_member)> && std::is_copy_constructible_v<T>
class ChunkedPosVector {
	static consteval ModelEdit edit_kind() {
		if constexpr (requires { T::kTopologyElement; }) {
			return ModelEdit::Topology;
		}
		else if constexpr (requires { T::kLaneNode; }) {
			return ModelEdit::LaneNodes;
		}
		else {
			return ModelEdit::Nodes;
		}
	}
	static constexpr ModelEdit kEdit = edit_kind();
	static constexpr ModelEdit kAtIndex = requires { T::kIndexedEditsAreCompound; } ? ModelEdit::NodesAtIndex : kEdit;

	using Chunk = model_vector<T>;

	/// One chunk and the count of elements up to and including it.
	struct Entry {
		Shared<Chunk> chunk;
		int32_t end{0};
	};

	template <bool kConst>
	class Iter {
		using Owner = std::conditional_t<kConst, const ChunkedPosVector, ChunkedPosVector>;

	public:
		using iterator_category = std::random_access_iterator_tag;
		using iterator_concept = std::random_access_iterator_tag;
		using value_type = T;
		using difference_type = std::ptrdiff_t;
		using reference = std::conditional_t<kConst, const T&, T&>;
		using pointer = std::conditional_t<kConst, const T*, T*>;

		Iter() = default;
		Iter(Owner* owner, difference_type index) : owner_{owner}, index_{index} {}

		reference operator*() const { return (*owner_)[static_cast<std::size_t>(index_)]; }
		pointer operator->() const { return &**this; }
		reference operator[](difference_type n) const { return (*owner_)[static_cast<std::size_t>(index_ + n)]; }
		Iter& operator++() {
			++index_;
			return *this;
		}
		Iter operator++(int) {
			Iter old = *this;
			++index_;
			return old;
		}
		Iter& operator--() {
			--index_;
			return *this;
		}
		Iter operator--(int) {
			Iter old = *this;
			--index_;
			return old;
		}
		Iter& operator+=(difference_type n) {
			index_ += n;
			return *this;
		}
		Iter& operator-=(difference_type n) {
			index_ -= n;
			return *this;
		}
		friend Iter operator+(Iter it, difference_type n) { return it += n; }
		friend Iter operator+(difference_type n, Iter it) { return it += n; }
		friend Iter operator-(Iter it, difference_type n) { return it -= n; }
		friend difference_type operator-(const Iter& a, const Iter& b) { return a.index_ - b.index_; }
		friend bool operator==(const Iter& a, const Iter& b) { return a.index_ == b.index_; }
		friend auto operator<=>(const Iter& a, const Iter& b) { return a.index_ <=> b.index_; }

		/// @return The index this iterator stands at.
		[[nodiscard]] difference_type index() const { return index_; }

	private:
		Owner* owner_{nullptr};
		difference_type index_{0};
	};

public:
	/// The most elements a chunk holds. A build afresh fills chunks to three quarters of it, leaving room to insert.
	static constexpr int32_t kMaxChunk = 64;
	static constexpr int32_t kFillChunk = kMaxChunk * 3 / 4;
	static constexpr int32_t kMinChunk = kMaxChunk / 4;

	using iterator = Iter<false>;
	using const_iterator = Iter<true>;

	ChunkedPosVector() = default;
	~ChunkedPosVector() = default;
	ChunkedPosVector(ChunkedPosVector&& other) noexcept : spine_{std::move(other.spine_)} {}
	/// @brief A structural edit when this is a sequence the render walks.
	ChunkedPosVector& operator=(ChunkedPosVector&& other) noexcept {
		if (this == &other) {
			return *this;
		}
		model_vector<Entry> old;
		{
			const EditGuard guard{kEdit};
			old.swap(spine_);
			spine_ = std::move(other.spine_);
		}
		return *this;
	}
	/// @brief Equal when they hold equal elements in the same order, however chunked. Chunks both hold are not read.
	friend bool operator==(const ChunkedPosVector& a, const ChunkedPosVector& b)
	requires std::equality_comparable<T>
	{
		if (a.size() != b.size()) {
			return false;
		}
		bool same = true;
		a.for_each_change(b, [&](int32_t /*key*/, const T* /*was*/, const T* /*now*/) { same = false; });
		return same;
	}

	/// @brief A deep copy: each chunk copied. May throw the host's out-of-memory exception.
	ChunkedPosVector(const ChunkedPosVector& other) : spine_{deep_copy(other.spine_)} {}
	/// @brief The copy is made outside the section, the old chunks let go outside it: only the handover is masked.
	ChunkedPosVector& operator=(const ChunkedPosVector& other) {
		if (this != &other) {
			model_vector<Entry> copy = deep_copy(other.spine_);
			{
				const EditGuard guard{kEdit};
				spine_.swap(copy);
			}
		}
		return *this;
	}

	/// @return A copy holding the same chunks as this one; a write to either copies the chunk it writes first.
	[[nodiscard]] ChunkedPosVector share() const {
		ChunkedPosVector shared;
		shared.spine_ = spine_;
		return shared;
	}

	/// @return Whether @p other holds the very chunk this one holds at chunk @p c (for checking sharing).
	[[nodiscard]] bool shares_chunk_with(const ChunkedPosVector& other, std::size_t c) const {
		return c < spine_.size() && c < other.spine_.size() && spine_[c].chunk == other.spine_[c].chunk;
	}

	/// @return A copy sharing every chunk but the first and the last, which it holds copies of: a holder that writes
	///         only at its ends (the render recording into a row) then never writes a chunk this copy shares. May throw
	///         the host's out-of-memory exception.
	[[nodiscard]] ChunkedPosVector share_with_own_ends() const {
		ChunkedPosVector held;
		held.spine_ = spine_;
		if (!held.spine_.empty()) {
			held.spine_.front().chunk = Shared<Chunk>::make(*spine_.front().chunk);
			if (held.spine_.size() > 1) {
				held.spine_.back().chunk = Shared<Chunk>::make(*spine_.back().chunk);
			}
		}
		return held;
	}

	/// @return The bytes this holds beyond itself, for a record's byte count (parts.h): memory_bytes().
	[[nodiscard]] std::size_t heap_bytes() const noexcept { return memory_bytes(); }

	/// @brief What an undo leaves a sequence as, element by element (parts.h's restore3 and put_back3 reach it by
	///        argument-dependent lookup). The changes are the keys where @p before and @p after differ: an element
	///        added, removed, or changed in any field. Each takes @p before's element (or none) where @p current holds
	///        @p after's or @p before's there, and clashes otherwise; every other element is @p current's. A chunk the
	///        two versions hold in common is not read.
	/// @param result Set to @p current with every change that does not clash taken back; it shares the chunks no
	///               change writes with @p current.
	/// @return False where a change clashed. May throw the host's out-of-memory exception.
	friend bool restore_part(const ChunkedPosVector& before, const ChunkedPosVector& after,
	                         const ChunkedPosVector& current, ChunkedPosVector& result) {
		result = current.share();
		bool whole = true;
		const auto same = [](const T* a, const T* b) { return a == nullptr ? b == nullptr : b != nullptr && *a == *b; };
		before.for_each_change(after, [&](int32_t key, const T* was, const T* now) {
			const ChunkedPosVector& read = result;
			const int32_t at = read.first_at_or_after(key);
			const bool found = static_cast<std::size_t>(at) < read.size()
			                   && std::invoke(key_member, read[static_cast<std::size_t>(at)]) == key;
			const T* held = found ? &read[static_cast<std::size_t>(at)] : nullptr;
			if (same(held, was)) {
				return;
			}
			if (!same(held, now)) {
				whole = false;
				return;
			}
			if (was == nullptr) {
				result.erase(result.begin() + at);
				return;
			}
			if (!found && !result.insert_keyed(at, key)) {
				model_out_of_memory();
			}
			result[static_cast<std::size_t>(at)] = *was;
		});
		return whole;
	}

	/// @return The bytes @p before holds that @p after does not share: its spine, and each chunk @p after does not hold
	///         by the same pointer (parts.h's changed_bytes reaches it by argument-dependent lookup).
	friend std::size_t part_changed_bytes(const ChunkedPosVector& before, const ChunkedPosVector& after) {
		std::size_t bytes = before.spine_.capacity() * sizeof(Entry);
		// One walk: both spines are in key order, and a chunk they share holds the same last key in each
		std::size_t at = 0;
		for (const Entry& entry : before.spine_) {
			const int32_t last = std::invoke(key_member, entry.chunk->back());
			while (at < after.spine_.size() && std::invoke(key_member, after.spine_[at].chunk->back()) < last) {
				at++;
			}
			const bool shared = at < after.spine_.size() && after.spine_[at].chunk == entry.chunk;
			if (!shared) {
				bytes += kChunkHeaderBytes + entry.chunk->capacity() * sizeof(T);
			}
		}
		return bytes;
	}

	/// @return How many chunks hold the elements.
	[[nodiscard]] std::size_t chunk_count() const { return spine_.size(); }

	// Size and access

	[[nodiscard]] std::size_t size() const { return spine_.empty() ? 0 : static_cast<std::size_t>(spine_.back().end); }
	[[nodiscard]] bool empty() const { return spine_.empty(); }
	/// @return The chunks' room for elements. An insert into a full chunk allocates however much room the others have.
	[[nodiscard]] std::size_t capacity() const {
		std::size_t total = 0;
		for (const Entry& entry : spine_) {
			total += entry.chunk->capacity();
		}
		return total;
	}
	/// @return The bytes this holds: the spine's, and each chunk's payload with its shared header. A chunk shared with
	///         another holder counts in full here.
	[[nodiscard]] std::size_t memory_bytes() const noexcept {
		std::size_t bytes = spine_.capacity() * sizeof(Entry);
		for (const Entry& entry : spine_) {
			bytes += kChunkHeaderBytes + entry.chunk->capacity() * sizeof(T);
		}
		return bytes;
	}

	const T& operator[](std::size_t i) const {
		const auto [c, o] = locate(static_cast<int32_t>(i));
		return (*spine_[c].chunk)[o];
	}
	/// @brief The element to write: its chunk is copied first if another holder shares it.
	T& operator[](std::size_t i) {
		const auto [c, o] = locate(static_cast<int32_t>(i));
		return writable(c)[o];
	}
	T& front() { return (*this)[0]; }
	T& back() { return (*this)[size() - 1]; }
	const T& front() const { return (*this)[0]; }
	const T& back() const { return (*this)[size() - 1]; }

	/// @return The element at @p index, or nullptr if out of range (including the -1 a search for none gives).
	[[nodiscard]] T* try_get(int32_t index) {
		if (index < 0 || index >= static_cast<int32_t>(size())) {
			return nullptr;
		}
		return &(*this)[static_cast<std::size_t>(index)];
	}
	[[nodiscard]] const T* try_get(int32_t index) const {
		if (index < 0 || index >= static_cast<int32_t>(size())) {
			return nullptr;
		}
		return &(*this)[static_cast<std::size_t>(index)];
	}
	/// @return The last element, or nullptr if empty.
	[[nodiscard]] T* try_get_last() { return empty() ? nullptr : &back(); }
	[[nodiscard]] const T* try_get_last() const { return empty() ? nullptr : &back(); }

	iterator begin() { return iterator{this, 0}; }
	iterator end() { return iterator{this, static_cast<std::ptrdiff_t>(size())}; }
	const_iterator begin() const { return const_iterator{this, 0}; }
	const_iterator end() const { return const_iterator{this, static_cast<std::ptrdiff_t>(size())}; }

	// Searches

	/// @return The index of the first element at or after @p key from index @p search_from on, or size() if none.
	[[nodiscard]] int32_t first_at_or_after(int32_t key, int32_t search_from = 0) const {
		const auto total = static_cast<int32_t>(size());
		if (search_from >= total) {
			return total;
		}
		// The first chunk whose last key is at or after the key holds the answer, from search_from's chunk on: the
		// remembered chunk or the one after it when a walk in order lands there, else a binary search over the spine
		// (the chunks' last keys rise).
		std::size_t c = search_from == 0 ? remembered_chunk_holding(key) : spine_.size();
		if (c == spine_.size()) {
			c = first_chunk_reaching(search_from == 0 ? 0 : locate(search_from).first, key);
			if (c == spine_.size()) {
				return total;
			}
			hint_.store(static_cast<uint32_t>(c), std::memory_order_relaxed);
		}
		const int32_t start = chunk_start(c);
		return start + first_in_chunk_at_or_after(*spine_[c].chunk, std::max(search_from - start, 0), key);
	}

	[[nodiscard]] iterator lower_bound(int32_t key) { return begin() + first_at_or_after(key); }
	[[nodiscard]] const_iterator lower_bound(int32_t key) const { return begin() + first_at_or_after(key); }

	/// @return The element with exactly @p key, or end().
	[[nodiscard]] iterator find_key(int32_t key) {
		const int32_t i = first_at_or_after(key);
		const auto& self = *this;
		return (i < static_cast<int32_t>(size()) && std::invoke(key_member, self[static_cast<std::size_t>(i)]) == key)
		           ? begin() + i
				   : end();
	}

	/// @brief Each ascending term in @p search_terms becomes the index of the first element at or after it.
	/// @param range_end The index to stop at, or -1 for the end.
	void search_multiple(int32_t* __restrict__ search_terms, int32_t term_count, int32_t range_end = -1) const {
		const int32_t last = range_end == -1 ? static_cast<int32_t>(size()) : range_end;
		int32_t from = 0;
		for (int32_t t = 0; t < term_count; t++) {
			from = std::min(first_at_or_after(search_terms[t], from), last);
			search_terms[t] = from;
		}
	}

	/// @brief search_multiple() for exactly two ascending terms.
	void search_dual(int32_t const* __restrict__ search_terms, int32_t* __restrict__ resulting_indexes) const {
		resulting_indexes[0] = first_at_or_after(search_terms[0]);
		resulting_indexes[1] = first_at_or_after(search_terms[1], resulting_indexes[0]);
	}

	// Edits

	/// @brief Inserts @p count default-constructed elements at index @p i; the caller keeps the order.
	/// @return Success, or AllocError::OUT_OF_MEMORY with nothing changed.
	std::expected<void, AllocError> insert_at(int32_t i, int32_t count = 1) {
		if (count <= 0) {
			return {};
		}
		if (count > 1) {
			return rebuild_with(
			    kAtIndex, [&](Chunk& flat) { flat.insert(flat.begin() + i, static_cast<std::size_t>(count), T{}); });
		}
		return insert_one([i] { return i; }, kAtIndex).transform([](int32_t) {});
	}

	/// @brief Inserts a default-constructed element with @p key at index @p i, the key written in the same section as
	///        the insert, so no reader finds it out of order; the caller keeps the order, as with insert_at.
	/// @return Success, or AllocError::OUT_OF_MEMORY with nothing changed.
	std::expected<void, AllocError> insert_keyed(int32_t i, int32_t key) {
		return insert_one([i] { return i; }, kAtIndex, key).transform([](int32_t) {});
	}

	/// @brief Inserts a default-constructed element with @p key at its sorted place, the key written in the same
	/// section as the insert.
	/// @return The new element's index, or AllocError::OUT_OF_MEMORY.
	std::expected<int32_t, AllocError> insert_sorted(int32_t key, bool is_last = false) {
		// The search runs in the insert's section: the render may insert into this sequence too
		return insert_one([&] { return is_last ? static_cast<int32_t>(size()) : first_at_or_after(key); }, kEdit, key);
	}

	/// @brief Room for @p count more in the last chunk, up to its limit (where a recording
	///        appends).
	/// @return Success, or AllocError::OUT_OF_MEMORY.
	std::expected<void, AllocError> reserve_extra(int32_t count) {
		if (spine_.empty() || count <= 0) {
			return {};
		}
		const std::size_t c = spine_.size() - 1;
		const std::size_t room = std::min<std::size_t>(spine_[c].chunk->size() + static_cast<std::size_t>(count),
		                                               static_cast<std::size_t>(kMaxChunk));
		try {
			const EditGuard guard{kEdit};
			Chunk& chunk = writable(c);
			if (chunk.capacity() < room) {
				chunk.reserve(room);
			}
		} catch (...) {
			return std::unexpected(AllocError::OUT_OF_MEMORY);
		}
		return {};
	}

	/// @brief Room for one insert at @p key, so insert_sorted(key) then needs none: the chunk it lands in grows, or
	///        splits when full. An empty sequence's first insert still needs room.
	/// @return Success, or AllocError::OUT_OF_MEMORY with nothing changed.
	std::expected<void, AllocError> reserve_for_key(int32_t key) {
		if (spine_.empty()) {
			return {};
		}
		try {
			const EditGuard guard{kEdit};
			const auto [c, o] = locate(first_at_or_after(key));
			if (static_cast<int32_t>(spine_[c].chunk->size()) >= kMaxChunk) {
				split(c);
				return {};
			}
			Chunk& chunk = writable(c);
			if (chunk.size() == chunk.capacity()) {
				chunk.reserve(std::min<std::size_t>(std::max<std::size_t>(chunk.size() * 2, kFirstRoom), kMaxChunk));
			}
		} catch (...) {
			return std::unexpected(AllocError::OUT_OF_MEMORY);
		}
		return {};
	}

	/// @brief Raw resize; the caller keeps the order, as with insert_at. A shrink needs no room.
	void resize(std::size_t new_size) {
		if (new_size == size()) {
			return;
		}
		if (new_size < size()) {
			truncate(static_cast<int32_t>(new_size));
			return;
		}
		if (!rebuild_with(kEdit, [&](Chunk& flat) { flat.resize(new_size); })) {
			model_out_of_memory();
		}
	}

	/// @brief Holds @p elements in their order in place of what it held, chunked afresh; the caller keeps the order.
	/// @return Success, or AllocError::OUT_OF_MEMORY with nothing changed.
	std::expected<void, AllocError> assign(std::span<const T> elements) {
		return rebuild_with(kEdit, [&](Chunk& flat) { flat.assign(elements.begin(), elements.end()); });
	}

	void swap(ChunkedPosVector& other) noexcept {
		const EditGuard guard{kEdit};
		spine_.swap(other.spine_);
	}

	/// @brief Erases [@p first, @p last).
	/// @return The iterator at the first element after the erased ones.
	iterator erase(iterator first, iterator last) {
		const auto from = static_cast<int32_t>(first.index());
		const auto to = static_cast<int32_t>(last.index());
		if (from >= to) {
			return begin() + from;
		}
		if (to - from == 1) {
			erase_one(from);
		}
		else if (!rebuild_with(kAtIndex, [&](Chunk& flat) { flat.erase(flat.begin() + from, flat.begin() + to); })) {
			// No room to build afresh: take the elements away one at a time, which needs none.
			for (int32_t n = to - 1; n >= from; n--) {
				erase_one(n);
			}
		}
		return begin() + from;
	}
	iterator erase(iterator at) { return erase(at, at + 1); }

	/// @brief Moves the element at @p from to @p to, those between moving along by one. Needs no room unless a chunk
	///        it moves elements in is shared.
	void reposition_element(int32_t from, int32_t to) {
		if (from == to) {
			const EditGuard guard{kAtIndex};
			return;
		}
		// In place: the chunks keep their sizes, so only elements move (a shared chunk is copied first)
		const EditGuard guard{kAtIndex};
		if (from < to) {
			std::rotate(begin() + from, begin() + from + 1, begin() + to + 1);
		}
		else {
			std::rotate(begin() + to, begin() + from, begin() + from + 1);
		}
	}

	void delete_at_key(int32_t key) {
		Shared<Chunk> gone;
		std::optional<std::size_t> c;
		{
			const EditGuard guard{kEdit};
			const int32_t i = first_at_or_after(key);
			const auto& self = *this;
			if (i < static_cast<int32_t>(size()) && std::invoke(key_member, self[static_cast<std::size_t>(i)]) == key) {
				c = erase_in_section(i, gone);
			}
		}
		if (c) {
			join_small(*c);
		}
	}

	/// @brief Lets go of every chunk; they are freed outside the section.
	void clear() {
		model_vector<Entry> old;
		{
			const EditGuard guard{kEdit};
			old.swap(spine_);
		}
	}

	/// @brief Rotates every key by @p amount (which may be negative) within @p length, the elements rotating
	///        with them so the order holds. In place: needs no room unless a chunk is shared.
	void shift_horizontal(int32_t amount, int32_t length) {
		const EditGuard guard{kEdit};
		if (empty()) {
			return;
		}
		if (amount >= length) {
			amount = static_cast<int32_t>(static_cast<uint32_t>(amount) % static_cast<uint32_t>(length));
		}
		else if (amount <= -length) {
			amount = -static_cast<int32_t>(static_cast<uint32_t>(-amount) % static_cast<uint32_t>(length));
		}
		if (amount == 0) {
			return;
		}
		int32_t cutoff_pos = -amount;
		if (cutoff_pos < 0) {
			cutoff_pos += length;
		}
		if (amount < 0) {
			amount += length;
		}
		const int32_t cutoff_index = first_at_or_after(cutoff_pos);
		for (std::size_t c = 0; c < spine_.size(); c++) {
			Chunk& chunk = writable(c);
			int32_t i = chunk_start(c);
			for (T& element : chunk) {
				element.*key_member += i++ < cutoff_index ? amount : amount - length;
			}
		}
		std::rotate(begin(), begin() + cutoff_index, end());
	}

	/// @brief Tiles the elements before @p wrap_point out to @p end_pos.
	/// @return False when there was no room (nothing changed).
	bool generate_repeats(int32_t wrap_point, int32_t end_pos) {
		if (empty()) {
			return true;
		}
		const auto repeats = static_cast<int32_t>(static_cast<uint32_t>(end_pos) / wrap_point);
		return rebuild_with(kEdit,
		                    [&](Chunk& flat) {
			                    // The counts from the copy, read in the rebuild's section
			                    auto index_of = [&](int32_t key) {
				                    return static_cast<int32_t>(std::ranges::lower_bound(flat, key, {}, key_member)
				                                                - flat.begin());
			                    };
			                    const int32_t end_within_first = index_of(end_pos - repeats * wrap_point);
			                    const int32_t old_count = index_of(wrap_point);
			                    const int32_t new_count = old_count * repeats + end_within_first;
			                    flat.resize(static_cast<std::size_t>(new_count));
			                    for (int32_t r = 1; r <= repeats; r++) {
				                    for (int32_t i = 0; i < old_count; i++) {
					                    if (r == repeats && i >= end_within_first) {
						                    break;
					                    }
					                    flat[i + old_count * r] = flat[i];
					                    flat[i + old_count * r].*key_member = flat[i].*key_member + wrap_point * r;
				                    }
			                    }
		                    })
		    .has_value();
	}

	/// @brief Checks the keys ascend, and the spine's ends match its chunks (where audits run).
	void test_sequentiality([[maybe_unused]] char const* error_code) const {
		if constexpr (deluge::contract::kAudit) {
			std::optional<int32_t> last;
			int32_t count = 0;
			for (const Entry& entry : spine_) {
				deluge::contract::check(!entry.chunk->empty(), "{}"_f, error_code);
				count += static_cast<int32_t>(entry.chunk->size());
				deluge::contract::check(entry.end == count, "{}"_f, error_code);
				for (const T& element : *entry.chunk) {
					const int32_t key = std::invoke(key_member, element);
					deluge::contract::check(!last || key > *last, "{}"_f, error_code);
					last = key;
				}
			}
		}
	}

private:
	/// The room a new chunk starts with; it doubles up to kMaxChunk.
	static constexpr std::size_t kFirstRoom = 4;
	/// An estimate of a Shared chunk's bytes beyond its elements: the retire link, count and flag, and the vector.
	static constexpr std::size_t kChunkHeaderBytes = sizeof(RetireLink) + 2 * sizeof(std::uint32_t) + sizeof(Chunk);

	static model_vector<Entry> deep_copy(const model_vector<Entry>& from) {
		model_vector<Entry> copy;
		copy.reserve(from.size());
		for (const Entry& entry : from) {
			copy.push_back(Entry{Shared<Chunk>::make(*entry.chunk), entry.end});
		}
		return copy;
	}

	[[nodiscard]] int32_t chunk_start(std::size_t c) const { return c == 0 ? 0 : spine_[c - 1].end; }

	/// A place in a spine's walk: a chunk and an offset in it.
	struct Cursor {
		const model_vector<Entry>* spine;
		std::size_t chunk{0};
		std::size_t offset{0};

		[[nodiscard]] const T* element() const {
			return chunk < spine->size() ? &(*(*spine)[chunk].chunk)[offset] : nullptr;
		}
		[[nodiscard]] int32_t key() const {
			const T* at = element();
			return at != nullptr ? std::invoke(key_member, *at) : std::numeric_limits<int32_t>::max();
		}
		/// @return Whether this and @p other each stand at the start of the very same chunk.
		[[nodiscard]] bool at_shared_chunk(const Cursor& other) const {
			return offset == 0 && other.offset == 0 && chunk < spine->size() && other.chunk < other.spine->size()
			       && (*spine)[chunk].chunk == (*other.spine)[other.chunk].chunk;
		}
		void step() {
			if (++offset >= (*spine)[chunk].chunk->size()) {
				++chunk;
				offset = 0;
			}
		}
	};

	/// @brief Calls @p visit(key, was, now) for each key where this sequence and @p other differ, in key order: was
	///        this one's element there (or null), now @p other's (or null). Chunks the two hold by the same pointer at
	///        the same place in the walk are skipped whole.
	template <class Visit>
	void for_each_change(const ChunkedPosVector& other, Visit visit) const {
		Cursor a{.spine = &spine_};
		Cursor b{.spine = &other.spine_};
		while (a.element() != nullptr || b.element() != nullptr) {
			if (a.at_shared_chunk(b)) {
				++a.chunk;
				++b.chunk;
				continue;
			}
			const int32_t ka = a.key();
			const int32_t kb = b.key();
			if (a.element() != nullptr && (b.element() == nullptr || ka < kb)) {
				visit(ka, a.element(), nullptr);
				a.step();
			}
			else if (a.element() == nullptr || kb < ka) {
				visit(kb, nullptr, b.element());
				b.step();
			}
			else {
				if (!(*a.element() == *b.element())) {
					visit(ka, a.element(), b.element());
				}
				a.step();
				b.step();
			}
		}
	}

	/// @return The chunk holding index @p i and @p i's offset in it; for i == size(), the last chunk and its size.
	[[nodiscard]] std::pair<std::size_t, int32_t> locate(int32_t i) const {
		// The remembered chunk, or the next one, when a walk in order lands there
		const std::size_t n = spine_.size();
		const std::size_t hint = hint_.load(std::memory_order_relaxed);
		for (std::size_t c = hint; c < n && c <= hint + 1; c++) {
			const int32_t start = chunk_start(c);
			if (i >= start && i < spine_[c].end) {
				if (c != hint) {
					hint_.store(static_cast<uint32_t>(c), std::memory_order_relaxed);
				}
				return {c, i - start};
			}
		}
		auto c = first_chunk_ending_after(i);
		if (c == n) {
			c = n - 1;
		}
		hint_.store(static_cast<uint32_t>(c), std::memory_order_relaxed);
		return {c, i - chunk_start(c)};
	}

	// The searches the render's reads make, written out rather than through <algorithm>: a search template's copy that
	// a size-built source made could be the one the link keeps, and the render would run it (note_sequence.h).

	/// @return The first chunk from @p from on whose last key is at or after @p key, or spine_.size() if none.
	[[nodiscard]] std::size_t first_chunk_reaching(std::size_t from, int32_t key) const {
		std::size_t lo = from;
		std::size_t hi = spine_.size();
		while (lo < hi) {
			const std::size_t mid = lo + ((hi - lo) / 2);
			if (std::invoke(key_member, spine_[mid].chunk->back()) < key) {
				lo = mid + 1;
			}
			else {
				hi = mid;
			}
		}
		return lo;
	}

	/// @return The first chunk ending after index @p i, or spine_.size() if none.
	[[nodiscard]] std::size_t first_chunk_ending_after(int32_t i) const {
		std::size_t lo = 0;
		std::size_t hi = spine_.size();
		while (lo < hi) {
			const std::size_t mid = lo + ((hi - lo) / 2);
			if (spine_[mid].end <= i) {
				lo = mid + 1;
			}
			else {
				hi = mid;
			}
		}
		return lo;
	}

	/// @return The offset in @p chunk of its first element from offset @p from on at or after @p key, or its size.
	[[nodiscard]] static int32_t first_in_chunk_at_or_after(const Chunk& chunk, int32_t from, int32_t key) {
		auto lo = static_cast<std::size_t>(from);
		std::size_t hi = chunk.size();
		while (lo < hi) {
			const std::size_t mid = lo + ((hi - lo) / 2);
			if (std::invoke(key_member, chunk[mid]) < key) {
				lo = mid + 1;
			}
			else {
				hi = mid;
			}
		}
		return static_cast<int32_t>(lo);
	}

	/// @return The remembered chunk, or the one after it, when it holds the first element at or after @p key; else
	///         spine_.size().
	[[nodiscard]] std::size_t remembered_chunk_holding(int32_t key) const {
		const std::size_t n = spine_.size();
		const std::size_t hint = hint_.load(std::memory_order_relaxed);
		for (std::size_t c = hint; c < n && c <= hint + 1; c++) {
			const bool after_previous = c == 0 || std::invoke(key_member, spine_[c - 1].chunk->back()) < key;
			if (after_previous && key <= std::invoke(key_member, spine_[c].chunk->back())) {
				if (c != hint) {
					hint_.store(static_cast<uint32_t>(c), std::memory_order_relaxed);
				}
				return c;
			}
			if (!after_previous) {
				break;
			}
		}
		return n;
	}

	/// @brief Chunk @p c to write: copied first (under the guard: the render may walk it) if another holder shares it.
	Chunk& writable(std::size_t c) {
		if (!spine_[c].chunk.unique()) {
			Shared<Chunk> own = Shared<Chunk>::make(*spine_[c].chunk);
			const EditGuard guard{kEdit};
			spine_[c].chunk.swap(own);
		}
		return spine_[c].chunk.mutate();
	}

	void add_to_ends(std::size_t from, int32_t delta) {
		for (std::size_t c = from; c < spine_.size(); c++) {
			spine_[c].end += delta;
		}
	}

	/// @brief A fresh chunk holding @p first..@p last, with room for @p room elements.
	static Shared<Chunk> chunk_of(Chunk::const_iterator first, Chunk::const_iterator last, std::size_t room) {
		Shared<Chunk> chunk = Shared<Chunk>::make();
		chunk.mutate().reserve(room);
		chunk.mutate().assign(first, last);
		return chunk;
	}

	/// @brief One default element at @p i (its key @p key when given). It goes into its chunk where there is room; an
	///        append to a full last chunk starts a new one; else the full chunk splits in half first. All under one
	///        guard, its allocations included.
	///        @p index_of gives the index, in the same section.
	template <class Index>
	std::expected<int32_t, AllocError> insert_one(Index index_of, ModelEdit kind, std::optional<int32_t> key = {}) {
		T element{};
		if (key) {
			element.*key_member = *key;
		}
		try {
			const EditGuard guard{kind};
			const int32_t i = index_of();
			const bool append = i == static_cast<int32_t>(size());
			if (spine_.empty() || (append && static_cast<int32_t>(spine_.back().chunk->size()) >= kMaxChunk)) {
				Shared<Chunk> chunk = Shared<Chunk>::make();
				chunk.mutate().reserve(kFirstRoom);
				chunk.mutate().push_back(element);
				spine_.reserve(spine_.size() + 1);
				spine_.push_back(Entry{std::move(chunk), i + 1});
				return i;
			}
			auto [c, o] = locate(i);
			if (static_cast<int32_t>(spine_[c].chunk->size()) >= kMaxChunk) {
				split(c);
				std::tie(c, o) = locate(i);
			}
			Chunk& chunk = writable(c);
			if (chunk.size() == chunk.capacity()) {
				chunk.reserve(std::min<std::size_t>(std::max<std::size_t>(chunk.size() * 2, kFirstRoom), kMaxChunk));
			}
			chunk.insert(chunk.begin() + o, element);
			add_to_ends(c, 1);
			return i;
		} catch (...) {
			return std::unexpected(AllocError::OUT_OF_MEMORY);
		}
	}

	/// @brief Splits chunk @p c in half, each half with room for one more; both are made before anything changes.
	///        Runs in the caller's section. Throws the host's out-of-memory exception with nothing changed.
	void split(std::size_t c) {
		const Chunk& full = *spine_[c].chunk;
		const auto half = static_cast<int32_t>(full.size() / 2);
		const auto middle = full.begin() + half;
		Shared<Chunk> left = chunk_of(full.begin(), middle, static_cast<std::size_t>(half) + 1);
		Shared<Chunk> right = chunk_of(middle, full.end(), full.size() - static_cast<std::size_t>(half) + 1);
		spine_.reserve(spine_.size() + 1);
		const int32_t left_end = chunk_start(c) + half;
		const int32_t right_end = spine_[c].end;
		spine_[c] = Entry{std::move(left), left_end};
		spine_.insert(spine_.begin() + static_cast<std::ptrdiff_t>(c) + 1, Entry{std::move(right), right_end});
	}

	/// @brief Keeps the first @p count elements: the chunk holding the cut shortened in place, those after it let go.
	///        Needs no room unless the cut chunk is shared.
	void truncate(int32_t count) {
		std::size_t c = 0;
		{
			const EditGuard guard{kEdit};
			if (count == 0) {
				spine_.clear();
				return;
			}
			const auto [at, o] = locate(count - 1);
			c = at;
			Chunk& chunk = writable(c);
			chunk.erase(chunk.begin() + o + 1, chunk.end());
			spine_[c].end = count;
			spine_.erase(spine_.begin() + static_cast<std::ptrdiff_t>(c) + 1, spine_.end());
		}
		join_small(c);
	}

	/// @brief Erases the element at @p i. A chunk left empty goes; one left under a quarter full joins a neighbour
	///        where both fit in one chunk and there is room to join them. Needs no room unless the chunk is shared.
	void erase_one(int32_t i, ModelEdit kind = kAtIndex) {
		Shared<Chunk> gone;
		std::optional<std::size_t> c;
		{
			const EditGuard guard{kind};
			c = erase_in_section(i, gone);
		}
		if (c) {
			join_small(*c);
		}
	}

	/// @brief Erases the element at @p i in the caller's section; a chunk left empty goes into @p gone.
	/// @return The chunk that held it, or none when it went.
	std::optional<std::size_t> erase_in_section(int32_t i, Shared<Chunk>& gone) {
		const auto [c, o] = locate(i);
		Chunk& chunk = writable(c);
		chunk.erase(chunk.begin() + o);
		add_to_ends(c, -1);
		if (chunk.empty()) {
			gone = std::move(spine_[c].chunk);
			spine_.erase(spine_.begin() + static_cast<std::ptrdiff_t>(c));
			return std::nullopt;
		}
		return c;
	}

	/// @brief Joins chunk @p c, when under a quarter full, with the smaller of its neighbours where both fit in one: in
	///        place, into whichever of the two has the room; else into a new chunk, which the render never makes (a
	///        small chunk it leaves stays until a later write joins it). A chunk another sequence shares is never
	///        joined: a tidy-up is no reason to copy it.
	void join_small(std::size_t c) {
		if (static_cast<int32_t>(spine_[c].chunk->size()) >= kMinChunk || spine_.size() < 2) {
			return;
		}
		auto size_of = [&](std::size_t n) { return static_cast<int32_t>(spine_[n].chunk->size()); };
		std::size_t lo = c;
		if (c + 1 >= spine_.size() || (c > 0 && size_of(c - 1) < size_of(c + 1))) {
			lo = c - 1;
		}
		const int32_t total = size_of(lo) + size_of(lo + 1);
		if (total > kMaxChunk || !spine_[lo].chunk.unique() || !spine_[lo + 1].chunk.unique()) {
			return;
		}
		if (join_in_place(lo, static_cast<std::size_t>(total)) || on_render_tier()) {
			return;
		}
		Shared<Chunk> old_lo;
		Shared<Chunk> old_hi;
		try {
			const EditGuard guard{kEdit};
			const Chunk& first = *spine_[lo].chunk;
			const Chunk& second = *spine_[lo + 1].chunk;
			Shared<Chunk> joined = chunk_of(first.begin(), first.end(), first.size() + second.size());
			joined.mutate().insert(joined.mutate().end(), second.begin(), second.end());
			old_lo = std::move(spine_[lo].chunk);
			old_hi = std::move(spine_[lo + 1].chunk);
			spine_[lo + 1].chunk = std::move(joined);
			spine_.erase(spine_.begin() + static_cast<std::ptrdiff_t>(lo));
		} catch (...) {
			return; // no room to join: the small chunk stays
		}
	}

	/// @brief Joins chunks @p lo and @p lo + 1, both this sequence's alone, into whichever has room for @p total
	///        elements, with no allocation.
	/// @return Whether it joined them.
	bool join_in_place(std::size_t lo, std::size_t total) {
		Shared<Chunk> gone; // let go of outside the guard
		if (spine_[lo].chunk->capacity() >= total) {
			const EditGuard guard{kEdit};
			Chunk& into = spine_[lo].chunk.mutate();
			const Chunk& from = *spine_[lo + 1].chunk;
			into.insert(into.end(), from.begin(), from.end());
			spine_[lo].end = spine_[lo + 1].end;
			gone = std::move(spine_[lo + 1].chunk);
			spine_.erase(spine_.begin() + static_cast<std::ptrdiff_t>(lo) + 1);
			return true;
		}
		if (spine_[lo + 1].chunk->capacity() >= total) {
			const EditGuard guard{kEdit};
			Chunk& into = spine_[lo + 1].chunk.mutate();
			const Chunk& from = *spine_[lo].chunk;
			into.insert(into.begin(), from.begin(), from.end());
			gone = std::move(spine_[lo].chunk);
			spine_.erase(spine_.begin() + static_cast<std::ptrdiff_t>(lo));
			return true;
		}
		return false;
	}

	/// @brief Builds the sequence afresh from a flat copy that @p edit changes, the copy, the new chunks and the swap
	///        all under one guard.
	/// @return Success, or AllocError::OUT_OF_MEMORY with nothing changed.
	template <class Edit>
	std::expected<void, AllocError> rebuild_with(ModelEdit kind, Edit edit) {
		model_vector<Entry> built; // after the swap, the old spine, let go of outside the guard
		const EditGuard guard{kind};
		try {
			Chunk flat;
			flat.reserve(size());
			for (const Entry& entry : spine_) {
				flat.insert(flat.end(), entry.chunk->begin(), entry.chunk->end());
			}
			edit(flat);
			const std::size_t n = flat.size();
			built.reserve((n + kFillChunk - 1) / kFillChunk);
			int32_t end = 0;
			for (std::size_t from = 0; from < n; from += kFillChunk) {
				const std::size_t to = std::min(n, from + static_cast<std::size_t>(kFillChunk));
				Shared<Chunk> chunk = Shared<Chunk>::make();
				chunk.mutate().reserve(to - from);
				chunk.mutate().assign(flat.begin() + static_cast<std::ptrdiff_t>(from),
				                      flat.begin() + static_cast<std::ptrdiff_t>(to));
				end += static_cast<int32_t>(to - from);
				built.push_back(Entry{std::move(chunk), end});
			}
		} catch (...) {
			return std::unexpected(AllocError::OUT_OF_MEMORY);
		}
		spine_.swap(built);
		return {};
	}

	model_vector<Entry> spine_{};
	/// The chunk the last search or index landed in: a guess every reader checks, written by any reader.
	mutable std::atomic<uint32_t> hint_{0};
};

} // namespace deluge::project
