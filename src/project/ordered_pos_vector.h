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

#include "project/containers.h"
#include "project/edit_guard.h"
import std.compat;
import deluge.base.contract;

using namespace deluge::site::literals;

namespace deluge::project {

/// @brief A sorted vector on the host's model memory (ModelAllocator); the (ascending) sort key is projected by
/// `keyMember` - by default the data member T::pos.
///
/// `keyMember` may be a pointer-to-DATA-member (the usual case, e.g. `&T::pos`, which is also assignable so the
/// key-*writing* batch ops work) OR a pointer-to-const-GETTER (e.g. `&NoteRow::y`, when the key lives behind an
/// accessor — the model owns it). Getter keys are read-only: the key-writing ops (insertSorted/shiftHorizontal/
/// generateRepeats/insertAt-then-assign) static_assert a data-member key, so a getter-keyed instantiation that
/// never calls them (like NoteRowVector, which hand-rolls its inserts) compiles fine.
///
/// Beyond the standard surface, it offers: key-based lookups (lower_bound/find_key/firstAtOrAfter/tryGet),
/// fallible std::expected mutations (insertAt/insertSorted/reserveExtra), the sequencer batch algorithms
/// (searchMultiple/searchDual/shiftHorizontal/generateRepeats), and value semantics (copy/move ctor+assign) —
/// deep copies go through copy construction/assignment, which throw the host's out-of-memory exception
/// (model_out_of_memory()).
///
/// Every structural edit (insert, erase, reorder, reallocate, hand-over) runs under an EditGuard: the render walks
/// these vectors (a clip's note rows, a row's notes, automation nodes, an output's clip instances).
template <typename T, auto keyMember = &T::pos>
requires std::is_member_pointer_v<decltype(keyMember)>
class OrderedPosVector {
	static constexpr bool keyIsWritable = std::is_member_object_pointer_v<decltype(keyMember)>;
	/// What an edit reports: an element type that sets kTopologyElement (the clip instance) is part of the song's
	/// topology, one that sets kLaneNode (an automation node) is a lane's, and one that sets kRowListElement (the note
	/// row) is a clip's row list.
	static consteval ModelEdit editKind() {
		if constexpr (requires { T::kTopologyElement; }) {
			return ModelEdit::Topology;
		}
		else if constexpr (requires { T::kLaneNode; }) {
			return ModelEdit::LaneNodes;
		}
		else if constexpr (requires { T::kRowListElement; }) {
			return ModelEdit::RowList;
		}
		else {
			return ModelEdit::Nodes;
		}
	}
	static constexpr ModelEdit kEdit = editKind();
	/// What an insert or erase at a caller's index reports: an element type that sets kIndexedEditsAreCompound (the
	/// automation node) has its index ops checked for an enclosing compound edit.
	static constexpr ModelEdit kAtIndex = requires { T::kIndexedEditsAreCompound; } ? ModelEdit::NodesAtIndex : kEdit;
	/// What a change of storage alone (a reserve) reports: the probe still hears of it, since the elements may move,
	/// but the elements and their order stay, so it is no change of the topology.
	static constexpr ModelEdit kStorageEdit = kEdit == ModelEdit::Topology ? ModelEdit::Nodes : kEdit;
	/// Whether this is a clip's row list (an element type that sets kRowListElement: the note row), whose edits hold
	/// the render only while the render walks it (render_walks()).
	static constexpr bool kRowList = requires { T::kRowListElement; };
	/// A row list's walk flag: every list starts walked, and a copy too, until its clip says otherwise. Written by the
	/// interaction tier, or by the render to let go of a walk; read by either.
	class WalkFlag {
	public:
		WalkFlag() = default;
		~WalkFlag() = default;
		WalkFlag(const WalkFlag& /*other*/) noexcept {}
		WalkFlag(WalkFlag&& /*other*/) noexcept {}
		WalkFlag& operator=(const WalkFlag& /*other*/) noexcept { return *this; }
		WalkFlag& operator=(WalkFlag&& /*other*/) noexcept { return *this; }
		[[nodiscard]] bool get() const noexcept { return walks_.load(std::memory_order_acquire); }
		void set(bool walks) noexcept { walks_.store(walks, std::memory_order_release); }

