/// @file
/// @brief The host's velocity editor ports: `VelocityFacts` (a row's squares as the note editor reads them),
///        `VelocityEdits` (velocities set, scaled and ramped as `SetNoteVelocities` edits in the hold's `NOTE_EDIT`
///        step) and `NoteHolds` (the knobs, the sound and the undo step around a held pad, and a row's audition).
///
/// Velocities are MIDI velocities (1..127); ticks are the clip's. A relative scale's ratio is rounded exactly through
/// `automation::RelativeScale`, which divides on the FPU; nothing here divides an integer.

#include "gui/ui/shell_host/velocity_edits.h"
#include "base/error.h"
#include "board_layout.hpp"
#include "gui/ui/shell_guest_note_session.h"
#include "gui/ui/shell_host/audition_voices.h"
#include "gui/ui/shell_host/drum_selection.h"
#include "gui/ui/shell_host/knob_focus.h"
#include "gui/ui/shell_host/mpe_capture.h"
#include "gui/ui/shell_host/note_edits.h"
#include "gui/ui/shell_host/note_writes.h"
#include "gui/ui/shell_host/song_clip_timeline.h"
#include "gui/views/automation_root.h"
#include "ui/scenes/bind/ports/note_edits.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/scenes/services/note_turns.h"

#include "definitions_cxx.hpp"
#include "gui/l10n/strings.h" // IWYU pragma: keep — it names String enumerators; notify.h declares the enum opaquely
#include "gui/ui/note_edit_seam.h"
#include "gui/ui/shell_host/automation_lanes.h"
#include "gui/ui/ui.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/instrument_clip_minder.h"
#include "model/drum/drum.h"
#include "model/edits/clear_note_row.h"
#include "model/edits/edit.h"
#include "model/edits/note_params.h"
#include "model/edits/reversible_edit.h"
#include "model/instrument/instrument.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"
#include "model/song/note_spelling.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "modulation/automation/record_events.h"
#include "playback/playback_handler.h"
#include "project/clip_address.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/topology/ids.h"
#include "ui/scenes/automation/velocity.h"
#include "ui/scenes/bind/ports/automation_types.h"
#include "ui/scenes/bind/ports/note_holds.h"
#include "ui/scenes/bind/ports/velocity_edits.h"
#include "ui/scenes/timeline/timeline.h"
#include "util/notify.h"
#include "util/string.h"

#include "base/error.h"
#include "gui/ui/shell_host/audition_voices.h"
#include "project/clip_address.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/topology/ids.h"
#include "ui/scenes/bind/ports/automation_types.h"
import std.compat;

