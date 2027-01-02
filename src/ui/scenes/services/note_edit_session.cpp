#include "ui/scenes/services/note_edit_session.h"
#include "project/note_params.h"
#include "ui/scenes/services/note_readout.h"

import std.compat;
import deluge.base.containers.fixed_vector;
import deluge.ui.shell.gesture;

namespace deluge::ui::scenes::services {

namespace {

constexpr size_t index_of(PressSlot slot) {
	return static_cast<size_t>(slot);
}

constexpr size_t index_of(TurnAxis axis) {
	return static_cast<size_t>(axis);
}

constexpr bool is_menu_surface(NoteSurface surface) {
	return surface == NoteSurface::MENU_NOTE || surface == NoteSurface::MENU_NOTE_ROW;
}

project::NoteSpan span_of(const EditPress& press) {
	return {.row = press.row, .pos = press.pos, .length = press.kind == PressKind::BLURRED_SQUARE ? press.length : 0u};
}

} // namespace

std::optional<PressSlot> NoteEditSession::press(const EditPress& press) {
	const auto free_slot = std::ranges::find_if(presses_, [](const auto& held) { return !held.has_value(); });
	if (free_slot == presses_.end()) {
		// Refused for want of a slot, it is still the latest press: the hold and tap tests count from it.
		last_press_ms_ = press.pressed_ms;
		return std::nullopt;
	}
	const bool first_of_hold = count() == 0;
	*free_slot = press;
	if (first_of_hold) {
		first_press_ms_ = press.pressed_ms;
		unblock_turns(TurnAxis::HORIZONTAL);
	}
	last_press_ms_ = press.pressed_ms;
	unblock_turns(TurnAxis::VERTICAL);
	return static_cast<PressSlot>(free_slot - presses_.begin());
}

std::optional<EditPress> NoteEditSession::release(PressSlot slot) {
	if (index_of(slot) >= kMaxEditPresses) {
		return std::nullopt;
	}
	auto& held = presses_[index_of(slot)];
	const auto let_go = held;
	held.reset();
	if (count() == 0) {
		first_press_ms_.reset();
	}
	return let_go;
}

void NoteEditSession::end_all() {
	presses_.fill(std::nullopt);
	first_press_ms_.reset();
}

std::span<const std::optional<EditPress>, kMaxEditPresses> NoteEditSession::presses() const {
	return presses_;
}

EditPress& NoteEditSession::at(PressSlot slot) {
	return *presses_[index_of(slot)];
}

size_t NoteEditSession::count() const {
	return static_cast<size_t>(std::ranges::count_if(presses_, [](const auto& held) { return held.has_value(); }));
}

size_t NoteEditSession::count_on_row(uint8_t y) const {
	return static_cast<size_t>(
	    std::ranges::count_if(presses_, [y](const auto& held) { return held.has_value() && held->y == y; }));
}

std::optional<PressSlot> NoteEditSession::leftmost() const {
	std::optional<PressSlot> best;
	for (size_t i = 0; i < presses_.size(); ++i) {
		if (presses_[i].has_value() && (!best.has_value() || presses_[i]->x < presses_[index_of(*best)]->x)) {
			best = static_cast<PressSlot>(i);
		}
	}
	return best;
}

bool NoteEditSession::held_long_enough(uint32_t now_ms) const {
	return count() > 0 && last_press_ms_.has_value() && now_ms - *last_press_ms_ >= kEditPadHoldMs;
}

std::optional<uint32_t> NoteEditSession::first_press_ms() const {
	return first_press_ms_;
}

std::optional<uint32_t> NoteEditSession::last_press_ms() const {
	return last_press_ms_;
}

void NoteEditSession::mark_turned() {
	for (auto& held : presses_) {
		if (held.has_value()) {
			held->delete_on_release = false;
		}
	}
}

// The axis is always in range, so the flags take the unchecked `operator[]`: the checked `set`/`reset`/`test` link
// std::bitset's out-of-line range check and its message strings into internal SRAM.
void NoteEditSession::block_turns(TurnAxis axis) {
	blocked_[index_of(axis)] = true;
}

void NoteEditSession::unblock_turns(TurnAxis axis) {
	blocked_[index_of(axis)] = false;
}

bool NoteEditSession::turns_blocked(TurnAxis axis) const {
	return blocked_[index_of(axis)];
}

void NoteEditSession::horizontal_released(uint32_t now_ms) {
	horizontal_released_ms_ = now_ms;
}

std::optional<uint32_t> NoteEditSession::horizontal_released_ms() const {
	return horizontal_released_ms_;
}

void NoteEditSession::audition_press(uint8_t y, project::RowAddress row) {
	if (y >= kNoteRowsOnScreen) {
		return;
	}
	if (!auditioning()) {
		unblock_turns(TurnAxis::HORIZONTAL);
		unblock_turns(TurnAxis::VERTICAL);
		row_edited_ = false;
	}
	audition_mode_left_ = false;
	auditioned_.set(y);
	audition_owner_[y] = root_;
	audition_row_[y] = row;
	selected_ = SelectedRow{.y = y, .row = row};
}

void NoteEditSession::audition_release(uint8_t y) {
	if (y >= kNoteRowsOnScreen) {
		return;
	}
	auditioned_.reset(y);
	audition_owner_[y].reset();
	audition_row_[y].reset();
	audition_mode_left_ = audition_mode_left_ && auditioned_.any();
}

void NoteEditSession::leave_audition_mode() {
	audition_mode_left_ = auditioned_.any();
}

std::optional<NoteSurface> NoteEditSession::audition_owner(uint8_t y) const {
	return y < kNoteRowsOnScreen ? audition_owner_[y] : std::nullopt;
}

void NoteEditSession::end_auditions() {
	auditioned_.reset();
	audition_mode_left_ = false;
	audition_owner_.fill(std::nullopt);
	audition_row_.fill(std::nullopt);
}

std::bitset<kNoteRowsOnScreen> NoteEditSession::auditioned_rows() const {
	return auditioned_;
}

std::optional<project::RowAddress> NoteEditSession::auditioned_row(uint8_t y) const {
	return y < kNoteRowsOnScreen ? audition_row_[y] : std::nullopt;
}

bool NoteEditSession::auditioning() const {
	return auditioned_.any() && !audition_mode_left_;
}

void NoteEditSession::select_row(uint8_t y, project::RowAddress row) {
	if (y < kNoteRowsOnScreen) {
		selected_ = SelectedRow{.y = y, .row = row};
	}
}

std::optional<SelectedRow> NoteEditSession::selected_row() const {
	return selected_;
}

void NoteEditSession::set_row_velocity(uint8_t y, std::optional<uint8_t> velocity) {
	if (y < kNoteRowsOnScreen) {
		row_velocity_[y] = velocity;
	}
}

std::optional<uint8_t> NoteEditSession::row_velocity(uint8_t y) const {
	return y < kNoteRowsOnScreen ? row_velocity_[y] : std::nullopt;
}

void NoteEditSession::set_silent(bool silent) {
	silent_ = silent;
}

bool NoteEditSession::silent() const {
	return silent_;
}

void NoteEditSession::mark_row_edited() {
	row_edited_ = true;
}

bool NoteEditSession::row_edited() const {
	return row_edited_;
}

void NoteEditSession::start_blink() {
	blinking_ = true;
}

void NoteEditSession::stop_blink() {
	blinking_ = false;
	flash_on_ = false;
}

void NoteEditSession::toggle_flash() {
	flash_on_ = !flash_on_;
}

bool NoteEditSession::blinking() const {
	return blinking_;
}

bool NoteEditSession::flash_on() const {
	return flash_on_;
}

bool NoteEditSession::remember(const EditPress& press) {
	const auto same_target = [&press](const EditPress& kept) {
		return kept.row == press.row && kept.pos == press.pos && kept.length == press.length && kept.kind == press.kind;
	};
	if (const auto kept = std::ranges::find_if(remembered_, same_target); kept != remembered_.end()) {
		*kept = press;
		return true;
	}
	return remembered_.try_push_back(press) != nullptr; // refused when every slot is kept
}

void NoteEditSession::forget_remembered() {
	remembered_.clear();
}

std::span<const EditPress> NoteEditSession::remembered() const {
	return {remembered_.begin(), remembered_.size()};
}

base::containers::FixedVector<project::NoteSpan, kMaxEditPresses> NoteEditSession::note_targets() const {
	base::containers::FixedVector<project::NoteSpan, kMaxEditPresses> targets;
	if (count() > 0) {
		for (const auto& held : presses_) {
			if (held.has_value()) {
				targets.try_push_back(span_of(*held));
			}
		}
	}
	else {
		for (const auto& kept : remembered()) {
			targets.try_push_back(span_of(kept));
		}
	}
	return targets;
}

std::optional<project::NoteSpan> NoteEditSession::leftmost_target() const {
	const auto first_note = [](const EditPress& press) { return press.first_note.value_or(press.pos); };
	const EditPress* best = nullptr;
	if (count() > 0) {
		for (const auto& held : presses_) {
			if (held.has_value() && (best == nullptr || first_note(*held) < first_note(*best))) {
				best = &*held;
			}
		}
	}
	else {
		for (const auto& kept : remembered()) {
			if (best == nullptr || first_note(kept) < first_note(*best)) {
				best = &kept;
			}
		}
	}
	return best != nullptr ? std::optional{span_of(*best)} : std::nullopt;
}

void NoteEditSession::take(NoteSurface surface) {
	(is_menu_surface(surface) ? menu_ : root_) = surface;
	notify_owner_changed();
}

void NoteEditSession::give_up(NoteSurface surface) {
	auto& slot = is_menu_surface(surface) ? menu_ : root_;
	if (slot == surface) {
		slot.reset();
	}
	notify_owner_changed();
}

std::optional<NoteSurface> NoteEditSession::owner() const {
	return menu_.has_value() ? menu_ : root_;
}

std::optional<NoteSurface> NoteEditSession::root_surface() const {
	return root_;
}

void NoteEditSession::reset() {
	// A popup up across a song change is still its owner's
	const NoteReadout readout = readout_;
	void (*const observer)() = owner_observer_;
	*this = NoteEditSession{};
	readout_ = readout;
	owner_observer_ = observer;
	notify_owner_changed();
}

shell::Gestures NoteEditSession::gestures() const {
	shell::Gestures held;
	held.set(shell::Gesture::Auditioning, auditioning());
	held.set(shell::Gesture::NotesHeld, count() != 0);
	return held;
}

} // namespace deluge::ui::scenes::services
