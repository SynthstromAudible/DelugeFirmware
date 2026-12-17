/// @file
/// @brief The host's `ClipRowFacts`: what an instrument clip's rows show on the main pads, read from the song.

#include "gui/ui/shell_host/clip_rows.h"
#include "base/fixed_vector.h"
#include "board_layout.hpp"
#include "gui/ui/shell_host/shell_host.h"

#include "definitions_cxx.hpp"
#include "dsp/core/divide.h"
#include "gui/colour/pad_colour.h"
#include "gui/views/instrument_clip_root.h"
#include "io/midi/midi_transpose.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/melodic_instrument.h"
#include "model/instrument/non_audio_instrument.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"
#include "model/song/song.h"
#include "music/pitch.h"
#include "music/western/accidental_display.h"
#include "music/western/spelling.h"
#include "playback/playback_handler.h"
#include "project/clip_address.h"
#include "project/iterance.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/note_probability.h"
#include "project/topology/ids.h"
#include "storage/flash_storage.h"
#include "ui/gfx/grid/rgb.h"
#include "ui/scenes/bind/ports/clip_rows.h"
#include "ui/scenes/bind/ports/keyboard_facts.h"
#include "util/misc.h"

#include "base/fixed_vector.h"
#include "board_layout.hpp"
#include "music/key.h"
#include "music/western/accidental_display.h"
#include "project/clip_address.h"
#include "project/iterance.h"
#include "project/keyboard_state.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/note_probability.h"
#include "project/topology/ids.h"
#include "ui/gfx/grid/rgb.h"
#include "ui/scenes/bind/ports/keyboard_facts.h"
#include "util/misc.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace deluge::gui::shell_host {

