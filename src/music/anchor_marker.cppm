module;

#include <cstdint>
#include <limits>

export module deluge.music:anchor_marker;

export namespace deluge::music {

/// @brief What a note remembers about the in-key note it hangs off (its lineage anchor), in one byte.
///
/// Most notes store nothing (derived): their anchor is worked out from the key (`accidental_anchor`). A scale change
/// that squeezes an accidental onto a scale note marks it, so reversing the change brings the accidental back:
/// - self: the note is its own anchor although the key would derive another;
/// - tagged: the anchor is a few semitones away and has a given degree letter (0..6) in the key it came from;
/// - a plain offset: the anchor is that many semitones away.
///
/// The byte is the song file's `noteAnchors` encoding (main #5345), so its layout never changes: self is INT8_MIN,
/// then 7 letters × kTagSpan tagged values, then plain offsets up to INT8_MAX; 0 is derived.
class AnchorMarker {
public:
	/// The largest distance, either way, a tagged marker holds.
	static constexpr int32_t kMaxTaggedOffset = 4;

	constexpr AnchorMarker() = default;

	/// @return The marker that stores nothing: the anchor is derived from the key.
	[[nodiscard]] static constexpr AnchorMarker derived() { return AnchorMarker{}; }
	/// @return The marker of a note that is its own anchor.
	[[nodiscard]] static constexpr AnchorMarker self() { return AnchorMarker{kSelf}; }
	/// @param semitones From the note to its anchor.
	/// @return A plain offset; derived() when @p semitones is 0 or does not fit.
	[[nodiscard]] static constexpr AnchorMarker offset(int32_t semitones) {
		if (semitones < kLowestPlainOffset || semitones > std::numeric_limits<int8_t>::max()) {
			return derived();
		}
		return AnchorMarker{static_cast<int8_t>(semitones)};
	}
	/// @param letter    The anchor's degree letter, 0..6.
	/// @param semitones From the note to its anchor.
	/// @return A tagged marker; derived() when @p letter is not 0..6 or |@p semitones| > kMaxTaggedOffset.
	[[nodiscard]] static constexpr AnchorMarker tagged(int32_t letter, int32_t semitones) {
		if (letter < 0 || letter > 6 || semitones < -kMaxTaggedOffset || semitones > kMaxTaggedOffset) {
			return derived();
		}
		return AnchorMarker{static_cast<int8_t>(kTagBase + letter * kTagSpan + semitones + kMaxTaggedOffset)};
	}
	/// @return The marker a stored byte holds.
	[[nodiscard]] static constexpr AnchorMarker from_byte(int8_t stored) { return AnchorMarker{stored}; }

	/// @return The byte a song file stores.
	[[nodiscard]] constexpr int8_t byte() const { return raw_; }
	[[nodiscard]] constexpr bool is_derived() const { return raw_ == 0; }
	[[nodiscard]] constexpr bool is_self() const { return raw_ == kSelf; }
	[[nodiscard]] constexpr bool is_tagged() const { return raw_ >= kTagBase && raw_ < kLowestPlainOffset; }
	/// @return A tagged marker's degree letter, 0..6. Meaningless for any other marker.
	[[nodiscard]] constexpr int32_t letter() const { return (raw_ - kTagBase) / kTagSpan; }
	/// @return Semitones from the note to its anchor. Meaningless for derived(), which stores none.
	[[nodiscard]] constexpr int32_t semitones_to_anchor() const {
		if (is_self()) {
			return 0;
		}
		if (is_tagged()) {
			return (raw_ - kTagBase) % kTagSpan - kMaxTaggedOffset;
		}
		return raw_;
	}

	constexpr bool operator==(const AnchorMarker&) const = default;

private:
	static constexpr int8_t kSelf = std::numeric_limits<int8_t>::min();
	static constexpr int8_t kTagBase = kSelf + 1;
	static constexpr int32_t kTagSpan = 2 * kMaxTaggedOffset + 1;
	static constexpr int8_t kLowestPlainOffset = kTagBase + 7 * kTagSpan;

	constexpr explicit AnchorMarker(int8_t raw) : raw_(raw) {}

	int8_t raw_ = 0;
};

static_assert(sizeof(AnchorMarker) == 1);

} // namespace deluge::music
