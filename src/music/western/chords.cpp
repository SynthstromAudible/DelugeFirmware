module;

#include "base/panic.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <span>
#include <string_view>

module deluge.music;

namespace deluge::music::western {

namespace {

/// @brief Intervals above a chord's root, in semitones.
namespace interval {
inline constexpr int8_t kRoot = 0;
inline constexpr int8_t kMin2 = 1;
inline constexpr int8_t kMaj2 = 2;
inline constexpr int8_t kMin3 = 3;
inline constexpr int8_t kMaj3 = 4;
inline constexpr int8_t kP4 = 5;
inline constexpr int8_t kAug4 = 6;
inline constexpr int8_t kDim5 = 6;
inline constexpr int8_t kP5 = 7;
inline constexpr int8_t kAug5 = 8;
inline constexpr int8_t kMaj6 = 9;
inline constexpr int8_t kDim7 = 9;
inline constexpr int8_t kMin7 = 10;
inline constexpr int8_t kMaj7 = 11;
inline constexpr int8_t kOct = 12;
inline constexpr int8_t kMin9 = kMin2 + kOct;
inline constexpr int8_t kMaj9 = kMaj2 + kOct;
inline constexpr int8_t kP11 = kP4 + kOct;
inline constexpr int8_t kAug11 = kAug4 + kOct;
inline constexpr int8_t kMaj13 = kMaj6 + kOct;
} // namespace interval

using namespace interval;
/// A voicing's place that plays no note.
constexpr std::nullopt_t kNone = std::nullopt;

/// @brief A voicing playing @p notes in its first places, those after them playing none, named @p name.
constexpr ChordVoicing voicing(std::initializer_list<std::optional<int8_t>> notes, std::string_view name = {}) {
	ChordVoicing v{.offsets = {}, .name = name};
	std::ranges::copy(notes, v.offsets.begin());
	return v;
}

/// @brief The degrees @p notes name, as a `PitchClassSet`'s bits.
constexpr uint16_t degrees(std::initializer_list<int8_t> notes) {
	uint16_t bits = 0;
	for (const int8_t n : notes) {
		bits |= static_cast<uint16_t>(1u << n);
	}
	return bits;
}

/// The device image places this namespace's data in SDRAM (linker/sdram_sections.x matches its name): the keyboard
/// reads it when a pad is pressed or drawn, never the audio tier or an interrupt.
inline namespace menu_tables {

// A flat in a chord's name is the display font's flat sign, 0x81, its own literal so the digit after it is not read
// as more of the escape.

constexpr Chord kEmpty{
    .name = "",
    .interval_bits = degrees({kRoot}),
    .voicings = {{voicing({0, kNone, kNone, kNone, kNone, kNone, 0})}},
};
constexpr Chord kMajor{
    .name = "M",
    .interval_bits = degrees({kRoot, kMaj3, kP5}),
    .voicings = {{voicing({kRoot, kMaj3, kP5}), voicing({kRoot, kOct + kMaj3, kP5}),
                  voicing({kRoot, kOct + kMaj3, kP5, -kOct})}},
};
constexpr Chord kMinor{
    .name = "-",
    .interval_bits = degrees({kRoot, kMin3, kP5}),
    .voicings = {{voicing({kRoot, kMin3, kP5}), voicing({kRoot, kOct + kMin3, kP5}),
                  voicing({kRoot, kOct + kMin3, kP5, -kOct})}},
};
constexpr Chord kDim{
    .name = "DIM",
    .interval_bits = degrees({kRoot, kMin3, kDim5}),
    .voicings = {{voicing({kRoot, kMin3, kDim5}), voicing({kRoot, kOct + kMin3, kDim5}),
                  voicing({kRoot, kOct + kMin3, kDim5, -kOct})}},
};
constexpr Chord kFullDim{
    .name = "FULLDIM",
    .interval_bits = degrees({kRoot, kMin3, kDim5, kDim7}),
    .voicings = {{voicing({kRoot, kMin3, kDim5, kDim7})}},
};
constexpr Chord kAug{
    .name = "AUG",
    .interval_bits = degrees({kRoot, kMin3, kAug5}),
    .voicings = {{voicing({kRoot, kMin3, kAug5}), voicing({kRoot, kOct + kMin3, kAug5}),
                  voicing({kRoot, kOct + kMin3, kAug5, -kOct})}},
};
constexpr Chord kSus2{
    .name = "SUS2",
    .interval_bits = degrees({kRoot, kMaj2, kP5}),
    .voicings = {{voicing({kRoot, kMaj2, kP5}), voicing({kRoot, kMaj2 + kOct, kP5}),
                  voicing({kRoot, kMaj2 + kOct, kP5, -kOct})}},
};
constexpr Chord kSus4{
    .name = "SUS4",
    .interval_bits = degrees({kRoot, kP4, kP5}),
    .voicings = {{voicing({kRoot, kP4, kP5}), voicing({kRoot, kP4 + kOct, kP5}),
                  voicing({kRoot, kP4 + kOct, kP5, -kOct})}},
};
constexpr Chord k7{
    .name = "7",
    .interval_bits = degrees({kRoot, kMaj3, kP5, kMin7}),
    .voicings = {{voicing({kRoot, kMaj3, kP5, kMin7}), voicing({kRoot, kMaj3 + kOct, kP5, kMin7}),
                  voicing({kRoot, kMaj3 + kOct, kP5, kMin7 + kOct})}},
};
constexpr Chord k7Sus4{
    .name = "7SUS4",
    .interval_bits = degrees({kRoot, kP4, kP5, kMin7}),
    .voicings = {{voicing({kRoot, kP4, kP5, kMin7}), voicing({kRoot, kP4 + kOct, kP5, kMin7}),
                  voicing({kRoot, kP4 + kOct, kP5, kMin7 + kOct})}},
};
constexpr Chord k7Sus2{
    .name = "7SUS2",
    .interval_bits = degrees({kRoot, kMaj2, kP5, kMin7}),
    .voicings = {{voicing({kRoot, kMaj2, kP5, kMin7}), voicing({kRoot, kMaj2 + kOct, kP5, kMin7}),
                  voicing({kRoot, kMaj2 + kOct, kP5, kMin7 + kOct})}},
};
constexpr Chord kM7{
    .name = "M7",
    .interval_bits = degrees({kRoot, kMaj3, kP5, kMaj7}),
    .voicings = {{voicing({kRoot, kMaj3, kP5, kMaj7}), voicing({kRoot, kMaj3 + kOct, kP5, kMaj7}),
                  voicing({kRoot, kMaj3 + kOct, kP5, kMaj7 + kOct})}},
};
constexpr Chord kMinor7{
    .name = "-7",
    .interval_bits = degrees({kRoot, kMin3, kP5, kMin7}),
    .voicings = {{voicing({kRoot, kMin3, kP5, kMin7}), voicing({kRoot, kMin3 + kOct, kP5, kMin7}),
                  voicing({kRoot, kMin3 + kOct, kP5, kMin7 + kOct})}},
};
constexpr Chord kMinor2{
    .name = "-2",
    .interval_bits = degrees({kRoot, kMin3, kP5, kMaj2}),
    .voicings = {{voicing({kRoot, kMin3, kP5, kMaj2}), voicing({kRoot, kMin3 + kOct, kP5, kMaj2}),
                  voicing({kRoot, kMin3 + kOct, kP5 + kOct, kMaj2})}},
};
constexpr Chord kMinor4{
    .name = "-4",
    .interval_bits = degrees({kRoot, kMin3, kP5, kP4}),
    .voicings = {{voicing({kRoot, kMin3, kP5, kP4}), voicing({kRoot, kMin3 + kOct, kP5, kP4}),
                  voicing({kRoot, kMin3 + kOct, kP5 + kOct, kP4})}},
};
constexpr Chord kMinorMaj7{
    .name = "-M7",
    .interval_bits = degrees({kRoot, kMin3, kP5, kMaj7}),
    .voicings = {{voicing({kRoot, kMin3, kP5, kMaj7}), voicing({kRoot, kMin3 + kOct, kP5, kMaj7}),
                  voicing({kRoot, kMin3 + kOct, kP5, kMaj7 + kOct})}},
};
constexpr Chord kMinor7b5{
    .name = "-7\x81"
            "5",
    .interval_bits = degrees({kRoot, kMin3, kDim5, kMin7}),
    .voicings = {{voicing({kRoot, kMin3, kDim5, kMin7}), voicing({kRoot, kMin3 + kOct, kDim5, kMin7}),
                  voicing({kRoot, kMin3 + kOct, kDim5, kMin7 + kOct})}},
};
constexpr Chord kMinor9b5{
    .name = "-9\x81"
            "5",
    .interval_bits = degrees({kRoot, kMin3, kDim5, kMin7, kMaj2}),
    .voicings = {{voicing({kRoot, kMin3, kDim5, kMin7, kMaj9})}},
};
constexpr Chord kMinor7b5b9{
    .name = "-7\x81"
            "5\x81"
            "9",
    .interval_bits = degrees({kRoot, kMin3, kDim5, kMin7, kMin2}),
    .voicings = {{voicing({kRoot, kMin3, kDim5, kMin7, kMin9})}},
};
constexpr Chord k9{
    .name = "9",
    .interval_bits = degrees({kRoot, kMaj3, kP5, kMin7, kMaj2}),
    .voicings = {{voicing({kRoot, kMaj3, kP5, kMin7, kMaj9}), voicing({kRoot, kMaj3 + kOct, kP5, kMin7, kMaj9}),
                  voicing({kRoot, kMaj3 + kOct, kP5, kMin7 + kOct, kMaj9})}},
};
constexpr Chord kM9{
    .name = "M9",
    .interval_bits = degrees({kRoot, kMaj3, kP5, kMaj7, kMaj2}),
    .voicings = {{voicing({kRoot, kMaj3, kP5, kMaj7, kMaj9}), voicing({kRoot, kMaj3 + kOct, kP5, kMaj7, kMaj9}),
                  voicing({kRoot, kMaj3 + kOct, kP5, kMaj7 + kOct, kMaj9})}},
};
constexpr Chord kMinor9{
    .name = "-9",
    .interval_bits = degrees({kRoot, kMin3, kP5, kMin7, kMaj2}),
    .voicings = {{voicing({kRoot, kMin3, kP5, kMin7, kMaj9}), voicing({kRoot, kMin3 + kOct, kP5, kMin7, kMaj9}),
                  voicing({kRoot, kMin3 + kOct, kP5, kMin7 + kOct, kMaj9})}},
};
constexpr Chord k11{
    .name = "11",
    .interval_bits = degrees({kRoot, kMaj3, kP5, kMin7, kMaj2, kP4}),
    .voicings = {{voicing({kRoot, kMaj3, kP5, kMin7, kMaj9, kP11}),
                  voicing({kRoot, kMaj3 + kOct, kP5, kMin7, kMaj9, kP11}),
                  voicing({kRoot, kMaj3 + kOct, kP5, kMin7 + kOct, kMaj9, kP11})}},
};
constexpr Chord kM11{
    .name = "M11",
    .interval_bits = degrees({kRoot, kMaj3, kP5, kMaj7, kMaj2, kP4}),
    .voicings = {{voicing({kRoot, kMaj3, kP5, kMaj7, kMaj9, kP11}),
                  voicing({kRoot, kMaj3 + kOct, kP5, kMaj7, kMaj9, kP11}),
                  voicing({kRoot, kMaj3 + kOct, kP5, kMaj7 + kOct, kMaj9, kP11})}},
};
constexpr Chord kMinor11{
    .name = "-11",
    .interval_bits = degrees({kRoot, kMin3, kP5, kMin7, kMaj2, kP4}),
    .voicings = {{voicing({kRoot, kMin3, kP5, kMin7, kMaj9, kP11}),
                  voicing({kRoot, kP4, kMin7, kMin3 + kOct, kP5 + kOct}, "SO WHAT"),
                  voicing({kRoot, kMin3 + kOct, kP5, kMin7, kMaj9, kP11}),
                  voicing({kRoot, kMin3 + kOct, kP5, kMin7 + kOct, kMaj9, kP11})}},
};
// The 11th is often left out of 13th chords, where it clashes with the major 3rd (or played sharp).
constexpr Chord k13{
    .name = "13",
    .interval_bits = degrees({kRoot, kMaj3, kP5, kMin7, kMaj2, kMaj6}),
    .voicings = {{voicing({kRoot, kMaj3, kP5, kMin7, kMaj9, kMaj13}),
                  voicing({kRoot, kMaj3 + kOct, kP5, kMin7, kMaj9, kMaj13}),
                  voicing({kRoot, kMaj3 + kOct, kP5, kMin7 + kOct, kMaj9, kMaj13})}},
};
constexpr Chord kM13{
    .name = "M13",
    .interval_bits = degrees({kRoot, kMaj3, kP5, kMaj7, kMaj2, kMaj6}),
    .voicings = {{voicing({kRoot, kMaj3, kP5, kMaj7, kMaj9, kMaj13}),
                  voicing({kRoot, kMaj3 + kOct, kP5, kMaj7, kMaj9, kMaj13}),
                  voicing({kRoot, kMaj3 + kOct, kP5, kMaj7 + kOct, kMaj9, kMaj13})}},
};
constexpr Chord kM13Sharp11{
    .name = "M13#11",
    .interval_bits = degrees({kRoot, kMaj3, kP5, kMaj7, kMaj2, kMaj6, kAug4}),
    .voicings = {{voicing({kRoot, kMaj3, kP5, kMaj7, kMaj9, kMaj13, kAug11}),
                  voicing({kRoot, kMaj3 + kOct, kP5, kMaj7, kMaj9, kMaj13, kAug11}),
                  voicing({kRoot, kMaj3 + kOct, kP5, kMaj7 + kOct, kMaj9, kMaj13, kAug11})}},
};
constexpr Chord kMinor13{
    .name = "-13",
    .interval_bits = degrees({kRoot, kMin3, kP5, kMin7, kMaj2, kP4, kMaj6}),
    .voicings = {{voicing({kRoot, kMin3, kP5, kMin7, kMaj9, kP11, kMaj13}),
                  voicing({kRoot, kMin3 + kOct, kP5, kMin7, kMaj9, kP11, kMaj13}),
                  voicing({kRoot, kMin3 + kOct, kP5, kMin7 + kOct, kMaj9, kP11, kMaj13})}},
};
constexpr Chord k6{
    .name = "6",
    .interval_bits = degrees({kRoot, kMaj3, kP5, kMaj6}),
    .voicings = {{voicing({kRoot, kMaj3, kP5, kMaj6})}},
};
constexpr Chord k2{
    .name = "2",
    .interval_bits = degrees({kRoot, kMaj3, kP5, kMaj2}),
    .voicings = {{voicing({kRoot, kMaj3 - kOct, kP5, kMaj2}, "Open Mu"), voicing({kRoot, kMaj3, kP5, kMaj2}, "Mu")}},
};
constexpr Chord k69{
    .name = "69",
    .interval_bits = degrees({kRoot, kMaj3, kP5, kMaj6, kMaj2}),
    .voicings = {{voicing({kRoot, kMaj3, kP5, kMaj6, kMaj9})}},
};
constexpr Chord kMinor6{
    .name = "-6",
    .interval_bits = degrees({kRoot, kMin3, kP5, kMaj6}),
    .voicings = {{voicing({kRoot, kMin3, kP5, kMaj6})}},
};

constexpr std::array<Chord, kChordLibrarySize> kLibrary{
    kEmpty,      kMajor,  kMinor,  k6,      k2,   k69,      kSus2,    kSus4,   k7,         k7Sus4,      k7Sus2,
    kM7,         kMinor7, kMinor2, kMinor4, kDim, kFullDim, kAug,     kMinor6, kMinorMaj7, kMinor7b5,   kMinor9b5,
    kMinor7b5b9, k9,      kM9,     kMinor9, k11,  kM11,     kMinor11, k13,     kM13,       kM13Sharp11, kMinor13,
};

constexpr std::array<Chord, kChordsPerQuality> kMajorChords{kMajor, kM7,  k6,    k2,    k69,
                                                            kM9,    kM13, kSus4, kSus2, kM13Sharp11};
constexpr std::array<Chord, kChordsPerQuality> kMinorChords{kMinor,  kMinor7, kMinor4, kMinor11, kMinor6,
                                                            kMinor2, kEmpty,  kEmpty,  kEmpty,   kEmpty};
constexpr std::array<Chord, kChordsPerQuality> kDominantChords{kMajor, k7,  k69, k9,     k7Sus4,
                                                               k7Sus2, k11, k13, kEmpty, kEmpty};
constexpr std::array<Chord, kChordsPerQuality> kDiminishedChords{kDim,   kMinor7b5, kMinor7b5b9, kEmpty, kEmpty,
                                                                 kEmpty, kEmpty,    kEmpty,      kEmpty, kEmpty};
constexpr std::array<Chord, kChordsPerQuality> kAugmentedChords{kAug,   kEmpty, kEmpty, kEmpty, kEmpty,
                                                                kEmpty, kEmpty, kEmpty, kEmpty, kEmpty};
constexpr std::array<Chord, kChordsPerQuality> kOtherChords{kSus2,  kSus4,  kEmpty, kEmpty, kEmpty,
                                                            kEmpty, kEmpty, kEmpty, kEmpty, kEmpty};

} // namespace menu_tables

} // namespace

ChordQuality chord_quality(PitchClassSet notes) {
	if (notes.count() < 3) {
		return ChordQuality::Other;
	}
	if (notes.contains(kMaj3) && notes.contains(kP5)) {
		return notes.contains(kMin7) ? ChordQuality::Dominant : ChordQuality::Major;
	}
	if (notes.contains(kMin3) && notes.contains(kP5)) {
		return ChordQuality::Minor;
	}
	if (notes.contains(kMin3) && notes.contains(kDim5)) {
		return ChordQuality::Diminished;
	}
	if (notes.contains(kMaj3) && notes.contains(kAug5)) {
		return ChordQuality::Augmented;
	}
	return ChordQuality::Other;
}

std::span<const Chord, kChordLibrarySize> chord_library() {
	return kLibrary;
}

std::span<const Chord, kChordsPerQuality> chords_of(ChordQuality quality) {
	switch (quality) {
	case ChordQuality::Major:
		return kMajorChords;
	case ChordQuality::Minor:
		return kMinorChords;
	case ChordQuality::Dominant:
		return kDominantChords;
	case ChordQuality::Diminished:
		return kDiminishedChords;
	case ChordQuality::Augmented:
		return kAugmentedChords;
	case ChordQuality::Other:
		break;
	}
	return kOtherChords;
}

const ChordVoicing& chord_voicing(const Chord& chord, int8_t offset) {
	if (offset <= 0) {
		return chord.voicings[0];
	}
	// A voicing past the chord's last is its last; an empty one falls back to the one before.
	for (int32_t v = std::min<int32_t>(offset, kChordVoicings - 1); v >= 0; v--) {
		if (!chord.voicings[v].empty()) {
			return chord.voicings[v];
		}
	}
	return kEmpty.voicings[0];
}

} // namespace deluge::music::western