	private:
		std::atomic<bool> walks_{true};
	};
	struct NoWalkFlag {};
	/// Host builds: a reach into a row list, for the probe (deluge_model_row_list_reached()).
	void reached() const noexcept {
#ifdef DELUGE_HOST
		if constexpr (kRowList) {
			deluge_model_row_list_reached(holds());
		}
#endif
	}

protected:
	/// @return Whether an edit of this vector holds the render off as its kind says: a row list's only while walked, or
	///         while a recording may walk every list (deluge_model_row_lists_walked()).
	[[nodiscard]] bool holds() const noexcept {
		if constexpr (kRowList) {
			return walk_.get() || deluge_model_row_lists_walked();
		}
		else {
			return true;
		}
	}

public:
	OrderedPosVector() = default;
	~OrderedPosVector() = default;
	OrderedPosVector(OrderedPosVector&&) noexcept = default;
	/// @brief A structural edit when this vector is one the render walks (a note-row drag swaps two rows' vectors).
	OrderedPosVector& operator=(OrderedPosVector&& other) noexcept {
		EditGuard guard{kEdit, holds()};
		elements_ = std::move(other.elements_);
		return *this;
	}
	/// @brief Deep copy (element-wise, via the backing vector).
	///
	/// May throw the host's out-of-memory exception, like the container's other allocating ops; the fallible clone
	/// factories that call it catch and convert to std::expected.
	OrderedPosVector(OrderedPosVector const& other) : elements_(other.elements_) {}
	/// @brief The copy is made outside the section, and the old elements destroyed outside it: only the handover is
	/// masked.
	OrderedPosVector& operator=(OrderedPosVector const& other) {
		model_vector<T> copy = other.elements_;
		{
			EditGuard guard{kEdit, holds()};
			elements_.swap(copy);
		}
		return *this;
	}

	/// @brief Forget the current contents *without* freeing them.
	///
	/// Only for use when this object is a byte-copy of another instance and so doesn't own what it points at.
	void init() {
		EditGuard guard{kEdit, holds()};
		new (&elements_) model_vector<T>();
	}

	using iterator = typename model_vector<T>::iterator;
	using const_iterator = typename model_vector<T>::const_iterator;

	/// @brief Index of the first element whose key is >= the given key (size() if none).
	///
	/// The index-returning counterpart of lower_bound(), for call sites that do index arithmetic around the result.
	/// @param key        The key to search for.
	/// @param searchFrom Index to start the search from.
	/// @return The index of the first element with key >= @p key, or size() if none.
	[[nodiscard]] int32_t firstAtOrAfter(int32_t key, int32_t searchFrom = 0) const {
		reached();
		auto it = std::ranges::lower_bound(elements_.begin() + searchFrom, elements_.end(), key, {}, keyMember);
		return static_cast<int32_t>(it - elements_.begin());
	}

	/// @brief Inserts numToInsert default-constructed elements at index i.
	/// @param i           Index to insert at.
	/// @param numToInsert Number of elements to insert.
	/// @return Success, or AllocError::OUT_OF_MEMORY (the vector is then unchanged).
	std::expected<void, AllocError> insertAt(int32_t i, int32_t numToInsert = 1) {
		EditGuard guard{kAtIndex, holds()};
		return insertElements(i, numToInsert);
	}

	/// @brief Raw resize; the caller maintains the sort invariant, as with insertAt.
	/// @param newSize The new element count.
	void resize(size_t newSize) {
		EditGuard guard{kEdit, holds()};
		elements_.resize(newSize);
	}