namespace {

/// @brief @p note's pitch class, 0 to 11, by a reciprocal multiply: the A9 has no integer divide, and a key's root
///        carries every transpose added to it.
uint8_t pitch_class_of(int32_t note) {
	int32_t r = note - (dsp::divide_by_small(note, kOctaveSize) * kOctaveSize);
	if (r < 0) {
		r += kOctaveSize;
	}
	return static_cast<uint8_t>(r);
}

namespace bind = deluge::ui::scenes::bind;

bind::PadColour pad_colour(RGB c) {
	return {.r = c.r, .g = c.g, .b = c.b};
}

/// @brief How one column of a row is decided: by which note, and whether it starts there.
enum class Decided : uint8_t { NOTHING, HEAD, WITHIN, TAIL };

/// @return The song's instrument clip @p address names, or null.
::InstrumentClip* instrument_clip(project::ClipId id) {
	return currentSong != nullptr ? bridge::instrument_clip_at(*currentSong, id) : nullptr;
}

::InstrumentClip* instrument_clip(project::ClipAddress address) {
	return instrument_clip(project::ClipId{address.clip_id});
}

bind::RowFact row_fact(::InstrumentClip& clip, int32_t note, ::NoteRow* row,
                       const std::optional<music::western::SpelledKey>& key) {
	const bool kit = clip.output->type == OutputType::KIT;
	bind::RowFact fact{};
	fact.note = static_cast<int16_t>(note);
	if (row != nullptr) {
		if (const std::optional<project::NoteRowAddress> address = bridge::address_of(clip, *row)) {
			fact.row = *address;
		}
	}
	else {
		fact.row = project::PitchRow{.clip = project::ClipId{clip.id()}, .pitch = static_cast<int16_t>(note)};
	}
	const RGB colour = clip.getMainColourFromY(note, row != nullptr ? row->getColourOffset(&clip) : int8_t{0});
	fact.colour = pad_colour(colour);
	fact.tail = pad_colour(colour.forTail());
	fact.blur = pad_colour(colour.forBlur());
	fact.muted = row != nullptr && row->muted();
	fact.sounding = kit ? row != nullptr && row->drum != nullptr && row->drum->auditioned
	                    : static_cast<MelodicInstrument*>(clip.output)->isNoteAuditioning(note);
	fact.tails = bridge::row_draws_tails(*currentSong, clip, row);
	fact.loop_length = static_cast<uint32_t>(row != nullptr ? bridge::loop_length_of(clip, *row) : clip.loopLength());
	if (key) {
		fact.hidden = music::western::hidden_pitches(*key, note);
		if (fact.hidden) {
			for (int32_t pitch = fact.hidden->first; pitch <= fact.hidden->last; ++pitch) {
				::NoteRow* hidden = clip.getNoteRowForYNote(pitch);
				if (hidden == nullptr) {
					continue;
				}
				if (const std::optional<project::NoteRowAddress> address = bridge::address_of(clip, *hidden)) {
					fact.hidden_rows.push_back(*address);
					fact.hidden_pitches.push_back(static_cast<int16_t>(pitch));
				}
			}
		}
	}
	return fact;
}

/// @brief How the column starting at tick @p start is decided, as the row draws it: by the last note starting before
///        the column's end (the @p found - 1th), else by the last note's tail wrapped round the loop of @p loop ticks.
std::pair<Decided, Note*> decide(::NoteRow& row, int32_t found, int32_t start, int32_t loop) {
	Note* note = row.notes.tryGet(found - 1);
	if (note != nullptr && note->pos > start) {
		return {Decided::WITHIN, note};
	}
	if (note != nullptr && note->pos == start) {
		return {Decided::HEAD, note};
	}
	const bool wrapping = found == 0;
	if (wrapping) {
		note = row.notes.tryGetLast();
	}
	const int32_t end = note->pos + note->length - (wrapping ? loop : 0);
	return {end > start ? Decided::TAIL : Decided::NOTHING, note};
}

/// @return Whether @p note has a probability, iterance or fill other than the default.
bool non_default_params(Note& note) {
	return note.getProbability() != project::kProbabilityValueCount || note.getIterance() != project::kIteranceOff
	       || note.getFill() != std::to_underlying(project::FillMode::OFF);
}

/// @brief The notes that decide @p row's columns between @p edges, within a loop of @p loop ticks.
bind::RowCells cells_over(::NoteRow& row, const bind::SquareEdges& edges, int32_t loop) {
	bind::RowCells out;
	if (row.notes.empty()) {
		return out;
	}
	constexpr int32_t kCols = static_cast<int32_t>(bind::kClipRowColumns);
	// The note each column is decided by: the last one starting before the column's end.
	std::array<int32_t, kCols> search{};
	std::copy(edges.begin() + 1, edges.end(), search.begin());
	row.notes.searchMultiple(search.data(), kCols);
	const Note* current = nullptr;
	for (int32_t x = 0; x < kCols; ++x) {
		const auto [decided, note] = decide(row, search[x], edges[x], loop);
		if (decided == Decided::HEAD || decided == Decided::WITHIN) {
			out.push_back({.start_col = static_cast<int16_t>(x),
			               .len_cols = 1,
			               .velocity = static_cast<uint8_t>(note->getVelocity()),
			               .starts_within = decided == Decided::WITHIN,
			               .fill = static_cast<project::FillMode>(note->getFill()),
			               .non_default = non_default_params(*note)});
			current = note;
		}
		else if (decided == Decided::TAIL) {
			if (current == nullptr || out.empty()) {
				// Continuing in from the left of the window: a start before it, which draws nothing.
				out.push_back({.start_col = -1, .len_cols = 1});
				current = note;
			}
			out[out.size() - 1].len_cols++;
		}
		else {
			current = nullptr;
		}
	}
	return out;
}

/// @brief The range of @p clip's note rows @p span covers, by index: below the screen, the rows before the bottom pad
///        row's; above it, the rows from the one past the top pad row.
std::pair<int32_t, int32_t> rows_of(::InstrumentClip& clip, bind::RowSpan span) {
	const bool kit = clip.output->type == OutputType::KIT;
	const int32_t count = clip.getNumNoteRows();
	const auto first_at = [&](int32_t y_display) {
		return kit ? clip.yScroll + y_display
		           : clip.noteRows.firstAtOrAfter(clip.getYNoteFromYDisplay(y_display, currentSong));
	};
	switch (span) {
	case bind::RowSpan::BelowScreen:
		return {0, std::clamp(first_at(0), 0_i32, count)};
	case bind::RowSpan::AboveScreen:
		return {std::clamp(first_at(kDisplayHeight), 0_i32, count), count};
	default:
		return {0, count};
	}
}

class HostClipRowFacts final : public bind::ClipRowFacts {
public:
	[[nodiscard]] std::array<std::optional<bind::RowFact>, 8> rows_on_screen(project::ClipAddress address,
	                                                                         int32_t y_scroll) const override {
		std::array<std::optional<bind::RowFact>, 8> out{};
		::InstrumentClip* clip = instrument_clip(address);
		if (clip == nullptr) {
			return out;
		}
		const bool kit = clip->output->type == OutputType::KIT;
		const int32_t row_count = kit ? clip->getNumNoteRows() : 0;
		std::optional<music::western::SpelledKey> key;
		if (!kit && clip->isScaleModeClip()) {
			key.emplace(currentSong->project.scale.key);
		}
		for (int32_t y = 0; y < kDisplayHeight; ++y) {
			::NoteRow* row = nullptr;
			int32_t note = 0;
			if (kit) {
				const int32_t index = y + y_scroll;
				if (index < 0 || index >= row_count) {
					continue;
				}
				row = &clip->noteRows[index];
				note = index;
			}
			else {
				note = clip->getYNoteFromYVisual(y + y_scroll, currentSong);
				row = clip->getNoteRowForYNote(note);
			}
			out[y] = row_fact(*clip, note, row, key);
		}
		return out;
	}

