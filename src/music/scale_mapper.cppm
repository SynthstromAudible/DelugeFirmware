module;

#include <array>
#include <optional>

export module deluge.music:scale_mapper;

import :pitch_class_set;
import :scale_change;

export namespace deluge::music {

/// @brief Maps the notes in use across a run of scale changes, so that as long as no new notes are added every
///        change can be undone by changing back.
///
/// Between scales of different sizes the mapper passes through a transition scale of each size in between, which it
/// remembers for the next change: changing back retraces them.
class ScaleMapper {
public:
	/// @brief The change that takes @p notes, the notes in use, from scale @p from to scale @p to.
	/// @return The change, or nothing when it cannot be made: @p notes do not fit @p to, or are not all in @p from
	///         (SM01), or the transition scales stop changing size (SM02). Each also freezes.
	[[nodiscard]] std::optional<ScaleChange> change(PitchClassSet notes, PitchClassSet from, PitchClassSet to);

private:
	/// @brief The transition scale remembered for @p from's size, which becomes @p from when there is none.
	PitchClassSet initial_transition_scale(PitchClassSet from);
	/// @brief The steps each degree of @p from moves to land on the same degree of @p initial.
	[[nodiscard]] static ScaleChange::Offsets initial_offsets(PitchClassSet from, PitchClassSet initial);
	/// @brief Forgets every transition scale but @p initial.
	void flush_transition_scales(PitchClassSet initial);
	/// @brief @p offsets with each degree of @p initial that @p transition holds moved on to @p to's same degree.
	[[nodiscard]] static ScaleChange::Offsets final_offsets(ScaleChange::Offsets offsets, PitchClassSet initial,
	                                                        PitchClassSet transition, PitchClassSet to);
	/// @brief The transition scale one note nearer @p to's size than @p transition, keeping @p notes.
	PitchClassSet next_transition_scale(PitchClassSet notes, PitchClassSet transition, PitchClassSet to);

	/// The notes in use after the last change, in its transition scale.
	PitchClassSet last_transition_notes_;
	/// The transition scale of each size (count of notes, 1 to kSize; 12-note scales hold bent notes); size 0 unused.
	std::array<PitchClassSet, PitchClassSet::kSize + 1> transition_scales_{};
};

} // namespace deluge::music
