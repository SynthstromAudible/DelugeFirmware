#include "gui/ui/load/next_song.h"

NextSong::NextSong(std::string_view current, int8_t direction, bool (*before)(std::string_view, std::string_view))
    : current_(current), direction_(direction), before_(before) {
}

void NextSong::observe(std::string_view name) {
	const bool forward = direction_ > 0;
	// Strictly past the current one, the way the move goes; the current song itself is never picked.
	const bool past = forward ? before_(current_, name) : before_(name, current_);
	if (past && (!nearest_.has_value() || (forward ? before_(name, *nearest_) : before_(*nearest_, name)))) {
		nearest_ = std::string{name};
	}
	const bool same = !before_(current_, name) && !before_(name, current_);
	if (same) {
		self_ = std::string{name};
	}
	else if (!end_.has_value() || (forward ? before_(name, *end_) : before_(*end_, name))) {
		end_ = std::string{name};
	}
}

std::optional<std::string> NextSong::pick() const {
	if (nearest_.has_value()) {
		return nearest_;
	}
	return end_.has_value() ? end_ : self_;
}