	[[nodiscard]] base::FixedVector<bind::RowMoveFact, bind::kMaxRowMoves>
	scale_moves(project::ClipAddress address, int32_t scroll_before) const override {
		base::FixedVector<bind::RowMoveFact, bind::kMaxRowMoves> out;
		::InstrumentClip* clip = instrument_clip(address);
		if (clip == nullptr || clip->output->type == OutputType::KIT) {
			return out;
		}
		const auto on_screen = [](int32_t y) { return y >= 0 && y < kDisplayHeight; };
		const bool entered = clip->inScaleMode;
		for (::NoteRow& row : clip->noteRows) {
			const int32_t visual = currentSong->project.scale.key.scale_position(row.y());
			// Entering: from its pitch's pad row to its scale row; leaving: back
			const int32_t from = entered ? row.y() - scroll_before : visual - scroll_before;
			const int32_t to = entered ? visual - clip->yScroll : row.y() - clip->yScroll;
			if (!on_screen(from) && !on_screen(to)) {
				continue;
			}
			if (!out.push_back(bind::RowMoveFact{.fact = row_fact(*clip, row.y(), &row, std::nullopt),
			                                     .from = static_cast<int16_t>(from),
			                                     .to = static_cast<int16_t>(to)})) {
				break;
			}
		}
		return out;
	}

	[[nodiscard]] bind::RowCells row_cells(project::NoteRowAddress address,
	                                       const bind::SquareEdges& edges) const override {
		::NoteRow* row = currentSong != nullptr ? bridge::row_at(*currentSong, address) : nullptr;
		::InstrumentClip* clip = instrument_clip(address.clip);
		if (row == nullptr || clip == nullptr) {
			return {};
		}
		return cells_over(*row, edges, bridge::loop_length_of(*clip, *row));
	}