namespace deluge::gui::shell_host {

namespace {

namespace bind = deluge::ui::scenes::bind;
namespace note_edit = deluge::gui::ui::note_edit;

/// @brief A velocity set or scaled, on the note readout: no value under the automation view, whose velocity editor
///        draws it.
void show_velocity(const bind::SeenVelocity& seen) {
	deluge::ui::scenes::services::show_velocity(deluge::gui::ui::shared_note_edit_session().readout(), seen, 0,
	                                            automation_current());
}
using deluge::ui::scenes::automation::RelativeScale;

/// @brief The instrument clip @p clip names in the current song, or null.
::InstrumentClip* instrument_clip(project::ClipId clip) {
	::Clip* found = currentSong != nullptr ? currentSong->clipForId(std::to_underlying(clip)) : nullptr;
	return found != nullptr && found->type == ClipType::INSTRUMENT ? static_cast<::InstrumentClip*>(found) : nullptr;
}

/// @brief @p notes' notes on their row: the one at `pos` for a note, every one starting in the span for a square.
template <typename Each>
void for_each_note(::NoteRow& row, const project::NoteSpan& notes, Each&& each) {
	if (notes.length == 0) {
		if (Note* note = row.notes.tryGet(row.notes.firstAtOrAfter(static_cast<int32_t>(notes.pos)));
		    note != nullptr && note->pos == static_cast<int32_t>(notes.pos)) {
			each(*note);
		}
		return;
	}
	for (int32_t i = row.notes.firstAtOrAfter(static_cast<int32_t>(notes.pos));
	     i < std::ssize(row.notes) && static_cast<uint32_t>(row.notes[i].pos) - notes.pos < notes.length; ++i) {
		each(row.notes[i]);
	}
}

/// @brief The row @p row names; none when the song holds no such row.
std::optional<bridge::RowTarget> row_of(const project::NoteRowAddress& row) {
	return currentSong != nullptr ? bridge::row_target(*currentSong, row) : std::nullopt;
}

/// @brief @p entries applied as one `SetNoteVelocities` in the hold's open `NOTE_EDIT` step.
bool apply_velocities(const project::NoteRowAddress& row, std::vector<edits::SetNoteVelocities::Entry>&& entries) {
	if (entries.empty() || currentSong == nullptr) {
		return false;
	}
	edits::SetNoteVelocities edit{row, std::move(entries)};
	edits::Context ctx{*currentSong, currentSong->project};
	return edits::apply(ctx, edit,
	                    edits::StepOpening{
	                        .type = ActionType::NOTE_EDIT, .addition = ActionAddition::ALLOWED, .require_step = true})
	       == Error::NONE;
}

/// @brief The entries that scale @p notes' notes so their highest becomes @p highest, and their mean after.
struct Scaled {
	std::vector<edits::SetNoteVelocities::Entry> entries;
	uint32_t sum = 0;
};
Scaled scaled(::NoteRow& row, const project::NoteSpan& notes, uint8_t highest) {
	uint8_t top = 0;
	for_each_note(row, notes, [&](Note& note) { top = std::max<uint8_t>(top, note.getVelocity()); });
	const RelativeScale scale{top, highest};
	Scaled out;
	for_each_note(row, notes, [&](Note& note) {
		const uint8_t v = scale(static_cast<uint8_t>(note.getVelocity()));
		out.entries.push_back({.pos = note.pos, .velocity = v});
		out.sum += v;
	});
	return out;
}

/// @brief The highest velocity of the notes a square of @p row shows: a head's or a tail's note, or every note starting
///        in a blurred square.
uint8_t square_highest(::NoteRow& row, const SquareInfo& info) {
	if (info.squareType != SQUARE_BLURRED) {
		return info.firstNote != nullptr ? static_cast<uint8_t>(info.firstNote->getVelocity()) : uint8_t{0};
	}
	uint8_t top = 0;
	for (int32_t i = row.notes.firstAtOrAfter(info.squareStartPos);
	     i < std::ssize(row.notes) && row.notes[i].pos < info.squareEndPos; ++i) {
		top = std::max<uint8_t>(top, static_cast<uint8_t>(row.notes[i].getVelocity()));
	}
	return top;
}

/// @brief @p each(row, address) for every row of @p clip with notes whose loop reaches @p pos, as the fold's writes
///        reach them.
template <typename Each>
void for_each_row_reaching(::InstrumentClip& clip, uint32_t pos, Each&& each) {
	for (::NoteRow& row : clip.noteRows) {
		if (row.notes.empty()) {
			continue;
		}
		const std::optional<project::NoteRowAddress> address = bridge::address_of(clip, row);
		const std::optional<bridge::RowTarget> target = address ? row_of(*address) : std::nullopt;
		if (target && static_cast<int64_t>(pos) < bridge::loop_length_of(*target)) {
			each(row, *address);
		}
	}
}

class HostVelocityFacts final : public bind::VelocityFacts {
public:
	[[nodiscard]] bind::VelocityRow row_squares(project::RowAddress address, bind::LaneWindow window) const override {
		bind::VelocityRow out{};
		const auto* named = std::get_if<project::NoteRowAddress>(&address);
		const std::optional<bridge::RowTarget> target = named != nullptr ? row_of(*named) : std::nullopt;
		::InstrumentClip* clip = instrument_clip(std::visit([](const auto& r) { return r.clip; }, address));
		const int32_t length = target ? bridge::loop_length_of(*target) : clip != nullptr ? clip->loopLength() : 0;
		const automation::Columns columns = automation::Columns::over(window);
		for (int32_t x = 0; x < kDisplayWidth; ++x) {
			const int32_t start = columns.pos(x);
			out.past_end[x] = start >= length || !columns.defined(x);
			out.squares[x].start = static_cast<uint32_t>(std::max<int32_t>(start, 0));
			out.squares[x].width = static_cast<uint32_t>(columns.width(x, length));
		}
		if (!target) {
			return out;
		}
		::NoteRow& row = *target->row;
		std::array<SquareInfo, kDisplayWidth> info{};
		row.getRowSquareInfo(length, song_clip_timeline().square_edges(), info);
		for (int32_t x = 0; x < kDisplayWidth; ++x) {
			bind::VelocitySquare& square = out.squares[x];
			if (out.past_end[x] || info[x].numNotes == 0 || info[x].firstNote == nullptr) {
				continue;
			}
			Note& first = *info[x].firstNote;
			square.first_note = static_cast<uint32_t>(first.pos);
			switch (info[x].squareType) {
			case SQUARE_NOTE_HEAD:
				square.kind = bind::SquareKind::Head;
				break;
			case SQUARE_NOTE_TAIL:
				square.kind = bind::SquareKind::Tail;
				break;
			default:
				square.kind = bind::SquareKind::Blurred;
				break;
			}
			if (square.kind == bind::SquareKind::Blurred) {
				square.notes = {.row = *named, .pos = square.start, .length = square.width};
				for_each_note(row, square.notes, [&](Note& note) {
					square.highest = std::max<uint8_t>(square.highest, note.getVelocity());
				});
			}
			else {
				square.notes = {.row = *named, .pos = static_cast<uint32_t>(first.pos), .length = 0};
				square.note_length = static_cast<uint32_t>(first.getLength());
				square.highest = static_cast<uint8_t>(first.getVelocity());
			}
		}
		return out;
	}

