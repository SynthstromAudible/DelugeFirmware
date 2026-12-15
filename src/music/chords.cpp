#include "music/chords.h"

#include <algorithm>
#include <initializer_list>

namespace deluge::music {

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
constexpr int8_t X = kNoChordNote;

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

constexpr Chord kEmpty{"", degrees({kRoot}), {{{{0, X, X, X, X, X, 0}}}}};
constexpr Chord kMajor{"M",
                       degrees({kRoot, kMaj3, kP5}),
                       {{{{kRoot, kMaj3, kP5, X, X, X, X}},
                         {{kRoot, kOct + kMaj3, kP5, X, X, X, X}},
                         {{kRoot, kOct + kMaj3, kP5, -kOct, X, X, X}}}}};
constexpr Chord kMinor{"-",
                       degrees({kRoot, kMin3, kP5}),
                       {{{{kRoot, kMin3, kP5, X, X, X, X}},
                         {{kRoot, kOct + kMin3, kP5, X, X, X, X}},
                         {{kRoot, kOct + kMin3, kP5, -kOct, X, X, X}}}}};
constexpr Chord kDim{"DIM",
                     degrees({kRoot, kMin3, kDim5}),
                     {{{{kRoot, kMin3, kDim5, X, X, X, X}},
                       {{kRoot, kOct + kMin3, kDim5, X, X, X, X}},
                       {{kRoot, kOct + kMin3, kDim5, -kOct, X, X, X}}}}};
constexpr Chord kFullDim{"FULLDIM", degrees({kRoot, kMin3, kDim5, kDim7}), {{{{kRoot, kMin3, kDim5, kDim7, X, X, X}}}}};
constexpr Chord kAug{"AUG",
                     degrees({kRoot, kMin3, kAug5}),
                     {{{{kRoot, kMin3, kAug5, X, X, X, X}},
                       {{kRoot, kOct + kMin3, kAug5, X, X, X, X}},
                       {{kRoot, kOct + kMin3, kAug5, -kOct, X, X, X}}}}};
constexpr Chord kSus2{"SUS2",
                      degrees({kRoot, kMaj2, kP5}),
                      {{{{kRoot, kMaj2, kP5, X, X, X, X}},
                        {{kRoot, kMaj2 + kOct, kP5, X, X, X, X}},
                        {{kRoot, kMaj2 + kOct, kP5, -kOct, X, X, X}}}}};
constexpr Chord kSus4{"SUS4",
                      degrees({kRoot, kP4, kP5}),
                      {{{{kRoot, kP4, kP5, X, X, X, X}},
                        {{kRoot, kP4 + kOct, kP5, X, X, X, X}},
                        {{kRoot, kP4 + kOct, kP5, -kOct, X, X, X}}}}};
constexpr Chord k7{"7",
                   degrees({kRoot, kMaj3, kP5, kMin7}),
                   {{{{kRoot, kMaj3, kP5, kMin7, X, X, X}},
                     {{kRoot, kMaj3 + kOct, kP5, kMin7, X, X, X}},
                     {{kRoot, kMaj3 + kOct, kP5, kMin7 + kOct, X, X, X}}}}};
constexpr Chord k7Sus4{"7SUS4",
                       degrees({kRoot, kP4, kP5, kMin7}),
                       {{{{kRoot, kP4, kP5, kMin7, X, X, X}},
                         {{kRoot, kP4 + kOct, kP5, kMin7, X, X, X}},
                         {{kRoot, kP4 + kOct, kP5, kMin7 + kOct, X, X, X}}}}};
constexpr Chord k7Sus2{"7SUS2",
                       degrees({kRoot, kMaj2, kP5, kMin7}),
                       {{{{kRoot, kMaj2, kP5, kMin7, X, X, X}},
                         {{kRoot, kMaj2 + kOct, kP5, kMin7, X, X, X}},
                         {{kRoot, kMaj2 + kOct, kP5, kMin7 + kOct, X, X, X}}}}};
constexpr Chord kM7{"M7",
                    degrees({kRoot, kMaj3, kP5, kMaj7}),
                    {{{{kRoot, kMaj3, kP5, kMaj7, X, X, X}},
                      {{kRoot, kMaj3 + kOct, kP5, kMaj7, X, X, X}},
                      {{kRoot, kMaj3 + kOct, kP5, kMaj7 + kOct, X, X, X}}}}};
constexpr Chord kMinor7{"-7",
                        degrees({kRoot, kMin3, kP5, kMin7}),
                        {{{{kRoot, kMin3, kP5, kMin7, X, X, X}},
                          {{kRoot, kMin3 + kOct, kP5, kMin7, X, X, X}},
                          {{kRoot, kMin3 + kOct, kP5, kMin7 + kOct, X, X, X}}}}};
constexpr Chord kMinor2{"-2",
                        degrees({kRoot, kMin3, kP5, kMaj2}),
                        {{{{kRoot, kMin3, kP5, kMaj2, X, X, X}},
                          {{kRoot, kMin3 + kOct, kP5, kMaj2, X, X, X}},
                          {{kRoot, kMin3 + kOct, kP5 + kOct, kMaj2, X, X, X}}}}};
constexpr Chord kMinor4{"-4",
                        degrees({kRoot, kMin3, kP5, kP4}),
                        {{{{kRoot, kMin3, kP5, kP4, X, X, X}},
                          {{kRoot, kMin3 + kOct, kP5, kP4, X, X, X}},
                          {{kRoot, kMin3 + kOct, kP5 + kOct, kP4, X, X, X}}}}};
constexpr Chord kMinorMaj7{"-M7",
                           degrees({kRoot, kMin3, kP5, kMaj7}),
                           {{{{kRoot, kMin3, kP5, kMaj7, X, X, X}},
                             {{kRoot, kMin3 + kOct, kP5, kMaj7, X, X, X}},
                             {{kRoot, kMin3 + kOct, kP5, kMaj7 + kOct, X, X, X}}}}};
constexpr Chord kMinor7b5{"-7\x81"
                          "5",
                          degrees({kRoot, kMin3, kDim5, kMin7}),
                          {{{{kRoot, kMin3, kDim5, kMin7, X, X, X}},
                            {{kRoot, kMin3 + kOct, kDim5, kMin7, X, X, X}},
                            {{kRoot, kMin3 + kOct, kDim5, kMin7 + kOct, X, X, X}}}}};
constexpr Chord kMinor9b5{"-9\x81"
                          "5",
                          degrees({kRoot, kMin3, kDim5, kMin7, kMaj2}),
                          {{{{kRoot, kMin3, kDim5, kMin7, kMaj9, X, X}}}}};
constexpr Chord kMinor7b5b9{"-7\x81"
                            "5\x81"
                            "9",
                            degrees({kRoot, kMin3, kDim5, kMin7, kMin2}),
                            {{{{kRoot, kMin3, kDim5, kMin7, kMin9, X, X}}}}};
constexpr Chord k9{"9",
                   degrees({kRoot, kMaj3, kP5, kMin7, kMaj2}),
                   {{{{kRoot, kMaj3, kP5, kMin7, kMaj9, X, X}},
                     {{kRoot, kMaj3 + kOct, kP5, kMin7, kMaj9, X, X}},
                     {{kRoot, kMaj3 + kOct, kP5, kMin7 + kOct, kMaj9, X, X}}}}};
constexpr Chord kM9{"M9",
                    degrees({kRoot, kMaj3, kP5, kMaj7, kMaj2}),
                    {{{{kRoot, kMaj3, kP5, kMaj7, kMaj9, X, X}},
                      {{kRoot, kMaj3 + kOct, kP5, kMaj7, kMaj9, X, X}},
                      {{kRoot, kMaj3 + kOct, kP5, kMaj7 + kOct, kMaj9, X, X}}}}};
constexpr Chord kMinor9{"-9",
                        degrees({kRoot, kMin3, kP5, kMin7, kMaj2}),
                        {{{{kRoot, kMin3, kP5, kMin7, kMaj9, X, X}},
                          {{kRoot, kMin3 + kOct, kP5, kMin7, kMaj9, X, X}},
                          {{kRoot, kMin3 + kOct, kP5, kMin7 + kOct, kMaj9, X, X}}}}};
constexpr Chord k11{"11",
                    degrees({kRoot, kMaj3, kP5, kMin7, kMaj2, kP4}),
                    {{{{kRoot, kMaj3, kP5, kMin7, kMaj9, kP11, X}},
                      {{kRoot, kMaj3 + kOct, kP5, kMin7, kMaj9, kP11, X}},
                      {{kRoot, kMaj3 + kOct, kP5, kMin7 + kOct, kMaj9, kP11, X}}}}};
constexpr Chord kM11{"M11",
                     degrees({kRoot, kMaj3, kP5, kMaj7, kMaj2, kP4}),
                     {{{{kRoot, kMaj3, kP5, kMaj7, kMaj9, kP11, X}},
                       {{kRoot, kMaj3 + kOct, kP5, kMaj7, kMaj9, kP11, X}},
                       {{kRoot, kMaj3 + kOct, kP5, kMaj7 + kOct, kMaj9, kP11, X}}}}};
constexpr Chord kMinor11{"-11",
                         degrees({kRoot, kMin3, kP5, kMin7, kMaj2, kP4}),
                         {{{{kRoot, kMin3, kP5, kMin7, kMaj9, kP11, X}},
                           {{kRoot, kP4, kMin7, kMin3 + kOct, kP5 + kOct, X, X}, "SO WHAT"},
                           {{kRoot, kMin3 + kOct, kP5, kMin7, kMaj9, kP11, X}},
                           {{kRoot, kMin3 + kOct, kP5, kMin7 + kOct, kMaj9, kP11, X}}}}};
// The 11th is often left out of 13th chords, where it clashes with the major 3rd (or played sharp).
constexpr Chord k13{"13",
                    degrees({kRoot, kMaj3, kP5, kMin7, kMaj2, kMaj6}),
                    {{{{kRoot, kMaj3, kP5, kMin7, kMaj9, kMaj13, X}},
                      {{kRoot, kMaj3 + kOct, kP5, kMin7, kMaj9, kMaj13, X}},
                      {{kRoot, kMaj3 + kOct, kP5, kMin7 + kOct, kMaj9, kMaj13, X}}}}};
constexpr Chord kM13{"M13",
                     degrees({kRoot, kMaj3, kP5, kMaj7, kMaj2, kMaj6}),
                     {{{{kRoot, kMaj3, kP5, kMaj7, kMaj9, kMaj13, X}},
                       {{kRoot, kMaj3 + kOct, kP5, kMaj7, kMaj9, kMaj13, X}},
                       {{kRoot, kMaj3 + kOct, kP5, kMaj7 + kOct, kMaj9, kMaj13, X}}}}};
constexpr Chord kM13Sharp11{"M13#11",
                            degrees({kRoot, kMaj3, kP5, kMaj7, kMaj2, kMaj6, kAug4}),
                            {{{{kRoot, kMaj3, kP5, kMaj7, kMaj9, kMaj13, kAug11}},
                              {{kRoot, kMaj3 + kOct, kP5, kMaj7, kMaj9, kMaj13, kAug11}},
                              {{kRoot, kMaj3 + kOct, kP5, kMaj7 + kOct, kMaj9, kMaj13, kAug11}}}}};
constexpr Chord kMinor13{"-13",
                         degrees({kRoot, kMin3, kP5, kMin7, kMaj2, kP4, kMaj6}),
                         {{{{kRoot, kMin3, kP5, kMin7, kMaj9, kP11, kMaj13}},
                           {{kRoot, kMin3 + kOct, kP5, kMin7, kMaj9, kP11, kMaj13}},
                           {{kRoot, kMin3 + kOct, kP5, kMin7 + kOct, kMaj9, kP11, kMaj13}}}}};
constexpr Chord k6{"6", degrees({kRoot, kMaj3, kP5, kMaj6}), {{{{kRoot, kMaj3, kP5, kMaj6, X, X, X}}}}};
constexpr Chord k2{
    "2",
    degrees({kRoot, kMaj3, kP5, kMaj2}),
    {{{{kRoot, kMaj3 - kOct, kP5, kMaj2, X, X, X}, "Open Mu"}, {{kRoot, kMaj3, kP5, kMaj2, X, X, X}, "Mu"}}}};
constexpr Chord k69{"69", degrees({kRoot, kMaj3, kP5, kMaj6, kMaj2}), {{{{kRoot, kMaj3, kP5, kMaj6, kMaj9, X, X}}}}};
constexpr Chord kMinor6{"-6", degrees({kRoot, kMin3, kP5, kMaj6}), {{{{kRoot, kMin3, kP5, kMaj6, X, X, X}}}}};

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

} // namespace deluge::music
