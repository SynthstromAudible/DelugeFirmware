/*
 * Copyright © 2024 Synthstrom Audible Limited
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

#include "util/render_model_writes.h"

class Output;

namespace deluge::bridge {

/// @brief The head of a song's output list. Each read of it counts when the caller is on the render tier
///        (deluge::RenderReads::outputs): every walk of the list starts with one, so the count is the render's walks.
///        A relink takes the head's slot (link()), which reads nothing.
class OutputHead {
public:
	OutputHead() = default;
	/// @brief Sets the head: a write, not a read.
	OutputHead& operator=(Output* head) noexcept {
		head_ = head;
		return *this;
	}
	/// @brief The first output: a read.
	operator Output*() const noexcept { // NOLINT(google-explicit-constructor): the head reads as the pointer it holds
		note_output_list_read();
		return head_;
	}
	/// @brief The first output, named: a read (for a braced list beside the parked list's head(), which no conversion
	///        reaches).
	[[nodiscard]] Output* head() const noexcept {
		note_output_list_read();
		return head_;
	}
	/// @brief The first output's members: a read.
	Output* operator->() const noexcept {
		note_output_list_read();
		return head_;
	}
	/// @brief The head's slot, for relinking the list: not a read.
	[[nodiscard]] Output** link() noexcept { return &head_; }

private:
	Output* head_{nullptr};
};

/// @brief A song's outputs: the head of the intrusive output list. The outputs off it are the song's pool
///        (SongLive::parked).
struct MediaPool {
	OutputHead first_output;
};

} // namespace deluge::bridge