	[[nodiscard]] uint8_t default_velocity(project::ClipAddress address) const override {
		::InstrumentClip* clip = instrument_clip(project::ClipId{address.clip_id});
		return clip != nullptr && clip->output != nullptr
		           ? static_cast<uint8_t>(static_cast<Instrument*>(clip->output)->defaultVelocity)
				   : uint8_t{0};
	}

	[[nodiscard]] std::string row_name(project::ClipAddress address,
	                                   std::optional<project::RowAddress> row) const override {
		::InstrumentClip* clip = instrument_clip(project::ClipId{address.clip_id});
		const bool kit = clip != nullptr && clip->output != nullptr && clip->output->type == OutputType::KIT;
		::NoteRow* found = nullptr;
		if (const auto* named = row ? std::get_if<project::NoteRowAddress>(&*row) : nullptr; named && clip) {
			found = clip->find_row(named->row);
		}
		if (found == nullptr) {
			if (const auto* pitch = row ? std::get_if<project::PitchRow>(&*row) : nullptr; pitch && !kit) {
				return deluge::string::fromNoteCode(pitch->pitch, nullptr, true, songSpelling());
			}
			return kit ? "(Select Drum)" : "(Select Note)";
		}
		if (kit) {
			return found->drum != nullptr ? std::string{found->drum->getDrumName()} : std::string{"NONE"};
		}
		return deluge::string::fromNoteCode(found->getNoteCode(), nullptr, true, songSpelling());
	}

	[[nodiscard]] std::optional<int32_t> scroll_to_selected_drum(project::ClipAddress address,
	                                                             uint8_t y) const override {
		::InstrumentClip* clip = instrument_clip(project::ClipId{address.clip_id});
		if (clip == nullptr || clip->output == nullptr || clip->output->type != OutputType::KIT) {
			return std::nullopt;
		}
		Drum* drum = static_cast<Kit*>(clip->output)->selected_drum();
		int32_t index = 0;
		if (drum == nullptr || clip->getNoteRowForDrum(drum, &index) == nullptr) {
			return std::nullopt;
		}
		const int32_t shown = static_cast<int32_t>(y) + clip->yScroll;
		return index != shown ? std::optional{index - shown} : std::nullopt;
	}

	[[nodiscard]] project::RowAddress row_at(project::ClipAddress /*clip*/, uint8_t y) const override {
		return shown_row_address(y);
	}

