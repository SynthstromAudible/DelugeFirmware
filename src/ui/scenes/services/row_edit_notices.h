#pragma once

/// @file
/// @brief The popups the held-audition row edits raise, from what the row edits port read: a row's steps, which way it
///        rotated, its Euclidean events, a note's repeats; or the error an edit ran into.

#include "base/notify/notice_queue.h"
#include "project/note_address.h"
#include "ui/scenes/bind/ports/note_row_edits.h"

import std.compat;

import deluge.base.text.number_format;

namespace deluge::ui::scenes::services {

namespace detail {
/// @return @p read's value after saying its error, if it ran into one.
template <typename T>
std::optional<T> said_error(const bind::RowEditRead<T>& read) {
	if (!read.has_value()) {
		base::notify::notice_error_code(read.error().code);
		return std::nullopt;
	}
	return *read;
}
inline void row_popup(const std::string& text) {
	(void)base::notify::notice_popup(text, 0, false);
}
} // namespace detail

/// @brief A row length turn: "Steps: N".
inline void show_row_steps(const bind::RowEditRead<int32_t>& read) {
	if (const std::optional<int32_t> steps = detail::said_error(read)) {
		detail::row_popup("Steps: " + deluge::base::text::int_text(*steps));
	}
}

/// @brief A rotation: which way it turned.
inline void show_rotation(const bind::RowEditRead<int32_t>& read) {
	if (const std::optional<int32_t> offset = detail::said_error(read)) {
		detail::row_popup(*offset > 0 ? "Rotated right" : "Rotated left");
	}
}

/// @brief A Euclidean turn or read: "Events: N of S".
inline void show_events(const bind::RowEditRead<bind::EventsTurn>& read) {
	if (const std::optional<bind::EventsTurn> events = detail::said_error(read)) {
		detail::row_popup("Events: " + deluge::base::text::int_text(events->events) + " of "
		                  + deluge::base::text::int_text(events->steps));
	}
}

/// @brief A note repeat turn or read: "Note repeats: N".
inline void show_note_repeats(const bind::RowEditRead<int32_t>& read) {
	if (const std::optional<int32_t> count = detail::said_error(read)) {
		detail::row_popup("Note repeats: " + deluge::base::text::int_text(*count));
	}
}

/// @return The row a pitch's press made, after saying the error making it ran into.
inline std::optional<project::NoteRowAddress> made_row(const bind::RowEditRead<project::NoteRowAddress>& read) {
	return detail::said_error(read);
}

} // namespace deluge::ui::scenes::services