	/// @brief Inserts a default-constructed element with the given key at its sorted position.
	///
	/// The key is written inside the same section as the insert, so the render never sees the new element unplaced.
	/// @param key            The key of the new element.
	/// @param isDefinitelyLast True if @p key is known to sort after every existing element (skips the search).
	/// @return The new element's index, or AllocError::OUT_OF_MEMORY.
	std::expected<int32_t, AllocError> insertSorted(int32_t key, bool isDefinitelyLast = false) {
		static_assert(keyIsWritable, "insertSorted writes the key; needs a data-member key, not a getter");
		EditGuard guard{kEdit, holds()};
		int32_t i = isDefinitelyLast ? static_cast<int32_t>(elements_.size()) : firstAtOrAfter(key);
		auto inserted = insertElements(i, 1);
		if (!inserted) {
			return std::unexpected(inserted.error());
		}
		elements_[i].*keyMember = key;
		return i;
	}

	/// @brief Reserves room for this many elements beyond the current size.
	/// @param numAdditionalElementsNeeded Number of extra elements to make room for.
	/// @return Success, or AllocError::OUT_OF_MEMORY.
	std::expected<void, AllocError> reserveExtra(int32_t numAdditionalElementsNeeded) {
		EditGuard guard{kStorageEdit, holds()};
		try {
			elements_.reserve(elements_.size() + numAdditionalElementsNeeded);
		} catch (...) {
			return std::unexpected(AllocError::OUT_OF_MEMORY);
		}
		return {};
	}

	void swap(OrderedPosVector& other) noexcept {
		EditGuard guard{kEdit, holds()};
		elements_.swap(other.elements_);
	}

	iterator begin() {
		reached();
		return elements_.begin();
	}
	iterator end() { return elements_.end(); }
	const_iterator begin() const {
		reached();
		return elements_.begin();
	}
	const_iterator end() const { return elements_.end(); }

	/// @brief The element at this index, or nullptr if the index is out of range (including the -1 that "none"
	/// search results produce).
	/// @param index Element index.
	/// @return The element, or nullptr.
	[[nodiscard]] T* tryGet(int32_t index) {
		reached();
		if (index < 0 || index >= static_cast<int32_t>(elements_.size())) {
			return nullptr;
		}
		return &elements_[index];
	}

	/// @brief The last element, or nullptr if empty.
	[[nodiscard]] T* tryGetLast() { return elements_.empty() ? nullptr : &elements_.back(); }

	/// @brief Iterator to the first element whose key is >= the given key.
	/// @param key The key to search for.
	/// @return The iterator, or end() if none.
	[[nodiscard]] iterator lower_bound(int32_t key) { return std::ranges::lower_bound(elements_, key, {}, keyMember); }
	[[nodiscard]] const_iterator lower_bound(int32_t key) const {
		return std::ranges::lower_bound(elements_, key, {}, keyMember);
	}

	/// @brief Iterator to the element with exactly this key, or end().
	/// @param key The key to find.
	/// @return The iterator, or end() if no element has this key.
	[[nodiscard]] iterator find_key(int32_t key) {
		auto it = lower_bound(key);
		return (it != elements_.end() && std::invoke(keyMember, *it) == key) ? it : elements_.end();
	}

	/// @brief Erases by iterator.
	/// @param first First element to erase.
	/// @param last  One past the last element to erase.
	/// @return The iterator following the removed range, as std containers do.
	iterator erase(iterator first, iterator last) {
		EditGuard guard{kAtIndex, holds()};
		return elements_.erase(first, last);
	}
	iterator erase(iterator at) {
		EditGuard guard{kAtIndex, holds()};
		return elements_.erase(at);
	}

	/// @brief Batch lower-bound search: each term is replaced with the index of the first element whose key is >= it.
	///
	/// The terms must be in ascending order.
	/// @param searchTerms    In: ascending keys. Out: the corresponding indexes.
	/// @param numSearchTerms Number of terms.
	/// @param rangeEnd       Index to stop searching at, or -1 for the end of the vector.
	void searchMultiple(int32_t* __restrict__ searchTerms, int32_t numSearchTerms, int32_t rangeEnd = -1) const {
		auto last = (rangeEnd == -1) ? elements_.end() : elements_.begin() + rangeEnd;
		auto from = elements_.begin();
		for (int32_t t = 0; t < numSearchTerms; t++) {
			from = std::ranges::lower_bound(from, last, searchTerms[t], {}, keyMember);
			searchTerms[t] = static_cast<int32_t>(from - elements_.begin());
		}
	}

