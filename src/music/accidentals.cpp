module;

#include "base/panic.h"

#include <algorithm>
#include <array>
#include <bit>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>
#include <variant>

module deluge.music;

namespace deluge::music {

int32_t lineage_anchor(int32_t pitch, AnchorMarker marker, const western::SpelledKey& key) {
	if (!marker.is_derived()) {
		return pitch + marker.semitones_to_anchor();
	}
	return key.display_anchor(pitch);
}

AnchorMarker marker_for(int32_t pitch, int32_t anchor, const western::SpelledKey& new_key) {
	if (anchor == new_key.display_anchor(pitch)) {
		return AnchorMarker::derived();
	}
	if (anchor == pitch) {
		return AnchorMarker::self();
	}
	return AnchorMarker::offset(anchor - pitch); // derived if it does not fit
}

namespace {

/// Every note moves with its anchor's degree letter.
NoteDestination by_letter(int32_t pitch, AnchorMarker marker, const western::SpelledKey& old_key,
                          const western::LetterMapping& mapping) {
	const int32_t anchor = lineage_anchor(pitch, marker, old_key);
	const uint8_t anchor_interval = old_key.key.interval_of(anchor);

	// The anchor's letter, and the interval its shift is measured from. An anchor which is a note of the source scale
	// (or a kept one, remembering its letter) is measured from itself; any other is an alteration of the major
	// scale's note of the letter it is spelled with, and is measured from that.
	const bool remembers_letter = marker.is_tagged();
	const std::optional<uint8_t> source_letter = mapping.source_letter[anchor_interval];
	const bool has_own_letter = remembers_letter || source_letter.has_value();
	uint8_t letter = 0;
	int32_t reference = anchor_interval;
	if (remembers_letter) {
		letter = static_cast<uint8_t>(marker.letter());
	}
	else if (source_letter) {
		letter = *source_letter;
	}
	else {
		letter = spell_letter(anchor_interval, mapping.source_spelling);
		reference = western::major_note(letter);
	}

	const std::optional<uint8_t> primary = mapping.target_primary[letter];
	const std::optional<uint8_t> second = mapping.target_second[letter];
	if (!primary) {
		// No such degree in the new scale: keep the pitch. The anchor remembers its letter so that it finds its degree
		// again, even if it sits on another degree's pitch meanwhile.
		return {.pitch = pitch,
		        .anchor = anchor,
		        .forced_marker =
		            has_own_letter ? AnchorMarker::tagged(letter, anchor - pitch) : AnchorMarker::derived()};
	}

	const bool is_source_scale_note = has_own_letter && !remembers_letter;
	int32_t target = *primary;
	int32_t anchor_base = anchor;
	if (second) {
		// Two notes on this letter. A note of the source scale takes the one whose offset from the target's primary is
		// nearest its own offset from the source's primary (the 5th goes to the 5th, a b5 that was a second note on
		// the letter goes to the target's second note), the primary if equally near. Others, and notes remembering a
		// letter, take the one nearest their pitch.
		if (is_source_scale_note) {
			const int32_t offset_from_primary = anchor_interval - mapping.source_primary[letter].value_or(0);
			target =
			    std::abs(*second - *primary - offset_from_primary) < std::abs(offset_from_primary) ? *second : *primary;
		}
		else {
			target = std::abs(*second - anchor_interval) < std::abs(*primary - anchor_interval) ? *second : *primary;
		}
	}
	else if (is_source_scale_note) {
		// One note: a note which was a second one on its letter keeps its offset from the primary, so it moves by the
		// primary's shift and hangs off where the primary goes
		reference = mapping.source_primary[letter].value_or(anchor_interval);
		anchor_base = anchor + (reference - anchor_interval);
	}

	const int32_t shift = target - reference;
	const int32_t new_pitch = pitch + shift;
	int32_t new_anchor = anchor_base + shift;
	if (second && target == *primary && pitch != anchor && new_pitch - new_anchor == *second - *primary) {
		// Hanging off the primary from exactly where the second note is: it is the second note itself
		new_anchor = new_pitch;
	}
	return {.pitch = new_pitch, .anchor = new_anchor};
}

/// Nothing moves; only the scale around the notes changes.
NoteDestination keeping_pitch(int32_t pitch, AnchorMarker marker, const western::SpelledKey& old_key,
                              PitchClassSet target_scale) {
	// A marked note keeps its marker, as the anchor it names is the one it hangs off.
	if (!marker.is_derived()) {
		return {.pitch = pitch, .anchor = lineage_anchor(pitch, marker, old_key)};
	}
	// An unmarked accidental which is still one in the new key keeps hanging off its anchor if the new key has that
	// too. One that is in the new key now is just a note of it, and one whose anchor is not in it had that anchor
	// derived for the old key only: both are their own anchor, to be derived again. Notes that were in key hang off
	// themselves, so those which land outside the new key come back to it unmarked.
	const int32_t derived_anchor = old_key.display_anchor(pitch);
	const bool anchor_stays = derived_anchor != pitch
	                          && !target_scale.contains(static_cast<int8_t>(old_key.key.interval_of(pitch)))
	                          && target_scale.contains(static_cast<int8_t>(old_key.key.interval_of(derived_anchor)));
	return {.pitch = pitch, .anchor = anchor_stays ? derived_anchor : pitch};
}

/// Each degree of the old key shifts by its offset in steps.
NoteDestination by_degree(int32_t pitch, AnchorMarker marker, const western::SpelledKey& old_key,
                          const ScaleChange& change, AccidentalHandling handling) {
	const Key& key = old_key.key;
	int32_t anchor = lineage_anchor(pitch, marker, old_key);

	const bool is_own_in_key_anchor = anchor == pitch && western::is_in_key(key, pitch);
	if (!is_own_in_key_anchor) {
		if (handling == AccidentalHandling::KeepPitch) {
			// Keeps its pitch; the anchor is remembered even if no longer in the key (see the file comment)
			return {.pitch = pitch, .anchor = anchor};
		}
		if (!marker.is_derived() && !western::is_in_key(key, anchor)) {
			// A stale marker (its anchor is no longer in the key): ignore it and derive from the pitch
			anchor = old_key.display_anchor(pitch);
		}
	}
	const std::optional<uint8_t> degree = key.degree_of(anchor);
	if (!degree) {
		return {.pitch = pitch, .anchor = pitch}; // no anchor to follow
	}
	const int32_t new_anchor = anchor + change.offset(*degree);
	return {.pitch = new_anchor + (pitch - anchor), .anchor = new_anchor};
}

} // namespace

NoteDestination destination(int32_t pitch, AnchorMarker marker, const western::SpelledKey& old_key,
                            const ScaleChange& change, AccidentalHandling handling) {
	if (change.letter_mapping()) {
		return by_letter(pitch, marker, old_key, *change.letter_mapping());
	}
	if (change.is_identity()) {
		return keeping_pitch(pitch, marker, old_key, change.target());
	}
	return by_degree(pitch, marker, old_key, change, handling);
}

} // namespace deluge::music
