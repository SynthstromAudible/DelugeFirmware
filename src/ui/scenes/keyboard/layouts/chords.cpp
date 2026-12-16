#include "ui/scenes/keyboard/layouts/chords.h"

#include "base/divide.h"
#include "music/pitch.h"
#include "music/pitch_class_set.h"
#include "music/scales.h"
#include "music/western/chords.h"
#include "music/western/note_names.h"
#include "music/western/spelling.h"
#include "project/keyboard_state.h"
#include "ui/gfx/grid/palette.h"
#include "ui/gfx/grid/rgb.h"
#include "ui/scenes/keyboard/layout.h"
#include "ui/scenes/keyboard/notes.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <variant>

namespace deluge::ui::scenes::keyboard {

namespace {

namespace colours = deluge::gui::colours;
using music::western::ChordQuality;

/// @brief @p a modulo @p n, never negative.
int32_t wrap(int32_t a, int32_t n) {
	const int64_t r = base::divide(a, n).remainder;
	return static_cast<int32_t>(r < 0 ? r + n : r);
}

/// @brief Each chord quality's colour on the chord keyboard, in `ChordQuality`'s order.
constexpr std::array<RGB, 6> kQualityColours{
    colours::blue, colours::purple, colours::green, colours::kelly::very_light_blue, colours::cyan, colours::yellow};

/// @brief Which scale degree, counted from the root, each row-mode column plays (a degree past the scale's notes is
///        an octave up).
constexpr int32_t kOctaveSteps = 7;
constexpr std::array<int32_t, kWidth - 1> kRowSteps{0,
                                                    4,
                                                    2 + kOctaveSteps,
                                                    6 + kOctaveSteps,
                                                    4 + kOctaveSteps,
                                                    2 + 2 * kOctaveSteps,
                                                    1 + 2 * kOctaveSteps,
                                                    5 + kOctaveSteps,
                                                    kOctaveSteps,
                                                    4,
                                                    6,
                                                    2 - kOctaveSteps,
                                                    1,
                                                    4,
                                                    0};

/// @brief The scales the chord keyboard plays: the modes of the major scale (its chords are the major scale's).
constexpr std::array<music::ScaleId, 7> kChordScales{
    music::built_in_scale("major"),    music::built_in_scale("minor"),  music::built_in_scale("dorian"),
    music::built_in_scale("phrygian"), music::built_in_scale("lydian"), music::built_in_scale("mixolydian"),
    music::built_in_scale("locrian")};

/// @brief The quality of the chord built on the scale degree @p steps semitones above the root.
ChordQuality quality_on(music::PitchClassSet scale, int32_t steps) {
	return music::western::chord_quality(scale.rotated(static_cast<uint8_t>(music::kStepsPerOctave - steps)));
}

} // namespace

void note_popup(int32_t note, music::western::Spelling spelling) {
	const bool sharps = spelling == music::western::Spelling::Sharps;
	const music::western::NoteName name = music::western::note_name(note, sharps);
	std::string text(1, name.letter);
	if (name.accidental != music::western::Accidental::None) {
		text += sharps ? '#' : '\x81'; // the display font's flat
	}
	text += std::to_string(name.octave);
	Layout::popup(text);
}

void root_popup(int32_t root, music::western::Spelling spelling) {
	const bool sharps = spelling == music::western::Spelling::Sharps;
	std::string text(1, music::western::note_letter(root, sharps));
	if (music::western::is_accidental(root)) {
		text += sharps ? '#' : '\x81'; // the display font's flat
	}
	Layout::popup(text);
}

void chord_popup(int32_t root, std::string_view chord, std::string_view voicing, music::western::Spelling spelling) {
	const bool sharps = spelling == music::western::Spelling::Sharps;
	std::string text(1, music::western::note_letter(root, sharps));
	if (music::western::is_accidental(root)) {
		text += sharps ? '#' : '\x81'; // the display font's flat
	}
	text += chord;
	if (!voicing.empty()) {
		text += " - ";
		text += voicing;
	}
	Layout::popup(text);
}

// --- chord keyboard ---

bool ChordKeyboardLayout::supports_scale(music::ScaleChoice scale) const {
	const auto* preset = std::get_if<music::ScaleId>(&scale);
	return preset != nullptr && std::ranges::find(kChordScales, *preset) != kChordScales.end();
}

int32_t ChordKeyboardLayout::row_note(int32_t x, int32_t y, int32_t root) const {
	const project::KeyboardChordState& s = state().chord;
	const int32_t count = scale_note_count();
	const int32_t degree = y + kRowSteps[x] + s.scale_offset;
	const int32_t octave = s.auto_voice_leading ? 0 : static_cast<int32_t>(base::floor_div(degree, count));
	return static_cast<uint8_t>(root + scale_notes().at(wrap(degree, count)) + music::octave_steps(octave));
}

void ChordKeyboardLayout::evaluate_row(const PressedPad& pad) {
	const project::KeyboardChordState& s = state().chord;
	const int32_t root = root_note() + s.note_offset + s.mod_offset;
	if (pad.x < kChordColumns - 1) {
		const int32_t note = row_note(pad.x, pad.y, root);
		chord_popup(note, {}, {}, ctx_->clip.spelling);
		enable_note(static_cast<uint8_t>(note), velocity);
	}
	else if (pad.x == kChordColumns - 1) {
		// The last column plays the row's first three notes together.
		for (int32_t i = 0; i < 3; ++i) {
			const int32_t note = row_note(i, pad.y, root);
			if (i == 0) {
				chord_popup(note, {}, {}, ctx_->clip.spelling);
			}
			enable_note(static_cast<uint8_t>(note), velocity);
		}
	}
}

void ChordKeyboardLayout::evaluate_column(const PressedPad& pad) {
	const project::KeyboardChordState& s = state().chord;
	const music::PitchClassSet scale = scale_notes();
	const int32_t count = scale.count();
	const int32_t degree = pad.x + s.scale_offset;
	const auto octave = static_cast<int32_t>(base::floor_div(degree, count));
	const int32_t steps = scale.at(wrap(degree, count));
	const std::span<const music::western::Chord, music::western::kChordsPerQuality> row =
	    music::western::chords_of(quality_on(scale, steps));
	const music::western::Chord& chord = row[pad.y % row.size()];
	if (chord.name.empty()) {
		return; // a row its quality has no chord for
	}
	const music::western::ChordVoicing& voicing = chord.voicings[0];
	const int32_t root = root_note() + s.note_offset + steps + s.mod_offset;
	chord_popup(root, chord.name, voicing.name, ctx_->clip.spelling);
	for (const std::optional<int8_t> place : voicing.offsets) {
		if (!place) {
			continue;
		}
		const int8_t offset = *place;
		const int32_t note = s.auto_voice_leading
		                         ? root + (music::shift_octaves(offset, octave) % music::kStepsPerOctave)
		                         : root + music::shift_octaves(offset, octave);
		enable_note(static_cast<uint8_t>(note), velocity);
	}
}

void ChordKeyboardLayout::control_pad(int32_t x, int32_t y) {
	if (x != kWidth - 1) {
		return;
	}
	if (y == kHeight - 1) {
		mode = Mode::Row;
		popup("Chord Row Mode");
	}
	else if (y == kHeight - 2) {
		mode = Mode::Column;
		popup("Chord Column Mode");
	}
}

void ChordKeyboardLayout::evaluate(std::span<const PressedPad> presses) {
	notes_ = NotesState{};
	// The latest press last, so its chord's name is the popup left showing.
	for (const PressedPad& p : std::ranges::reverse_view(presses)) {
		if (!p.active) {
			continue;
		}
		if (p.x < kChordColumns) {
			mode == Mode::Row ? evaluate_row(p) : evaluate_column(p);
		}
		else if (p.x < kWidth) {
			control_pad(p.x, p.y);
		}
	}
	evaluate_columns(presses);
	precalculate(); // the qualities follow a scale change
}

void ChordKeyboardLayout::vertical(int32_t offset) {
	if (columns_take_vertical(offset)) {
		return;
	}
	offset_pads(offset, false);
}

void ChordKeyboardLayout::horizontal(int32_t offset, bool shift, std::span<const PressedPad>, bool) {
	if (columns_take_horizontal(offset, shift)) {
		return;
	}
	offset_pads(offset, shift);
}

void ChordKeyboardLayout::offset_pads(int32_t offset, bool shift) {
	if (shift) {
		mode = mode == Mode::Row ? Mode::Column : Mode::Row;
		offset = 0;
	}
	state().chord.scale_offset += offset;
	precalculate();
}

void ChordKeyboardLayout::precalculate() {
	const std::optional<music::ScaleChoice> scale = ctx_->clip.scale;
	if (!scale || !supports_scale(*scale)) {
		// Only the major scale's modes have its chords: back to the last one played in, or major.
		if (ctx_->edits != nullptr) {
			(void)ctx_->edits->set_scale(last_scale_.value_or(music::built_in_scale("major")));
		}
		popup("Chord mode only supports modes of major and minor scales");
		return;
	}
	last_scale_ = scale;
	const music::PitchClassSet notes = scale_notes();
	const int32_t count = notes.count();
	for (size_t i = 0; i < qualities_.size(); ++i) {
		qualities_[i] = quality_on(notes, notes.at(wrap(static_cast<int32_t>(i), count)));
	}
}

void ChordKeyboardLayout::render(PadImage& image) {
	const int32_t count = scale_note_count();
	for (int32_t x = 0; x < kWidth; x++) {
		for (int32_t y = 0; y < kHeight; ++y) {
			RGB& pad = image[y][x];
			if (x < kChordColumns) {
				const int32_t degree = wrap((mode == Mode::Row ? y : x) + state().chord.scale_offset, count);
				const ChordQuality quality = qualities_[degree];
				const RGB colour = kQualityColours[static_cast<size_t>(quality)];
				pad = degree == 0 ? colour : colour.forTail();
				if (mode == Mode::Column) {
					const auto row = music::western::chords_of(quality);
					if (row[y % row.size()].name.empty()) {
						pad = colours::black;
					}
				}
			}
			else {
				pad = colours::black;
			}
			if (x == kChordColumns - 1 && mode == Mode::Row) {
				pad = colours::orange;
			}
		}
	}
	image[kHeight - 1][kWidth - 1] = mode == Mode::Row ? colours::blue : colours::blue.forTail();
	image[kHeight - 2][kWidth - 1] = mode == Mode::Column ? colours::purple : colours::purple.forTail();
}

// --- chord library ---

void ChordLibraryLayout::evaluate(std::span<const PressedPad> presses) {
	notes_ = NotesState{};
	const project::KeyboardChordLibraryState& s = state().chord_library;
	for (const PressedPad& p : std::ranges::reverse_view(presses)) {
		if (!p.active || p.x >= kWidth) {
			continue;
		}
		const int32_t chord_no = std::clamp<int32_t>(chord_at(p.y), 0, music::western::kChordLibrarySize - 1);
		const music::western::Chord& chord = music::western::chord_library()[chord_no];
		const music::western::ChordVoicing& voicing = music::western::chord_voicing(chord, s.voicing_offset[chord_no]);
		chord_popup(root_at(p.x), chord.name, voicing.name, ctx_->clip.spelling);
		for (const std::optional<int8_t> offset : voicing.offsets) {
			if (offset) {
				enable_note(static_cast<uint8_t>(root_at(p.x) + *offset), velocity);
			}
		}
	}
	evaluate_columns(presses);
}

void ChordLibraryLayout::vertical(int32_t offset) {
	if (columns_take_vertical(offset)) {
		return;
	}
	uint8_t& row = state().chord_library.chord_row_offset;
	row = static_cast<uint8_t>(std::clamp<int32_t>(row + offset, 0, music::western::kChordLibrarySize - kHeight));
	precalculate();
}

void ChordLibraryLayout::horizontal(int32_t offset, bool shift, std::span<const PressedPad> presses,
                                    bool encoder_pressed) {
	if (columns_take_horizontal(offset, shift)) {
		return;
	}
	project::KeyboardChordLibraryState& s = state().chord_library;
	if (encoder_pressed) {
		// The horizontal encoder pressed steps the voicing of each held chord.
		for (const PressedPad& p : presses) {
			if (p.active && p.x < kWidth) {
				int8_t& v =
				    s.voicing_offset[std::clamp<int32_t>(chord_at(p.y), 0, music::western::kChordLibrarySize - 1)];
				v = static_cast<int8_t>(std::clamp<int32_t>(v + offset, 0, music::western::kChordVoicings - 1));
			}
		}
	}
	else {
		s.note_offset += offset;
	}
	precalculate();
}

void ChordLibraryLayout::precalculate() {
	project::KeyboardChordLibraryState& s = state().chord_library;
	// The first visit moves the roots onto the song's key; a constructor cannot, the key not being set yet.
	if (!rooted_) {
		rooted_ = true;
		s.note_offset += root_note();
	}
	for (size_t i = 0; i < colours_.size(); ++i) {
		const int64_t place = base::divide(s.note_offset + static_cast<int32_t>(i), s.row_interval).remainder;
		colours_[i] = note_colour(static_cast<int32_t>(place) * s.row_colour_multiplier);
	}
	constexpr int32_t kHueStep = 192 / (kPages - 1); // the rainbow's 192 hues over the pages
	for (size_t i = 0; i < page_colours_.size(); ++i) {
		page_colours_[i] = note_colour(static_cast<int32_t>(i) * kHueStep);
	}
}

void ChordLibraryLayout::render(PadImage& image) {
	const bool in_scale = scale_mode();
	const music::PitchClassSet octave_scale = in_scale ? scale_notes() : music::PitchClassSet{};
	for (int32_t x = 0; x < kWidth; x++) {
		const int32_t root = root_at(x);
		const auto in_octave = static_cast<uint16_t>(music::pitch_class(root - root_note()));
		const RGB colour = colours_[x % colours_.size()];
		for (int32_t y = 0; y < kHeight; ++y) {
			const int32_t chord_no = chord_at(y);
			RGB& pad = image[y][x];
			if (in_scale) {
				const music::PitchClassSet chord =
				    music::western::chord_library()[chord_no].intervals().rotated(static_cast<uint8_t>(in_octave));
				pad = chord.is_subset_of(octave_scale) ? colour : colour.dim(4);
			}
			// Outside scale mode the last two columns show the page, for finding the way through the library.
			else if (x >= kWidth - 2) {
				pad = page_colours_[(chord_no / kHeight) % page_colours_.size()].dim(1);
			}
			else {
				pad = in_octave == 0 ? colour : colour.dim(4);
			}
		}
	}
}

} // namespace deluge::ui::scenes::keyboard