	/// @brief Like searchMultiple(), for exactly 2 ascending search terms.
	/// @param searchTerms      The two ascending keys.
	/// @param resultingIndexes Receives the two corresponding indexes.
	void searchDual(int32_t const* __restrict__ searchTerms, int32_t* __restrict__ resultingIndexes) const {
		resultingIndexes[0] = firstAtOrAfter(searchTerms[0]);
		resultingIndexes[1] = firstAtOrAfter(searchTerms[1], resultingIndexes[0]);
	}

	/// @brief Moves the element at iFrom so it sits at iTo, shuffling those in between along by one.
	/// @param iFrom Current index.
	/// @param iTo   Destination index.
	void repositionElement(int32_t iFrom, int32_t iTo) {
		EditGuard guard{kAtIndex, holds()};
		if (iFrom < iTo) {
			std::rotate(elements_.begin() + iFrom, elements_.begin() + iFrom + 1, elements_.begin() + iTo + 1);
		}
		else {
			std::rotate(elements_.begin() + iTo, elements_.begin() + iFrom, elements_.begin() + iFrom + 1);
		}
	}

	void deleteAtKey(int32_t key) {
		EditGuard guard{kEdit, holds()};
		auto it = find_key(key);
		if (it != elements_.end()) {
			elements_.erase(it);
		}
	}

	// Standard container surface
	[[nodiscard]] size_t size() const {
		reached();
		return elements_.size();
	}
	/// @brief How many elements fit before an insert reallocates.
	[[nodiscard]] size_t capacity() const { return elements_.capacity(); }
	[[nodiscard]] bool empty() const { return elements_.empty(); }
	/// @brief The elements are destroyed outside the section: only the buffer handover is masked.
	void clear() {
		model_vector<T> old;
		{
			EditGuard guard{kEdit, holds()};
			old.swap(elements_);
		}
	}
	T& operator[](size_t i) {
		reached();
		return elements_[i];
	}
	T const& operator[](size_t i) const {
		reached();
		return elements_[i];
	}
	T& front() { return elements_.front(); }
	T& back() { return elements_.back(); }
	T* data() { return elements_.data(); }
	const T* data() const { return elements_.data(); }

	/// @brief Rotates all keys forward by `amount` (which may be negative) within a span of `effectiveLength`,
	/// keeping the array sorted by rotating the elements correspondingly.
	/// @param amount          Shift, in key units; may be negative.
	/// @param effectiveLength Length of the span the keys wrap within.
	void shiftHorizontal(int32_t amount, int32_t effectiveLength) {
		static_assert(keyIsWritable, "shiftHorizontal writes keys; needs a data-member key, not a getter");
		EditGuard guard{kEdit, holds()};
		if (elements_.empty()) {
			return;
		}

		// Wrap the amount to the length.
		if (amount >= effectiveLength) {
			amount = static_cast<uint32_t>(amount) % static_cast<uint32_t>(effectiveLength);
		}
		else if (amount <= -effectiveLength) {
			amount = -(static_cast<uint32_t>(-amount) % static_cast<uint32_t>(effectiveLength));
		}
		if (amount == 0) {
			return;
		}

		int32_t cutoffPos = -amount;
		if (cutoffPos < 0) {
			cutoffPos += effectiveLength;
		}
		if (amount < 0) {
			amount += effectiveLength;
		}

		int32_t cutoffIndex = firstAtOrAfter(cutoffPos);

		for (int32_t i = 0; i < cutoffIndex; i++) {
			elements_[i].*keyMember += amount;
		}
		for (int32_t i = cutoffIndex; i < static_cast<int32_t>(elements_.size()); i++) {
			elements_[i].*keyMember += amount - effectiveLength;
		}

		std::rotate(elements_.begin(), elements_.begin() + cutoffIndex, elements_.end());
	}

