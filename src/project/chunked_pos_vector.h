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
/// chunk left under a quarter full joins a neighbour with room. Operations that move every element (a reposition, a
/// shift, repeats, a resize, a many-element insert) build the sequence afresh.
///
/// A copy is deep: each chunk is copied. share() makes a copy that holds the same chunks, and a write to an element
/// of a chunk another holder shares copies that chunk first, so neither holder sees the other's writes.
///
/// Every structural edit (insert, erase, reorder, a chunk replaced) runs under an EditGuard, as OrderedPosVector's do:
/// the render walks these sequences in place.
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
		model_vector<Entry> old;
		{
			const EditGuard guard{kEdit};
			old.swap(spine_);
			spine_ = std::move(other.spine_);
		}
		return *this;
	}
	/// @brief Equal when they hold equal elements in the same order, however chunked.
	friend bool operator==(const ChunkedPosVector& a, const ChunkedPosVector& b)
	requires std::equality_comparable<T>
	{
		return a.size() == b.size() && std::ranges::equal(a, b);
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

	/// @return How many chunks hold the elements.
	[[nodiscard]] std::size_t chunk_count() const { return spine_.size(); }

	// Size and access

	[[nodiscard]] std::size_t size() const { return spine_.empty() ? 0 : static_cast<std::size_t>(spine_.back().end); }
	[[nodiscard]] bool empty() const { return spine_.empty(); }
	/// @return How many elements fit before an insert allocates: the chunks' room.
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
		// chunks' last keys rise, so a binary search over the spine finds it.
		std::size_t c = search_from == 0 ? 0 : locate(search_from).first;
		auto last_key_before = [&](const Entry& entry) { return std::invoke(key_member, entry.chunk->back()) < key; };
		const auto found =
		    std::partition_point(spine_.begin() + static_cast<std::ptrdiff_t>(c), spine_.end(), last_key_before);
		if (found == spine_.end()) {
			return total;
		}
		c = static_cast<std::size_t>(found - spine_.begin());
		const Chunk& chunk = *spine_[c].chunk;
		const int32_t start = chunk_start(c);
		const int32_t from = std::max(search_from - start, 0);
		const auto it = std::ranges::lower_bound(chunk.begin() + from, chunk.end(), key, {}, key_member);
		return start + static_cast<int32_t>(it - chunk.begin());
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
		return insert_one(i, kAtIndex).transform([](int32_t) {});
	}

	/// @brief Inserts a default-constructed element with @p key at its sorted place, the key written in the same
	/// section as the insert.
	/// @return The new element's index, or AllocError::OUT_OF_MEMORY.
	std::expected<int32_t, AllocError> insert_sorted(int32_t key, bool is_last = false) {
		const int32_t i = is_last ? static_cast<int32_t>(size()) : first_at_or_after(key);
		return insert_one(i, kEdit, key);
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
			Chunk& chunk = writable(c);
			if (chunk.capacity() < room) {
				const EditGuard guard{kEdit};
				chunk.reserve(room);
			}
		} catch (...) {
			return std::unexpected(AllocError::OUT_OF_MEMORY);
		}
		return {};
	}

	/// @brief Raw resize; the caller keeps the order, as with insert_at.
	void resize(std::size_t new_size) {
		if (new_size == size()) {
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

	/// @brief Moves the element at @p from to @p to, those between moving along by one.
	void reposition_element(int32_t from, int32_t to) {
		if (from == to) {
			const EditGuard guard{kAtIndex};
			return;
		}
		if (!rebuild_with(kAtIndex, [&](Chunk& flat) {
			    if (from < to) {
				    std::rotate(flat.begin() + from, flat.begin() + from + 1, flat.begin() + to + 1);
			    }
			    else {
				    std::rotate(flat.begin() + to, flat.begin() + from, flat.begin() + from + 1);
			    }
		    })) {
			model_out_of_memory();
		}
	}

	void delete_at_key(int32_t key) {
		const int32_t i = first_at_or_after(key);
		const auto& self = *this;
		if (i < static_cast<int32_t>(size()) && std::invoke(key_member, self[static_cast<std::size_t>(i)]) == key) {
			erase_one(i, kEdit);
		}
		else {
			const EditGuard guard{kEdit};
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
	///        with them so the order holds.
	void shift_horizontal(int32_t amount, int32_t length) {
		if (empty()) {
			const EditGuard guard{kEdit};
			return;
		}
		if (amount >= length) {
			amount = static_cast<int32_t>(static_cast<uint32_t>(amount) % static_cast<uint32_t>(length));
		}
		else if (amount <= -length) {
			amount = -static_cast<int32_t>(static_cast<uint32_t>(-amount) % static_cast<uint32_t>(length));
		}
		if (amount == 0) {
			const EditGuard guard{kEdit};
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
		if (!rebuild_with(kEdit, [&](Chunk& flat) {
			    for (int32_t i = 0; i < cutoff_index; i++) {
				    flat[i].*key_member += amount;
			    }
			    for (int32_t i = cutoff_index; i < static_cast<int32_t>(flat.size()); i++) {
				    flat[i].*key_member += amount - length;
			    }
			    std::rotate(flat.begin(), flat.begin() + cutoff_index, flat.end());
		    })) {
			model_out_of_memory();
		}
	}

	/// @brief Tiles the elements before @p wrap_point out to @p end_pos.
	/// @return False when there was no room (nothing changed).
	bool generate_repeats(int32_t wrap_point, int32_t end_pos) {
		if (empty()) {
			return true;
		}
		const auto repeats = static_cast<int32_t>(static_cast<uint32_t>(end_pos) / wrap_point);
		const int32_t end_within_first = first_at_or_after(end_pos - repeats * wrap_point);
		const int32_t old_count = first_at_or_after(wrap_point);
		const int32_t new_count = old_count * repeats + end_within_first;
		return rebuild_with(kEdit,
		                    [&](Chunk& flat) {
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
	/// An estimate of a Shared chunk's bytes beyond its elements: the retire link, count and flag, and the vector.
	/// The room a new chunk starts with; it doubles up to kMaxChunk.
	static constexpr std::size_t kFirstRoom = 4;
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

	/// @return The chunk holding index @p i and @p i's offset in it; for i == size(), the last chunk and its size.
	[[nodiscard]] std::pair<std::size_t, int32_t> locate(int32_t i) const {
		const auto found = std::ranges::upper_bound(spine_, i, {}, &Entry::end);
		auto c = static_cast<std::size_t>(found - spine_.begin());
		if (c == spine_.size()) {
			c = spine_.size() - 1;
		}
		return {c, i - chunk_start(c)};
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
	///        append to a full last chunk starts a new one; else the full chunk splits in half, both halves made
	///        before anything changes.
	std::expected<int32_t, AllocError> insert_one(int32_t i, ModelEdit kind, std::optional<int32_t> key = {}) {
		T element{};
		if (key) {
			element.*key_member = *key;
		}
		try {
			const bool append = i == static_cast<int32_t>(size());
			if (spine_.empty() || (append && static_cast<int32_t>(spine_.back().chunk->size()) >= kMaxChunk)) {
				Shared<Chunk> chunk = Shared<Chunk>::make();
				chunk.mutate().reserve(kFirstRoom);
				chunk.mutate().push_back(element);
				spine_.reserve(spine_.size() + 1);
				const EditGuard guard{kind};
				spine_.push_back(Entry{std::move(chunk), i + 1});
				return i;
			}
			auto [c, o] = locate(i);
			if (static_cast<int32_t>(spine_[c].chunk->size()) < kMaxChunk) {
				Chunk& chunk = writable(c);
				const EditGuard guard{kind};
				if (chunk.size() == chunk.capacity()) {
					chunk.reserve(
					    std::min<std::size_t>(std::max<std::size_t>(chunk.size() * 2, kFirstRoom), kMaxChunk));
				}
				chunk.insert(chunk.begin() + o, element);
				add_to_ends(c, 1);
				return i;
			}
			// Full: two halves, the element in its half.
			const Chunk& full = *spine_[c].chunk;
			const auto middle = full.begin() + static_cast<std::ptrdiff_t>(full.size() / 2);
			const auto half = static_cast<int32_t>(full.size() / 2);
			Shared<Chunk> left = chunk_of(full.begin(), middle, static_cast<std::size_t>(half) + 1);
			Shared<Chunk> right = chunk_of(middle, full.end(), full.size() - static_cast<std::size_t>(half) + 1);
			if (o <= half) {
				left.mutate().insert(left.mutate().begin() + o, element);
			}
			else {
				right.mutate().insert(right.mutate().begin() + (o - half), element);
			}
			spine_.reserve(spine_.size() + 1);
			const int32_t left_end = chunk_start(c) + static_cast<int32_t>(left->size());
			const int32_t right_end = left_end + static_cast<int32_t>(right->size());
			Shared<Chunk> old;
			{
				const EditGuard guard{kind};
				old = std::move(spine_[c].chunk);
				spine_[c] = Entry{std::move(left), left_end};
				spine_.insert(spine_.begin() + static_cast<std::ptrdiff_t>(c) + 1, Entry{std::move(right), right_end});
				add_to_ends(c + 2, 1);
			}
			return i;
		} catch (...) {
			return std::unexpected(AllocError::OUT_OF_MEMORY);
		}
	}

	/// @brief Erases the element at @p i. A chunk left empty goes; one left under a quarter full joins a neighbour
	///        where both fit in one chunk and there is room to join them. Needs no room unless the chunk is shared.
	void erase_one(int32_t i, ModelEdit kind = kAtIndex) {
		const auto [c, o] = locate(i);
		Chunk& chunk = writable(c);
		Shared<Chunk> gone;
		{
			const EditGuard guard{kind};
			chunk.erase(chunk.begin() + o);
			add_to_ends(c, -1);
			if (chunk.empty()) {
				gone = std::move(spine_[c].chunk);
				spine_.erase(spine_.begin() + static_cast<std::ptrdiff_t>(c));
				return;
			}
		}
		join_small(c);
	}

	/// @brief Joins chunk @p c, when under a quarter full, with the smaller of its neighbours where both fit in one.
	void join_small(std::size_t c) {
		if (static_cast<int32_t>(spine_[c].chunk->size()) >= kMinChunk || spine_.size() < 2) {
			return;
		}
		auto size_of = [&](std::size_t n) { return static_cast<int32_t>(spine_[n].chunk->size()); };
		std::size_t lo = c;
		if (c + 1 >= spine_.size() || (c > 0 && size_of(c - 1) < size_of(c + 1))) {
			lo = c - 1;
		}
		if (size_of(lo) + size_of(lo + 1) > kMaxChunk) {
			return;
		}
		try {
			const Chunk& first = *spine_[lo].chunk;
			const Chunk& second = *spine_[lo + 1].chunk;
			Shared<Chunk> joined = chunk_of(first.begin(), first.end(), first.size() + second.size());
			joined.mutate().insert(joined.mutate().end(), second.begin(), second.end());
			Shared<Chunk> old_lo;
			Shared<Chunk> old_hi;
			{
				const EditGuard guard{kEdit};
				old_lo = std::move(spine_[lo].chunk);
				old_hi = std::move(spine_[lo + 1].chunk);
				spine_[lo + 1].chunk = std::move(joined);
				spine_.erase(spine_.begin() + static_cast<std::ptrdiff_t>(lo));
			}
		} catch (...) {
			return; // no room to join: the small chunk stays
		}
	}

	/// @brief Builds the sequence afresh from a flat copy that @p edit changes, the chunks made before anything
	///        changes and swapped in under one guard.
	/// @return Success, or AllocError::OUT_OF_MEMORY with nothing changed.
	template <class Edit>
	std::expected<void, AllocError> rebuild_with(ModelEdit kind, Edit edit) {
		model_vector<Entry> built;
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
		{
			const EditGuard guard{kind};
			spine_.swap(built);
		}
		return {};
	}

	model_vector<Entry> spine_{};
};

} // namespace deluge::project