	[[nodiscard]] bind::FoldLayout fold_layout(project::ClipAddress address, bind::LaneWindow window) const override {
		bind::FoldLayout out{};
		::InstrumentClip* clip = instrument_clip(project::ClipId{address.clip_id});
		const int32_t length = clip != nullptr ? clip->getMaxLength() : 0;
		const automation::Columns columns = automation::Columns::over(window);
		for (int32_t x = 0; x <= kDisplayWidth; ++x) {
			const int32_t start = columns.pos(x);
			out.starts[x] = static_cast<uint32_t>(std::max<int32_t>(start, 0));
			if (x < kDisplayWidth) {
				out.past_end[x] = start >= length || !columns.defined(x);
			}
		}
		return out;
	}

	void fold_bars(project::ClipAddress address, bind::FoldBars& into) const override {
		::InstrumentClip* clip = instrument_clip(project::ClipId{address.clip_id});
		if (clip == nullptr || clip->output == nullptr) {
			return;
		}
		const bool kit = clip->output->type == OutputType::KIT;
		const deluge::ui::scenes::timeline::SquareEdges edges = song_clip_timeline().square_edges();
		for (int32_t i = 0; i < std::ssize(clip->noteRows); ++i) {
			::NoteRow& row = clip->noteRows[i];
			const std::optional<project::NoteRowAddress> named =
			    row.notes.empty() ? std::nullopt : bridge::address_of(*clip, row);
			const std::optional<bridge::RowTarget> target = named ? row_of(*named) : std::nullopt;
			if (!target) {
				continue;
			}
			std::array<SquareInfo, kDisplayWidth> info{};
			row.getRowSquareInfo(bridge::loop_length_of(*target), edges, info);
			// The clip view's colour for the row: a kit's by its index, a melodic row's by its pitch.
			const int32_t hue_index = (kit ? i : row.y()) + clip->colourOffset() + row.getColourOffset(clip);
			for (int32_t x = 0; x < kDisplayWidth; ++x) {
				const bind::SquareKind kind = info[x].squareType == SQUARE_NOTE_HEAD   ? bind::SquareKind::Head
				                              : info[x].squareType == SQUARE_NOTE_TAIL ? bind::SquareKind::Tail
				                              : info[x].squareType == SQUARE_BLURRED   ? bind::SquareKind::Blurred
				                                                                       : bind::SquareKind::None;
				if (kind == bind::SquareKind::None) {
					continue;
				}
				into.add({.x = static_cast<uint8_t>(x),
				          .kind = kind,
				          .highest = square_highest(row, info[x]),
				          .hue_index = hue_index});
			}
		}
	}
};

class HostVelocityEdits final : public bind::VelocityEdits {
public:
	bool set(project::NoteSpan note, uint8_t velocity) override {
		const std::optional<bridge::RowTarget> target = row_of(note.row);
		if (!target) {
			return false;
		}
		std::vector<edits::SetNoteVelocities::Entry> entries;
		for_each_note(*target->row, note, [&](Note& n) { entries.push_back({.pos = n.pos, .velocity = velocity}); });
		const bool changed = apply_velocities(note.row, std::move(entries));
		if (changed) {
			show_velocity(velocity != 0 ? bind::SeenVelocity{velocity} : std::nullopt);
			auditions().reassess_all(current_audition_clip());
		}
		return changed;
	}

	std::optional<uint8_t> scale(project::NoteSpan square, uint8_t highest) override {
		const std::optional<bridge::RowTarget> target = row_of(square.row);
		if (!target) {
			return std::nullopt;
		}
		Scaled s = scaled(*target->row, square, highest);
		const auto count = static_cast<uint32_t>(s.entries.size());
		if (!apply_velocities(square.row, std::move(s.entries))) {
			return std::nullopt;
		}
		const uint8_t mean = note_edit::mean_velocity(s.sum, count);
		show_velocity(count > 1   ? bind::SeenVelocity{bind::MixedVelocities{}}
		              : mean != 0 ? bind::SeenVelocity{mean}
		                          : std::nullopt);
		auditions().reassess_all(current_audition_clip());
		return mean;
	}