	/// @brief Tiles the contents (all of which must lie before wrapPoint) out to endPos.
	///
	/// The tiled contents are built in a new buffer outside the section; only the handover is masked.
	/// @param wrapPoint Length of one repeat.
	/// @param endPos    Key position to tile out to.
	/// @return false on out-of-memory (the vector is then unchanged).
	bool generateRepeats(int32_t wrapPoint, int32_t endPos) {
		static_assert(keyIsWritable, "generateRepeats writes keys; needs a data-member key, not a getter");
		if (elements_.empty()) {
			return true;
		}

		int32_t numCompleteRepeats = static_cast<uint32_t>(endPos) / static_cast<uint32_t>(wrapPoint);
		int32_t endPosWithinFirstRepeat = endPos - numCompleteRepeats * wrapPoint;
		int32_t iEndPosWithinFirstRepeat = firstAtOrAfter(endPosWithinFirstRepeat);

		// Do this rather than just taking the size - this ensures we ignore / chop off any elements >= wrapPoint
		int32_t oldNum = firstAtOrAfter(wrapPoint);
		int32_t newNum = oldNum * numCompleteRepeats + iEndPosWithinFirstRepeat;

		model_vector<T> tiled;
		try {
			tiled = elements_;
			tiled.resize(newNum);
		} catch (...) {
			return false;
		}

		for (int32_t r = 1; r <= numCompleteRepeats; r++) { // For each repeat
			for (int32_t i = 0; i < oldNum; i++) {
				if (r == numCompleteRepeats && i >= iEndPosWithinFirstRepeat) {
					break;
				}
				tiled[i + oldNum * r] = tiled[i];
				tiled[i + oldNum * r].*keyMember = tiled[i].*keyMember + wrapPoint * r;
			}
		}

		{
			EditGuard guard{kEdit, holds()};
			elements_.swap(tiled);
		}
		return true;
	}

	/// @brief Test that the keys in this array are sorted in ascending order. Used in assert-like fashion.
	/// @param errorCode The violation's message when the order is broken (where audits run).
	void testSequentiality([[maybe_unused]] char const* errorCode) const {
		if constexpr (deluge::contract::kAudit) {
			std::optional<int32_t> last;
			for (const auto& element : elements_) {
				const int32_t key = std::invoke(keyMember, element);
				deluge::contract::check(!last || key > *last, "{}"_f, errorCode);
				last = key;
			}
		}
	}

protected:
	model_vector<T> elements_{};

	/// @brief [interaction], or [render] to let go of a walk: whether the render walks this row list in the model.
	void set_walks(bool walks) noexcept
	requires kRowList
	{
		walk_.set(walks);
	}
	/// @return Whether the render walks this row list in the model.
	[[nodiscard]] bool walks() const noexcept
	requires kRowList
	{
		return walk_.get();
	}

private:
	[[no_unique_address]] std::conditional_t<kRowList, WalkFlag, NoWalkFlag> walk_{};

	/// @brief insertAt's body; the caller holds the section.
	std::expected<void, AllocError> insertElements(int32_t i, int32_t numToInsert) {
		try {
			if constexpr (std::is_copy_constructible_v<T>) {
				elements_.insert(elements_.begin() + i, numToInsert, T{});
			}
			else {
				// Move-only T: reserve up front (the only step that can throw), then emplace one by one
				elements_.reserve(elements_.size() + numToInsert);
				for (int32_t n = 0; n < numToInsert; n++) {
					elements_.emplace(elements_.begin() + i);
				}
			}
		} catch (...) {
			return std::unexpected(AllocError::OUT_OF_MEMORY);
		}
		return {};
	}
};

} // namespace deluge::project
