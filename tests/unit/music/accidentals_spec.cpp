#include "music/accidentals.h"
#include "music/anchor_marker.h"
#include "music/musical_key.h"
#include "music/pitch_class_set.h"
#include "music/scale_change.h"
#include "music/scale_changes.h"
#include "music/scale_mapper.h"
#include "music/scales.h"
#include "music/spelling.h"
#include "support/scale_presets.h"

#include "mock_panic.h"

#include <cppspec.hpp>

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <vector>

using namespace deluge::music;

namespace {

struct SimNote {
	int32_t pitch;
	AnchorMarker marker;
	/// A note whose anchor is @p anchor_offset semitones away (0: no marker).
	SimNote(int32_t pitch_, int32_t anchor_offset = 0) : pitch(pitch_), marker(AnchorMarker::offset(anchor_offset)) {}
	SimNote(int32_t pitch_, AnchorMarker marker_) : pitch(pitch_), marker(marker_) {}
	bool operator<(const SimNote& o) const {
		return pitch != o.pitch ? pitch < o.pitch : marker.byte() < o.marker.byte();
	}
};

/// A clip's notes under a song key, with one persistent ScaleMapper as the song has, changed through the same
/// functions the song uses (scale_changes.h) and moved by destination().
struct SimSong {
	MusicalKey key;
	ScaleMapper mapper;
	std::vector<SimNote> notes;
	int pitch_preserving = 0; ///< How many scale changes left every note on its pitch

	SimSong(PitchClassSet scale, int16_t root, std::initializer_list<int32_t> pitches = {}) {
		key.modeNotes = scale;
		key.rootNote = root;
		for (int32_t p : pitches) {
			notes.emplace_back(p);
		}
	}

	void add(std::initializer_list<int32_t> pitches, int32_t transpose = 0) {
		for (int32_t p : pitches) {
			notes.emplace_back(p + transpose);
		}
	}

	/// Markers are chosen against the key as it will be after @p pending_transpose, which the caller applies after.
	void regroup(const ScaleChange& change, AccidentalHandling handling, int32_t pending_transpose = 0) {
		MusicalKey new_key = key;
		new_key.modeNotes = change.target;
		MusicalKey final_key = new_key;
		final_key.rootNote = static_cast<int16_t>(final_key.rootNote + pending_transpose);
		const SpelledKey old_spelling{key};
		const SpelledKey final_spelling{final_key};
		for (SimNote& n : notes) {
			const NoteDestination d = destination(n.pitch, n.marker, old_spelling, change, handling);
			n.pitch = d.pitch;
			n.marker = d.marker_under(final_spelling, pending_transpose);
		}
		key = new_key;
	}

	void transpose_in_key(int32_t offset) {
		const InKeyTranspose t = in_key_transpose(key.modeNotes, offset);
		regroup(t.change, AccidentalHandling::FollowAnchor, t.semitones);
		for (SimNote& n : notes) {
			n.pitch += t.semitones;
		}
		key.rootNote = static_cast<int16_t>(key.rootNote + t.semitones);
	}

	bool set_scale(PitchClassSet scale) {
		NotesInUse in_use;
		const SpelledKey spelled{key};
		for (const SimNote& n : notes) {
			const int32_t a = lineage_anchor(n.pitch, n.marker, spelled);
			if (is_in_key(key, a)) {
				in_use.anchors.add(static_cast<int8_t>(key.intervalOf(a)));
			}
			in_use.pitches.add(static_cast<int8_t>(key.intervalOf(n.pitch)));
		}
		const std::optional<ScaleChange> change = scale_change_to(key, scale, in_use, mapper);
		if (!change) {
			return false;
		}
		if (change->is_identity()) {
			pitch_preserving++;
		}
		regroup(*change, AccidentalHandling::FollowAnchor);
		return true;
	}

