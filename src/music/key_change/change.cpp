module;

module deluge.music.key_change;
import std.compat;

namespace deluge::music {

std::optional<KeyChange> scale_change_to(const Key& key, PitchClassSet target, NotesInUse in_use, ScaleMapper& mapper) {
	target.add(0);
	if (std::optional<western::LetterChange> by_letter = western::letter_change(key, target)) {
		return *by_letter;
	}
	// Always count the root as present, so that cycling scales never moves it. The actual notes are used, never the
	// whole scale, so that changes stay reversible across sizes.
	in_use.anchors.add(0);
	const bool nothing_needs_to_move = in_use.pitches.is_subset_of(target) && in_use.pitches.count() > key.mode.count();
	if (nothing_needs_to_move || in_use.anchors.scale_size() > target.scale_size()) {
		return ScaleChange{key.mode, target};
	}
	if (std::optional<ScaleChange> by_degree = mapper.change(in_use.anchors, key.mode, target)) {
		return *by_degree;
	}
	return std::nullopt;
}

} // namespace deluge::music