	void scale_step(bind::FoldStep step, uint8_t highest) override {
		const bind::ScaledStep one{.step = step, .highest = highest};
		ramp_steps(std::span{&one, 1});
	}

	void ramp(std::span<const bind::ScaledSquare> squares) override {
		if (squares.empty()) {
			return;
		}
		const std::optional<bridge::RowTarget> target = row_of(squares.front().square.row);
		if (!target) {
			return;
		}
		std::vector<edits::SetNoteVelocities::Entry> entries;
		for (const bind::ScaledSquare& square : squares) {
			Scaled s = scaled(*target->row, square.square, square.highest);
			entries.insert(entries.end(), s.entries.begin(), s.entries.end());
		}
		(void)apply_velocities(squares.front().square.row, std::move(entries));
	}

	void ramp_steps(std::span<const bind::ScaledStep> steps) override {
		// Each step's notes on every row whose loop reaches it, scaled by one ratio: the step's highest note over all
		// those rows becomes the step's velocity.
		for (const bind::ScaledStep& step : steps) {
			::InstrumentClip* clip = instrument_clip(project::ClipId{step.step.clip.clip_id});
			if (clip == nullptr) {
				continue;
			}
			const auto span = [&](const project::NoteRowAddress& row) {
				return project::NoteSpan{.row = row, .pos = step.step.pos, .length = step.step.end - step.step.pos};
			};
			uint8_t top = 0;
			for_each_row_reaching(*clip, step.step.pos, [&](::NoteRow& row, const project::NoteRowAddress& address) {
				for_each_note(row, span(address), [&](Note& note) {
					top = std::max<uint8_t>(top, static_cast<uint8_t>(note.getVelocity()));
				});
			});
			if (top == 0) {
				continue;
			}
			const RelativeScale scale{top, step.highest};
			for_each_row_reaching(*clip, step.step.pos, [&](::NoteRow& row, const project::NoteRowAddress& address) {
				std::vector<edits::SetNoteVelocities::Entry> entries;
				for_each_note(row, span(address), [&](Note& note) {
					entries.push_back({.pos = note.pos, .velocity = scale(static_cast<uint8_t>(note.getVelocity()))});
				});
				(void)apply_velocities(address, std::move(entries));
			});
		}
	}

	std::optional<uint8_t> nudge_step(bind::FoldStep step, int32_t offset) override {
		::InstrumentClip* clip = instrument_clip(project::ClipId{step.clip.clip_id});
		if (clip == nullptr) {
			return std::nullopt;
		}
		// Each note and each of its copies on the screens wrap editing spans moves by the offset from its own
		// velocity, so a copy edited apart keeps its difference.
		std::vector<project::NoteSpan> spans;
		for_each_row_reaching(*clip, step.pos, [&](::NoteRow&, const project::NoteRowAddress& address) {
			spans.push_back({.row = address, .pos = step.pos, .length = step.end - step.pos});
		});
		if (spans.empty() || currentSong == nullptr) {
			return std::nullopt;
		}
		edits::SetNoteParams edit{spans, {.param = project::NoteParam::VELOCITY, .offset = offset}};
		edits::Context ctx{*currentSong, currentSong->project};
		if (edits::apply(ctx, edit,
		                 edits::StepOpening{
		                     .type = ActionType::NOTE_EDIT, .addition = ActionAddition::ALLOWED, .require_step = true})
		    != Error::NONE) {
			return std::nullopt;
		}
		std::optional<uint8_t> highest;
		for_each_row_reaching(*clip, step.pos, [&](::NoteRow& row, const project::NoteRowAddress& address) {
			for_each_note(row, {.row = address, .pos = step.pos, .length = step.end - step.pos}, [&](Note& n) {
				highest = std::max<uint8_t>(highest.value_or(0), static_cast<uint8_t>(n.getVelocity()));
			});
		});
		return highest;
	}