	void change_degree(uint8_t degree, int8_t by) {
		regroup(degree_change(key.modeNotes, degree, by), AccidentalHandling::KeepPitch);
	}

	[[nodiscard]] std::vector<SimNote> sorted() const {
		std::vector<SimNote> s = notes;
		std::sort(s.begin(), s.end());
		return s;
	}

	[[nodiscard]] std::vector<int32_t> pitches() const {
		std::vector<int32_t> p;
		for (const SimNote& n : sorted()) {
			p.push_back(n.pitch);
		}
		return p;
	}

	/// Whether every note's lineage anchor is in key: one that is not would be lost at the next change.
	[[nodiscard]] bool anchors_in_key() const {
		const SpelledKey spelled{key};
		return std::ranges::all_of(
		    notes, [&](const SimNote& n) { return is_in_key(key, lineage_anchor(n.pitch, n.marker, spelled)); });
	}

	/// The notes with every marker whose anchor is out of key dropped: such a marker does nothing.
	[[nodiscard]] std::vector<SimNote> effective() const {
		std::vector<SimNote> s = sorted();
		const SpelledKey spelled{key};
		for (SimNote& n : s) {
			if (!n.marker.is_derived() && !is_in_key(key, lineage_anchor(n.pitch, n.marker, spelled))) {
				n.marker = AnchorMarker::derived();
			}
		}
		std::sort(s.begin(), s.end());
		return s;
	}
};

/// How @p actual differs from @p expected, or empty.
std::string mismatch(const std::vector<SimNote>& expected, const std::vector<SimNote>& actual) {
	if (expected.size() != actual.size()) {
		return "expected " + std::to_string(expected.size()) + " notes, got " + std::to_string(actual.size());
	}
	for (size_t i = 0; i < expected.size(); i++) {
		if (expected[i].pitch != actual[i].pitch || expected[i].marker != actual[i].marker) {
			return "note " + std::to_string(i) + ": expected " + std::to_string(expected[i].pitch) + "/"
			       + std::to_string(expected[i].marker.byte()) + ", got " + std::to_string(actual[i].pitch) + "/"
			       + std::to_string(actual[i].marker.byte());
		}
	}
	return {};
}

std::string pitch_mismatch(const std::vector<int32_t>& expected, const std::vector<int32_t>& actual) {
	std::vector<SimNote> e;
	std::vector<SimNote> a;
	for (int32_t p : expected) {
		e.emplace_back(p);
	}
	for (int32_t p : actual) {
		a.emplace_back(p);
	}
	return mismatch(e, a);
}

const PitchClassSet kMajor{0, 2, 4, 5, 7, 9, 11};
const PitchClassSet kMinor{0, 2, 3, 5, 7, 8, 10};
const PitchClassSet kPentMinor{0, 3, 5, 7, 10};
constexpr std::initializer_list<int32_t> kAllDegrees = {60, 62, 64, 65, 67, 69, 71};

MusicalKey key_of(PitchClassSet scale, int16_t root = 0) {
	MusicalKey key;
	key.modeNotes = scale;
	key.rootNote = root;
	return key;
}

} // namespace

