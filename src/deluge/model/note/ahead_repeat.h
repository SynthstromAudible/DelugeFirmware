#pragma once

#include "project/note_sequence.h"
#include "project/sequence_direction.h"

import std.compat;

namespace deluge::model {

/// @brief The repeat of its source a take's row holds past its length, written ahead of the render while the
///        arrangement records it (model/channel/take_repeats.h): the drain appends it and takes it back, and the
///        render, reaching the row's loop end, only grows the length when it is there.
struct AheadRepeat {
	AheadRepeat() = default;
	/// A copy holds no repeat: a row copied is not the take's.
	AheadRepeat(const AheadRepeat& /*other*/) {}
	AheadRepeat& operator=(const AheadRepeat& /*other*/) { return *this = AheadRepeat{}; }
	/// A row moved within its vector, with the render held off, keeps its repeat.
	AheadRepeat(AheadRepeat&& other) noexcept { *this = std::move(other); }
	AheadRepeat& operator=(AheadRepeat&& other) noexcept {
		at.store(other.at.load(std::memory_order_relaxed), std::memory_order_relaxed);
		edited_pos = other.edited_pos;
		edited_length = other.edited_length;
		source = std::move(other.source);
		source_length = other.source_length;
		direction = other.direction;
		known = other.known;
		kept = other.kept;
		return *this;
	}

	/// @brief [interaction] Lets go of the repeat: the row holds none.
	void clear() {
		at.store(kNone, std::memory_order_relaxed);
		edited_pos = kNone;
		source = project::NoteSequence{};
		known = false;
		kept = false;
	}

	static constexpr int32_t kNone = -1;

	/// [interaction] set, [render] read: the row length the repeat was appended at, or kNone.
	std::atomic<int32_t> at{kNone};
	/// [interaction] The note before `at` the append lengthened or cut (a drone, a pingpong's wrapped note), by its
	/// position, or kNone; and its length before.
	int32_t edited_pos{kNone};
	int32_t edited_length{0};
	/// [interaction] What the repeat was appended from: the source row's notes (sharing its chunks), its length and its
	/// direction. Unknown (a repeat the render's clone appended) until the drain compares it.
	project::NoteSequence source;
	int32_t source_length{0};
	project::SequenceDirection direction{project::SequenceDirection::FORWARD};
	bool known{false};
	/// [interaction] The drain's last walk kept this repeat: a held repeat the walk no longer reaches (its source row
	/// gone) is taken back.
	bool kept{false};
};

} // namespace deluge::model