	void clear_row(project::NoteRowAddress row) override {
		if (!row_of(row)) {
			return;
		}
		edits::Context ctx{*currentSong, currentSong->project};
		edits::ClearNoteRow edit{row, /*clearAutomation=*/false, /*clearSequenceAndMPE=*/true};
		(void)edits::apply(ctx, edit,
		                   edits::StepOpening{.type = ActionType::CLIP_CLEAR, .addition = ActionAddition::NOT_ALLOWED});
		(void)deluge::base::notify::notice_popup(l10n::String::STRING_FOR_NOTES_CLEARED, 0, false);
	}

	void end_step() override { actionLogger.closeAction(ActionType::NOTE_EDIT); }
};

class HostNoteHolds final : public bind::NoteHolds {
public:
	void hold(const bind::HeldNotes& held) override {
		const std::optional<bridge::RowTarget> target = row_of(held.notes.row);
		if (!target) {
			return;
		}
		(void)actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::ALLOWED);
		enterUIMode(UI_MODE_NOTES_PRESSED);
		::NoteRow& row = *target->row;
		::InstrumentClip* clip = target->clip;
		if (clip->output->type == OutputType::KIT) {
			shell_host::select_drum(row.drum);
		}
		// The knobs on the held notes' region: from the first note to the next note after the last, at least the
		// square.
		Note* first = row.notes.tryGet(row.notes.firstAtOrAfter(static_cast<int32_t>(held.first_note)));
		Note* last = first;
		for_each_note(row, held.notes, [&](Note& note) { last = &note; });
		if (first != nullptr && last != nullptr) {
			// The distance reads the clip's rows through the engine's note-row stack.
			alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
			const int32_t distance =
			    clip->getDistanceToNextNote(last, bridge::row_stack_of(memory, *currentSong, *clip, row));
			deluge::gui::shell_host::set_mod_region(
			    first->pos, std::max<uint32_t>(static_cast<uint32_t>(distance + last->pos - first->pos), held.width),
			    bridge::address_of(*clip, row));
		}
		// The MPE played while the note is held edits it.
		if (held.slot.has_value()) {
			shell_host::forget_held_note_expression(*held.slot);
			shell_host::mpe_capture_begin(*held.slot);
		}
		auditions().reassess(current_audition_clip(), held.y);
		// The squares under the held presses, as the clip screen reads them for the note editor's values
		shell_host::read_press_squares(row, bridge::loop_length_of(*target), held.y);
	}

	void set_default_velocity(project::ClipAddress clip, uint8_t velocity) override {
		::InstrumentClip* found = instrument_clip(project::ClipId{clip.clip_id});
		if (found != nullptr) {
			static_cast<Instrument*>(found->output)->setDefaultVelocity(velocity);
		}
	}

	void press_without_row(project::ClipAddress clip) override {
		::InstrumentClip* found = instrument_clip(project::ClipId{clip.clip_id});
		if (found != nullptr && found->output->type == OutputType::KIT) {
			shell_host::select_drum(nullptr);
		}
	}

	[[nodiscard]] bool note_from(project::NoteRowAddress row, uint32_t pos) const override {
		const std::optional<bridge::RowTarget> target = row_of(row);
		return target
		       && target->row->notes.tryGet(target->row->notes.firstAtOrAfter(static_cast<int32_t>(pos))) != nullptr;
	}

	void release(uint8_t y, bool last) override {
		// The probability editor's permanent popup goes with the press.
		deluge::base::notify::notice_cancel_popup();
		actionLogger.closeAction(ActionType::NOTE_NUDGE);
		forget_ended_presses();
		if (last) {
			close_edit_presses_if_none();
		}
		auditions().reassess(current_audition_clip(), y);
	}

	void end_press(uint8_t y) override {
		forget_ended_presses();
		close_edit_presses_if_none();
		if (!playbackHandler.isEitherClockActive()) {
			auditions().reassess(current_audition_clip(), y);
		}
	}
};

} // namespace

const bind::VelocityFacts& velocity_facts() {
	static constinit const HostVelocityFacts facts;
	return facts;
}

bind::VelocityEdits& velocity_edits() {
	static constinit HostVelocityEdits edits;
	return edits;
}

bind::NoteHolds& note_holds() {
	static constinit HostNoteHolds holds;
	return holds;
}

} // namespace deluge::gui::shell_host