	[[nodiscard]] std::array<bind::SquareFact, bind::kClipRowColumns>
	squares(project::NoteRowAddress address, const bind::SquareEdges& edges) const override {
		std::array<bind::SquareFact, bind::kClipRowColumns> out{};
		::NoteRow* row = currentSong != nullptr ? bridge::row_at(*currentSong, address) : nullptr;
		::InstrumentClip* clip = instrument_clip(address.clip);
		if (row == nullptr || clip == nullptr) {
			return out;
		}
		std::array<SquareInfo, kDisplayWidth> info{};
		row->getRowSquareInfo(bridge::loop_length_of(*clip, *row), edges, info);
		for (size_t x = 0; x < out.size(); ++x) {
			if (info[x].numNotes == 0 || info[x].firstNote == nullptr) {
				continue;
			}
			out[x] = {.notes = static_cast<uint8_t>(std::min<int32_t>(info[x].numNotes, 255)),
			          .first_pos = static_cast<uint32_t>(info[x].firstNote->pos),
			          .first_length = static_cast<uint32_t>(info[x].firstNote->getLength()),
			          .velocity = static_cast<uint8_t>(info[x].averageVelocity),
			          .tail = info[x].squareType == SQUARE_NOTE_TAIL};
		}
		return out;
	}

	[[nodiscard]] bind::NoteStarts note_starts(project::NoteRowAddress address, uint32_t from,
	                                           uint32_t length) const override {
		bind::NoteStarts out;
		::NoteRow* row = currentSong != nullptr ? bridge::row_at(*currentSong, address) : nullptr;
		if (row == nullptr) {
			return out;
		}
		for (int32_t i = row->notes.firstAtOrAfter(static_cast<int32_t>(from));; ++i) {
			const Note* note = row->notes.tryGet(i);
			if (note == nullptr || static_cast<uint32_t>(note->pos) - from >= length
			    || !out.push_back(static_cast<uint32_t>(note->pos))) {
				break;
			}
		}
		return out;
	}

	[[nodiscard]] std::optional<int32_t> row_live_pos(project::NoteRowAddress address) const override {
		if (currentSong == nullptr || !playbackHandler.isEitherClockActive()) {
			return std::nullopt;
		}
		::InstrumentClip* clip = instrument_clip(address.clip);
		if (clip == nullptr || !currentSong->isClipActive(clip)) {
			return std::nullopt;
		}
		return bridge::independent_play_pos(*currentSong, address);
	}

	[[nodiscard]] std::optional<bind::ClipScreenFacts> screen(project::ClipAddress address) const override {
		::InstrumentClip* clip = instrument_clip(address);
		if (clip == nullptr) {
			return std::nullopt;
		}
		const music::Key& key = currentSong->project.scale.key;
		const bool kit = clip->output->type == OutputType::KIT;
		const bool playing = playbackHandler.isEitherClockActive() && currentSong->isClipActive(clip)
		                     && playbackHandler.ticksLeftInCountIn == 0u;
		return bind::ClipScreenFacts{
		    .y_scroll = clip->yScroll,
		    .scale_mode = clip->isScaleModeClip(),
		    .root = pitch_class_of(key.root),
		    .scale = key.scale_choice(),
		    .loop_length = static_cast<uint32_t>(clip->loopLength()),
		    .max_zoom = static_cast<uint32_t>(clip->getMaxZoom()),
		    .kit = kit,
		    .kit_rows = kit ? clip->getNumNoteRows() : 0,
		    .affect_entire = kit && clip->affectEntire,
		    .recording = clip->getCurrentlyRecordingLinearly(),
		    .unarmed = clip->armState == ArmState::OFF,
		    .playing = playing,
		    .live_pos = playing ? static_cast<int32_t>(clip->getLivePos()) : 0,
		    .fill_mode = currentSong->isFillModeActive(),
		    .max_length = static_cast<uint32_t>(clip->getMaxLength()),
		    .transpose_control =
		        clip->output->type == OutputType::MIDI_OUT
		        && MIDITranspose::controlMethod == MIDITransposeControlMethod::CHROMATIC
		        && static_cast<NonAudioInstrument*>(clip->output)->getChannel() == MIDI_CHANNEL_TRANSPOSE,
		};
	}

