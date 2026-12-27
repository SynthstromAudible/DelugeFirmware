#pragma once

#include "definitions_cxx.hpp"
#include <algorithm>
#include <cstdint>

/// The arranger's loop (community feature): playback goes round between point A (start) and point B (end), in ticks.
/// As long as B hasn't been placed, it's at the end of the arrangement, wherever that currently is.
struct ArrangerLoop {
	/// From A up to, but not including, B.
	struct Region {
		int32_t start = 0;
		int32_t end = 0;

		[[nodiscard]] constexpr int32_t length() const { return end - start; }
		[[nodiscard]] constexpr bool isEmpty() const { return end <= start; }

		/// Whether a step of increment ticks which has just arrived at pos got to B. Playback that's beyond B already
		/// never does, so it carries on to the end of the arrangement.
		[[nodiscard]] constexpr bool isEndReached(int32_t pos, int32_t increment) const {
			return !isEmpty() && pos >= end && pos - increment < end;
		}

		/// Where a pos at or beyond B is, going round. Normally that's A exactly, but if B has been moved to just
		/// behind the play-head, this keeps it on the beat.
		[[nodiscard]] constexpr int32_t wrap(int32_t pos) const { return start + (pos - end) % length(); }
	};

	int32_t start = 0;
	int32_t end = 0; ///< 0 means it hasn't been placed.
	bool on = true;

	[[nodiscard]] constexpr Region getRegion(int32_t arrangementLength) const {
		return {.start = start, .end = (end > start) ? end : arrangementLength};
	}

	/// If this puts A at or after B, B moves along, and the loop keeps its length.
	constexpr void placeStart(int32_t pos, int32_t arrangementLength) {
		Region region = getRegion(arrangementLength);
		if (!region.isEmpty() && pos >= region.end) {
			if (pos > kMaxSequenceLength - region.length()) {
				return;
			}
			end = pos + region.length();
		}
		start = pos;
	}

	/// If this puts B at or before A, A moves along, and the loop keeps its length - as far as there's room before B.
	/// A loop that has no length yet gets newLength.
	constexpr void placeEnd(int32_t pos, int32_t newLength, int32_t arrangementLength) {
		if (pos > kMaxSequenceLength) {
			return;
		}
		if (pos <= start) {
			Region region = getRegion(arrangementLength);
			start = std::max<int32_t>(pos - (region.isEmpty() ? newLength : region.length()), 0);
		}
		end = pos;
	}

	/// Back to looping the whole arrangement.
	constexpr void resetPoints() {
		start = 0;
		end = 0;
	}
};
