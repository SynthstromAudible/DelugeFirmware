#include "gui/ui/undo_record.h"

import std.compat;

namespace deluge::gui::ui {

namespace {

/// @return Where step @p step is, or would go, in @p entries.
template <class Entries>
auto at(Entries& entries, uint32_t step) {
	return std::ranges::lower_bound(entries, step, {}, [](const auto& entry) { return entry.first; });
}

} // namespace

UndoView& UndoRecord::add(uint32_t step, UndoView view) {
	const auto it = at(entries_, step);
	if (it != entries_.end() && it->first == step) {
		it->second = std::move(view);
		return it->second;
	}
	return entries_.emplace(it, step, std::move(view))->second;
}

UndoView* UndoRecord::find(uint32_t step) {
	const auto it = at(entries_, step);
	return it != entries_.end() && it->first == step ? &it->second : nullptr;
}

const UndoView* UndoRecord::find(uint32_t step) const {
	const auto it = at(entries_, step);
	return it != entries_.end() && it->first == step ? &it->second : nullptr;
}

void UndoRecord::forget(uint32_t step) {
	const auto it = at(entries_, step);
	if (it != entries_.end() && it->first == step) {
		entries_.erase(it);
	}
}

std::size_t UndoRecord::memory_bytes(uint32_t step) const {
	const UndoView* const view = find(step);
	return view != nullptr ? sizeof(std::pair<uint32_t, UndoView>) + (view->clips.capacity() * sizeof(ClipViewMemo))
	                       : 0;
}

} // namespace deluge::gui::ui