// Ported from main fdfa07dde's tests/unit/accidentals_tests.cpp (AccidentalsTest), case for case.
// clang-format off
describe accidentals("accidentals across scale changes", ${
	it("finds a note's lineage anchor from its marker, else from the key", _ {
		const SpelledKey c{key_of(kMajor)};
		expect(lineage_anchor(60, AnchorMarker::derived(), c)).to_equal(60);
		expect(lineage_anchor(61, AnchorMarker::derived(), c)).to_equal(60); // C major prefers sharps
		expect(lineage_anchor(63, AnchorMarker::offset(-1), c)).to_equal(62);
		expect(lineage_anchor(63, AnchorMarker::offset(1), c)).to_equal(64);
		const SpelledKey f{key_of(kMajor, 5)};
		expect(lineage_anchor(70, AnchorMarker::derived(), f)).to_equal(70); // Bb is in F major
		expect(lineage_anchor(71, AnchorMarker::derived(), f)).to_equal(72); // B isn't: flat key, anchor above
		expect(lineage_anchor(61, AnchorMarker::derived(), f)).to_equal(62);
	});

	it("marks a note only when the key cannot derive its anchor", _ {
		const SpelledKey c{key_of(kMajor)};
		expect(marker_for(61, 60, c).is_derived()).to_equal(true);
		expect(marker_for(60, 60, c).is_derived()).to_equal(true);
		const SpelledKey minor{key_of(kMinor)};
		expect(marker_for(63, 62, minor) == AnchorMarker::offset(-1)).to_equal(true); // Eb in C minor, off D
		expect(marker_for(69, 68, minor) == AnchorMarker::offset(-1)).to_equal(true); // A natural, off Ab
		expect(marker_for(0, 1000, c).is_derived()).to_equal(true);                    // too far to store
	});

	it("marks a self-anchored note, and reads self and tagged markers", _ {
		const SpelledKey minor_pent{key_of(kPentMinor)}; // flats: D (62) would derive Eb (63)
		expect(marker_for(62, 62, minor_pent).is_self()).to_equal(true);
		expect(marker_for(63, 63, minor_pent).is_derived()).to_equal(true); // in key: derivable
		expect(lineage_anchor(62, AnchorMarker::self(), minor_pent)).to_equal(62);
		expect(lineage_anchor(62, AnchorMarker::tagged(1, 0), minor_pent)).to_equal(62);
		expect(lineage_anchor(69, AnchorMarker::tagged(5, 1), minor_pent)).to_equal(70);
	});

	it("round-trips major to minor and back", _ {
		SimSong song(kMajor, 0, {60, 62, 63, 64, 70});
		const auto original = song.sorted();
		expect(song.set_scale(kMinor)).to_equal(true);
		expect(song.anchors_in_key()).to_equal(true);
		// D# hangs off D, which stays D, so it is now the in-scale Eb, marked; A# (off A) goes to A, off Ab
		expect(mismatch({{60, 0}, {62, 0}, {63, -1}, {63, 0}, {69, -1}}, song.sorted())).to_equal(std::string{});
		expect(song.set_scale(kMajor)).to_equal(true);
		expect(mismatch(original, song.sorted())).to_equal(std::string{});
	});

	it("cycles every preset scale, by degree, and back", _ {
		int applied = 0;
		int round_tripped = 0;
		for (int16_t root : {0, 5, 7, 66}) {
			for (auto pitches : {std::initializer_list<int32_t>{60, 62, 63, 64, 70},
			                     std::initializer_list<int32_t>{60, 61, 62, 64, 66, 67},
			                     std::initializer_list<int32_t>{60, 62, 64, 65, 67, 69, 71, 72, 73, 66}}) {
				SimSong song(kMajor, root);
				song.add(pitches, root);
				const auto original = song.sorted();
				for (const ScaleId s : built_in_scales().ids()) {
					const PitchClassSet steps = built_in_scales().get(s).steps;
					expect(song.set_scale(steps)).to_equal(true); // never refused
					applied++;
					expect(song.key.modeNotes).to_equal(steps);
					expect(song.notes.size()).to_equal(original.size());
				}
				expect(song.set_scale(kMajor)).to_equal(true);
				expect(song.pitch_preserving).to_equal(0);
				expect(mismatch(original, song.sorted())).to_equal(std::string{});
				round_tripped++;
			}
		}
		const auto presets = static_cast<int>(built_in_scales().size());
		expect(applied).to_equal(4 * 3 * presets);
		expect(round_tripped).to_equal(applied / presets);
	});

	it("chooses markers against the final key in an in-key transpose", _ {
		const PitchClassSet lydian{0, 2, 4, 6, 7, 9, 11};
		SimSong song(lydian, 5, {72});
		song.notes.emplace_back(71, 1);
		const auto original = song.sorted();
		song.transpose_in_key(1);
		expect(song.anchors_in_key()).to_equal(true);
		song.transpose_in_key(-1);
		expect(song.anchors_in_key()).to_equal(true);
		expect(mismatch(original, song.sorted())).to_equal(std::string{});
		expect(static_cast<int>(song.key.rootNote)).to_equal(5);
		expect(song.key.modeNotes == lydian).to_equal(true);

		song.transpose_in_key(-1);
		song.transpose_in_key(1);
		expect(mismatch(original, song.sorted())).to_equal(std::string{});
		for (int32_t step : {1, 3, -2, 5, -7, 2}) {
			song.transpose_in_key(step);
			expect(song.anchors_in_key()).to_equal(true);
		}
		for (int32_t step : {-2, 7, -5, 2, -3, -1}) {
			song.transpose_in_key(step);
		}
		expect(mismatch(original, song.sorted())).to_equal(std::string{});
	});

	it("goes to each preset scale from major and back", _ {
		for (const ScaleId s : built_in_scales().ids()) {
			SimSong song(kMajor, 0, {60, 62, 63, 64, 70});
			const auto original = song.sorted();
			expect(song.set_scale(built_in_scales().get(s).steps)).to_equal(true);
			expect(song.set_scale(kMajor)).to_equal(true);
			expect(mismatch(original, song.effective())).to_equal(std::string{});
		}
	});

	it("round-trips the pentatonic scales with accidentals in their gaps", _ {
		for (const PitchClassSet target : {PitchClassSet{0, 2, 4, 7, 9}, kPentMinor}) {
			SimSong song(kMajor, 0, {60, 61, 62, 63, 64, 67, 68, 69, 70});
			const auto original = song.sorted();
			expect(song.set_scale(target)).to_equal(true);
			expect(song.set_scale(kMajor)).to_equal(true);
			expect(mismatch(original, song.sorted())).to_equal(std::string{});
		}
	});

	it("round-trips from a pentatonic starting scale", _ {
		SimSong song(kPentMinor, 0, {60, 61, 62, 63, 65, 66, 67, 70, 71});
		const auto original = song.sorted();
		expect(song.set_scale(kMajor)).to_equal(true);
		expect(song.anchors_in_key()).to_equal(true);
		expect(song.set_scale(kPentMinor)).to_equal(true);
		expect(mismatch(original, song.sorted())).to_equal(std::string{});
	});

	it("keeps accidentals' pitch when a degree is sharpened, then flattened back", _ {
		SimSong song(kMajor, 0, {60, 62, 64, 65, 66, 67});
		const auto original = song.sorted();
		song.change_degree(3, 1);
		// The F row went to F#; the F# accidental keeps its pitch and remembers it hangs off F
		expect(mismatch({{60, 0}, {62, 0}, {64, 0}, {66, -1}, {66, 0}, {67, 0}}, song.sorted()))
		    .to_equal(std::string{});
		song.change_degree(3, -1);
		expect(mismatch(original, song.sorted())).to_equal(std::string{});
	});

	it("leaves other accidentals alone when a degree is sharpened", _ {
		SimSong song(kMajor, 0, {60, 61, 63, 65, 68, 70});
		const auto original = song.sorted();
		song.change_degree(4, 1); // G: no G rows here
		expect(mismatch({{60, 0}, {61, 0}, {63, 0}, {65, 0}, {68, -1}, {70, 0}}, song.sorted()))
		    .to_equal(std::string{});
		song.change_degree(4, -1);
		expect(mismatch(original, song.sorted())).to_equal(std::string{});
	});

	it("round-trips a flat key, and a sharp key flipping to a flat one", _ {
		SimSong song(kMajor, 5, {65, 66, 67, 69, 70, 71, 73});
		const auto original = song.sorted();
		expect(song.set_scale(kMinor)).to_equal(true);
		expect(song.anchors_in_key()).to_equal(true);
		expect(song.set_scale(kMajor)).to_equal(true);
		expect(mismatch(original, song.sorted())).to_equal(std::string{});

		SimSong c(kMajor, 0, {60, 61, 62, 63, 65, 66, 68, 70});
		const auto c_original = c.sorted();
		expect(c.set_scale(kMinor)).to_equal(true);
		expect(c.set_scale(kMajor)).to_equal(true);
		expect(mismatch(c_original, c.sorted())).to_equal(std::string{});
	});

	it("moves an accidental with its anchor", _ {
		SimSong song(kMajor, 0, {69, 70});
		expect(song.set_scale(kMinor)).to_equal(true);
		expect(mismatch({{68, 0}, {69, -1}}, song.sorted())).to_equal(std::string{});
	});

	it("maps every degree of major onto pentatonic minor, and back", _ {
		SimSong song(kMajor, 0, kAllDegrees);
		const auto original = song.sorted();
		expect(song.set_scale(kPentMinor)).to_equal(true);
		expect(song.pitch_preserving).to_equal(0);
		expect(song.key.modeNotes == kPentMinor).to_equal(true);
		expect(pitch_mismatch({60, 62, 63, 65, 67, 69, 70}, song.pitches())).to_equal(std::string{});
		expect(song.set_scale(kMajor)).to_equal(true);
		expect(song.key.modeNotes == kMajor).to_equal(true);
		expect(mismatch(original, song.sorted())).to_equal(std::string{});
	});

	it("maps major with accidentals onto pentatonic minor, and back", _ {
		SimSong song(kMajor, 0, kAllDegrees);
		song.add({61, 70});
		const auto original = song.sorted();
		expect(song.set_scale(kPentMinor)).to_equal(true);
		expect(mismatch({{60, 0},
		                 {61, -1},
		                 {62, AnchorMarker::tagged(1, 0)},
		                 {63, 0},
		                 {65, 0},
		                 {67, 0},
		                 {69, AnchorMarker::tagged(5, 0)},
		                 {70, AnchorMarker::tagged(5, -1)},
		                 {70, 0}},
		                song.sorted()))
		    .to_equal(std::string{});
		expect(song.set_scale(kMajor)).to_equal(true);
		expect(mismatch(original, song.sorted())).to_equal(std::string{});
	});

	it("maps pentatonic minor onto major by degree", _ {
		SimSong song(kPentMinor, 0, {60, 63, 65, 67, 70});
		expect(song.set_scale(kMajor)).to_equal(true);
		expect(pitch_mismatch({60, 64, 65, 67, 71}, song.pitches())).to_equal(std::string{});
		expect(song.pitch_preserving).to_equal(0);
	});

	it("round-trips major through hirajoshi and blues", _ {
		for (int16_t root : {0, 5, 66}) {
			SimSong song(kMajor, root);
			song.add(kAllDegrees, root);
			song.add({61, 70}, root);
			const auto original = song.sorted();
			expect(song.set_scale(deluge::test::preset_steps("hirajoshi"))).to_equal(true);
			expect(song.set_scale(deluge::test::preset_steps("blues"))).to_equal(true);
			expect(song.set_scale(kMajor)).to_equal(true);
			expect(mismatch(original, song.sorted())).to_equal(std::string{});
			expect(song.pitch_preserving).to_equal(0);
		}
	});

	it("restores every degree through several small scales", _ {
		for (int16_t root : {0, 5, 66}) {
			SimSong song(kMajor, root);
			song.add(kAllDegrees, root);
			const auto original = song.sorted();
			for (const PitchClassSet scale : {kPentMinor, deluge::test::preset_steps("hirajoshi"), deluge::test::preset_steps("blues"),
			                            deluge::test::preset_steps("wholeTone"), kPentMinor, kMajor}) {
				expect(song.set_scale(scale)).to_equal(true);
				expect(song.notes.size()).to_equal(kAllDegrees.size());
			}
			expect(mismatch(original, song.sorted())).to_equal(std::string{});
		}
	});

	it("restores pitches through several small scales from C", _ {
		SimSong song(kMajor, 0, kAllDegrees);
		const auto original = song.sorted();
		for (const PitchClassSet scale : {kPentMinor, deluge::test::preset_steps("hirajoshi"), deluge::test::preset_steps("blues"),
		                            deluge::test::preset_steps("wholeTone"), kPentMinor, kMajor}) {
			expect(song.set_scale(scale)).to_equal(true);
		}
		expect(mismatch(original, song.sorted())).to_equal(std::string{});
	});

	it("keeps a note's shape through an in-key transpose of a pentatonic", _ {
		SimSong song(kPentMinor, 0, {60, 63, 65, 67, 70});
		song.add({61});
		const auto original = song.sorted();
		song.transpose_in_key(2);
		song.transpose_in_key(-2);
		expect(mismatch(original, song.sorted())).to_equal(std::string{});
	});

	it("maps blues onto major by degree, b5 hanging off the 5th", _ {
		const PitchClassSet blues = deluge::test::preset_steps("blues");
		SimSong song(blues, 0, {60, 63, 65, 66, 67, 70});
		expect(song.set_scale(kMajor)).to_equal(true);
		expect(pitch_mismatch({60, 64, 65, 66, 67, 71}, song.pitches())).to_equal(std::string{});
		expect(song.sorted()[3].marker == AnchorMarker::offset(1)).to_equal(true);
		expect(song.set_scale(blues)).to_equal(true);
		expect(pitch_mismatch({60, 63, 65, 66, 67, 70}, song.pitches())).to_equal(std::string{});
	});

	it("round-trips major through blues, with and without accidentals", _ {
		const PitchClassSet blues = deluge::test::preset_steps("blues");
		for (int16_t root : {0, 5, 66}) {
			for (bool with_accidentals : {false, true}) {
				SimSong song(kMajor, root);
				song.add(kAllDegrees, root);
				if (with_accidentals) {
					song.add({66, 61, 70}, root);
				}
				const auto original = song.sorted();
				expect(song.set_scale(blues)).to_equal(true);
				expect(song.notes.size()).to_equal(original.size());
				expect(song.set_scale(kMajor)).to_equal(true);
				expect(mismatch(original, song.sorted())).to_equal(std::string{});
				expect(song.pitch_preserving).to_equal(0);
			}
		}
	});

	it("round-trips a full blues state through major", _ {
		const PitchClassSet blues = deluge::test::preset_steps("blues");
		for (int16_t root : {0, 5, 66}) {
			SimSong song(blues, root);
			song.add({60, 63, 65, 66, 67, 70}, root);
			const auto original = song.sorted();
			expect(song.set_scale(kMajor)).to_equal(true);
			expect(song.set_scale(blues)).to_equal(true);
			expect(mismatch(original, song.sorted())).to_equal(std::string{});
		}
	});

	it("maps a user scale of more than seven notes with the mapper, or keeps pitch when it cannot fit", _ {
		const PitchClassSet eight{0, 1, 2, 3, 4, 5, 7, 9};
		SimSong song(kMajor, 0, {60, 62, 64});
		expect(song.set_scale(eight)).to_equal(true);
		expect(song.key.modeNotes == eight).to_equal(true);
		const PitchClassSet three{0, 4, 7};
		SimSong crowded(kMajor, 0, kAllDegrees);
		expect(crowded.set_scale(eight)).to_equal(true);
		expect(crowded.set_scale(three)).to_equal(true);
		expect(crowded.pitch_preserving).to_equal(1); // seven degrees cannot fit three
	});
});
// clang-format on

CPPSPEC_SPEC(accidentals)
