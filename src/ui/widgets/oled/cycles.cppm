export module deluge.ui.widgets.oled.cycles;
import std.compat;
export import deluge.ui.widgets.oled.frame;
import deluge.ui.gfx.oled.geometry;

/// @file
/// @brief The cycles family: one period of a wave drawn across a body — a single cycle, a labelled pair of
///        oscillators each over its unwarped reference, and a string between its bridges with where it is struck,
///        heard and bowed. Pure layout: the samples come from an engine's drawing function, never from `dsp/`.

export namespace deluge::ui::widgets::oled {

/// @brief How `cycle` draws.
struct CycleStyle {
	bool dotted = false;      ///< Every other column as a single pixel: the reference, not the live thing.
	bool centre_line = false; ///< A dotted zero line across the body.
	float cycles = 1.f;       ///< How many times the one cycle repeats across the body.
};

/// @brief One cycle of @p samples across @p body, repeated `style.cycles` times.
///
/// Samples are -1..1 (clamped), the nearest sample to each column drawn; the amplitude is `body.h / 2 - 1` rows about
/// the body's centre row, so the drawing never touches the body's top or bottom row. A NaN sample leaves a gap.
/// @param f       the frame to draw into
/// @param body    the area, frame-local
/// @param samples one cycle, evenly spaced; empty draws nothing
/// @param style   dotted, a centre line, how many cycles
void cycle(OledFrame& f, gfx::oled::Rect body, std::span<const float> samples, CycleStyle style = {});

/// @brief One oscillator's row in `cycle_pair`.
struct CycleRow {
	std::string_view label;           ///< Drawn in Apple7 at the row's left edge.
	std::span<const float> live;      ///< What it plays: solid.
	std::span<const float> reference; ///< What it would play unwarped: dotted. Empty draws none.
};

/// @brief Two oscillators, one over the other: each row's label at the left, its reference dotted under its live
///        cycle, two cycles each.
/// @param f      the frame to draw into
/// @param body   the area both rows share, frame-local; the top row takes the upper half
/// @param top    the first oscillator
/// @param bottom the second
void cycle_pair(OledFrame& f, gfx::oled::Rect body, const CycleRow& top, const CycleRow& bottom);

/// @brief Where along a string (0 at one bridge, 1 at the other) it is struck, heard and bowed; below 0 is none.
struct StringEnds {
	float strike = -1.f; ///< A hollow handle under the string.
	float pickup = -1.f; ///< A dotted vertical through the body.
	float bow = -1.f;    ///< A filled handle under the string.
};

/// @brief A string between its bridges: the bridges as 13-row verticals at both ends, the rest line dotted, the
///        displacement solid, and the string's ends marked.
/// @param f            the frame to draw into
/// @param body         the area, frame-local
/// @param displacement the string's shape from bridge to bridge, -1..1 (clamped); a NaN leaves a gap
/// @param ends         where it is struck, heard and bowed
/// @param lens         optional, 0..1, the same length: an envelope drawn dotted above and below the rest line (the
///                     Bowed kind's Helmholtz lens); empty draws none
void string_cycle(OledFrame& f, gfx::oled::Rect body, std::span<const float> displacement, StringEnds ends,
                  std::span<const float> lens = {});

} // namespace deluge::ui::widgets::oled