	[[nodiscard]] bind::OffScreenRows off_screen_rows(project::ClipAddress address) const override {
		bind::OffScreenRows out;
		::InstrumentClip* clip = instrument_clip(address);
		if (clip == nullptr) {
			return out;
		}
		const bool kit = clip->output->type == OutputType::KIT;
		// The pad row just past the edge: its mute pad, and a melodic clip's audition pad where it is the root
		const auto sidebar = [&](int32_t y_display, std::array<bind::PadColour, 2>& into) {
			::NoteRow* const edge = clip->getNoteRowOnScreen(y_display, currentSong);
			if (edge != nullptr && edge->muted()) {
				into[0] = pad_colour(gui::padColourRGB(FlashStorage::PAD_COLOUR_MUTED));
			}
			else if (edge != nullptr || !kit) {
				into[0] = pad_colour(gui::padColourRGB(FlashStorage::PAD_COLOUR_ACTIVE));
			}
			if (!kit) {
				const int32_t note = clip->getYNoteFromYDisplay(y_display, currentSong);
				if (music::same_pitch_class(static_cast<int16_t>(note),
				                            static_cast<int16_t>(currentSong->project.scale.key.root))) {
					into[1] =
					    pad_colour(clip->getMainColourFromY(note, edge != nullptr ? edge->getColourOffset(clip) : 0));
				}
			}
		};
		sidebar(-1, out.below);
		sidebar(kDisplayHeight, out.above);
		return out;
	}

	[[nodiscard]] bind::RowIndices clip_rows(project::ClipAddress address, bind::RowSpan span) const override {
		::InstrumentClip* clip = instrument_clip(address);
		if (clip == nullptr) {
			return {};
		}
		const auto [first, end] = rows_of(*clip, span);
		return {.first = first, .end = end};
	}

	[[nodiscard]] std::optional<bind::RowCellsFact> clip_row_cells(project::ClipAddress address, int32_t index,
	                                                               const bind::SquareEdges& edges) const override {
		::InstrumentClip* clip = instrument_clip(address);
		// Bounded by address, not by the row count: a vector's size divides by the row's size, which the A9 calls out
		// for
		if (clip == nullptr || index < 0 || clip->noteRows.begin() + index >= clip->noteRows.end()) {
			return std::nullopt;
		}
		::NoteRow& row = clip->noteRows[index];
		const int32_t note = clip->output->type == OutputType::KIT ? index : row.y();
		// Every row within the clip's own loop, as the clip drawn as one row reads it
		return bind::RowCellsFact{
		    .colour = pad_colour(clip->getMainColourFromY(note, row.getColourOffset(clip))),
		    .tails = bridge::row_draws_tails(*currentSong, *clip, &row),
		    .cells = cells_over(row, edges, clip->loopLength()),
		};
	}

	[[nodiscard]] std::optional<std::array<bind::PadColour, bind::kClipRowColumns>>
	keyboard_gradient(project::ClipAddress address) const override {
		::InstrumentClip* clip = instrument_clip(address);
		if (clip == nullptr || !clip->onKeyboardScreen || clip->containsAnyNotes()) {
			return std::nullopt;
		}
		// A step through the pitches the keyboard's rows span, one a column
		const auto& keys = clip->keyboardState.isomorphic;
		const int32_t increment = (kDisplayWidth + (kDisplayHeight * keys.row_interval)) / kDisplayWidth;
		std::array<bind::PadColour, bind::kClipRowColumns> out{};
		for (int32_t x = 0; x < std::ssize(out); ++x) {
			out[x] = pad_colour(clip->getMainColourFromY(keys.scroll_offset + x * increment, 0));
		}
		return out;
	}

	[[nodiscard]] std::optional<std::string> drum_name(project::NoteRowAddress address) const override {
		::NoteRow* row = currentSong != nullptr ? bridge::row_at(*currentSong, address) : nullptr;
		if (row == nullptr || row->drum == nullptr) {
			return std::nullopt;
		}
		return row->drum->getDrumName();
	}
};

} // namespace

const deluge::ui::scenes::bind::ClipRowFacts& clip_row_facts() {
	static constinit HostClipRowFacts facts;
	return facts;
}

} // namespace deluge::gui::shell_host
