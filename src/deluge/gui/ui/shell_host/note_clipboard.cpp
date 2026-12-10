/// @file
/// @brief The host's `NoteClipboard` and the pattern files: the clipboard is held here, one copy for the clip view's
///        gestures, the scenes, the pattern browsers' write and read, and the automation editor. A copy reads the
///        clip's rows as the clip view shows them; a paste resolves each copied row to the row it lands on by address
///        and writes it with `PasteNoteRow`, after `ClearArea` (or a drum's `ClearRowArea`) when it overwrites; an
///        automation paste is `PasteParamAutomation`. A pattern file is the notes clipboard written out, in the form
///        `kPatternFileVersion` names, and read back into it.

#include "gui/ui/shell_host/note_clipboard.h"

#include "board_config.h"
#include "definitions_cxx.hpp"
#include "gui/l10n/l10n.h"
#include "gui/ui/note_edit_seam.h"
#include "gui/ui/root_knobs.h"
#include "gui/ui/shell_host/clip_lookup.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_helpers.h"
#include "gui/views/instrument_clip_view.h"
#include "hid/display/display.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/edits/clear_clip.h"
#include "model/edits/clear_note_row.h"
#include "model/edits/clip_length.h"
#include "model/edits/edit.h"
#include "model/edits/paste_note_row.h"
#include "model/edits/paste_param_automation.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_param_value.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/project_bridge/param_selection.h"
#include "model/project_bridge/param_stack.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param.h"
#include "modulation/automation/copied_param_automation.h"
#include "playback/mode/playback_mode.h"
#include "playback/playback_handler.h"
#include "project/note_address.h"
#include "project/topology/ids.h"
#include "storage/storage_manager.h"
#include "ui/scenes/bind/ports/note_clipboard.h"
#include "util/audio_format_helpers.h"
#include "util/c_string.h"
#include "util/exceptions.h"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <etl/string.h>

namespace deluge::gui::shell_host {

namespace bind = deluge::ui::scenes::bind;

namespace {

/// @brief The pattern file version a write names and a read requires.
constexpr const char* kPatternFileVersion = "0.0.1";
/// @brief One note in a pattern file: position and length (8 hex digits each), velocity, lift, probability (2 each),
///        packed iterance (4), fill (2).
constexpr int32_t kNoteHexLength = 28;
/// @brief The most notes a pattern file's row may ask for: as many as a 32-bit allocation could hold.
constexpr size_t kMostNotesInARow = std::numeric_limits<int32_t>::max() / sizeof(Note);

/// @brief One row's copied notes, owned: allocated once at their count and read as a span. It keeps its count
///        rather than deriving it from two pointers, which for a 24-byte note is a division the A9 has no instruction
///        for.
class NoteRun {
public:
	NoteRun() = default;
	/// @param count How many notes, each value-initialised.
	explicit NoteRun(size_t count) : notes_(count != 0 ? std::make_unique<Note[]>(count) : nullptr), count_(count) {}
	/// @brief Takes @p other's notes, leaving it empty: no count over a null pointer.
	NoteRun(NoteRun&& other) noexcept : notes_(std::move(other.notes_)), count_(std::exchange(other.count_, 0)) {}
	NoteRun& operator=(NoteRun&& other) noexcept {
		notes_ = std::move(other.notes_);
		count_ = std::exchange(other.count_, 0);
		return *this;
	}
	NoteRun(const NoteRun&) = delete;
	NoteRun& operator=(const NoteRun&) = delete;
	~NoteRun() = default;

	[[nodiscard]] std::span<Note> notes() { return {notes_.get(), count_}; }
	[[nodiscard]] std::span<const Note> notes() const { return {notes_.get(), count_}; }
	/// @brief Keep the first @p count notes alone.
	void keep_first(size_t count) { count_ = std::min(count_, count); }

private:
	std::unique_ptr<Note[]> notes_;
	size_t count_ = 0;
};

/// @brief One row of copied notes.
struct CopiedRow {
	NoteRun notes;                ///< from the copied window's start, each cut at its end
	int16_t y_display = 0;        ///< the pad row it showed on; 0 for a kit's selected drum copied alone
	int16_t y_note = 0;           ///< its row's y: a melodic row's pitch
	int8_t accidental_offset = 0; ///< semitones from the in-scale row it showed beside (an accidental)
};
#if defined(__arm__)
// A power of two, so the clipboard's vector of rows sizes, grows and frees itself with shifts, not divisions.
static_assert(std::has_single_bit(sizeof(CopiedRow)), "CopiedRow's size must stay a power of two");
#endif

/// @brief The notes clipboard: the rows copied, and the window and scale they were copied from.
struct CopiedNotes {
	int32_t width = 0;                ///< the copied window's width, in ticks
	ScaleType scale_type{};           ///< the source clip's scale
	int16_t y_note_of_bottom_row = 0; ///< the pitch the source clip showed on its bottom pad row
	std::vector<CopiedRow> rows;      ///< rows with notes in the window, bottom to top as the clip held them
};

/// @brief Copied automation, its nodes freed with it.
class AutomationClip {
public:
	AutomationClip() = default;
	~AutomationClip() { forget(); }
	AutomationClip(const AutomationClip&) = delete;
	AutomationClip& operator=(const AutomationClip&) = delete;

	/// @brief Drop the nodes held.
	void forget() {
		if (copied_.nodes != nullptr) {
			delugeDealloc(copied_.nodes);
			copied_.nodes = nullptr;
			copied_.numNodes = 0;
		}
	}
	[[nodiscard]] bool holds() const { return copied_.nodes != nullptr; }
	[[nodiscard]] CopiedParamAutomation& copied() { return copied_; }

private:
	CopiedParamAutomation copied_{};
};

/// @return @p clip's kit, or null for a melodic clip.
[[nodiscard]] Kit* kit_of(InstrumentClip& clip) {
	return clip.output != nullptr && clip.output->type == OutputType::KIT ? static_cast<Kit*>(clip.output) : nullptr;
}

/// @return The current clip as an instrument clip when @p address names it; null otherwise.
[[nodiscard]] InstrumentClip* instrument_clip_at(project::ClipAddress address) {
	Clip* clip = current_clip_at(address);
	return clip != nullptr && clip->type == ClipType::INSTRUMENT ? static_cast<InstrumentClip*>(clip) : nullptr;
}

/// @brief Write @p notes to @p writer as a pattern file.
void write_pattern_file(Serializer& writer, const CopiedNotes& notes) {
	writer.writeOpeningTag("pattern");
	writer.writeOpeningTagBeginning("attributes");
	writer.writeAttribute("patternVersion", kPatternFileVersion);
	writer.writeAttribute("screenWidth", notes.width);
	writer.writeAttribute("scaleType", static_cast<int32_t>(notes.scale_type));
	writer.writeAttribute("yNoteOfBottomRow", notes.y_note_of_bottom_row);
	writer.closeTag();
	writer.writeArrayStart("noteRows");
	for (const CopiedRow& row : notes.rows) {
		writer.writeOpeningTagBeginning("noteRow");
		writer.writeAttribute("numNotes", static_cast<int32_t>(row.notes.notes().size()));
		writer.writeAttribute("yNote", row.y_note);
		writer.writeAttribute("yDisplay", row.y_display);
		writer.insertCommaIfNeeded();
		writer.write("\n");
		writer.printIndents();
		writer.writeTagNameAndSeperator("noteDataWithSplitProb");
		writer.write("\"0x");
		for (Note note : row.notes.notes()) {
			char buffer[9];
			intToHex(note.pos, buffer);
			writer.write(buffer);
			intToHex(note.getLength(), buffer);
			writer.write(buffer);
			intToHex(note.getVelocity(), buffer, 2);
			writer.write(buffer);
			intToHex(note.getLift(), buffer, 2);
			writer.write(buffer);
			intToHex(note.getProbability(), buffer, 2);
			writer.write(buffer);
			intToHex(note.getIterance().packed(), buffer, 4);
			writer.write(buffer);
			intToHex(note.getFill(), buffer, 2);
			writer.write(buffer);
		}
		writer.write("\"");
		writer.closeTag();
	}
	writer.writeArrayEnding("noteRows");
	writer.writeClosingTag("pattern");
}

/// @brief A pattern file's notes: one row's hex note data, read into @p notes from @p filled on, which it advances;
///        notes past the span's end are read and dropped.
void read_note_data(Deserializer& reader, std::span<Note> notes, size_t& filled) {
	if (!reader.prepareToReadTagOrAttributeValueOneCharAtATime()) {
		return;
	}
	char const* first = reader.readNextCharsOfTagOrAttributeValue(2);
	if (first == nullptr || *reinterpret_cast<const uint16_t*>(first) != charsToIntegerConstant('0', 'x')) {
		return;
	}
	// The whole value is consumed; notes past the count `numNotes` gave (or with none given) are dropped.
	while (char const* hex = reader.readNextCharsOfTagOrAttributeValue(kNoteHexLength)) {
		if (filled >= notes.size()) {
			continue;
		}
		Note& note = notes[filled++];
		note.pos = static_cast<int32_t>(hexToIntFixedLength(hex, 8));
		note.length = static_cast<int32_t>(hexToIntFixedLength(&hex[8], 8));
		note.velocity = hexToIntFixedLength(&hex[16], 2);
		uint8_t lift = hexToIntFixedLength(&hex[18], 2);
		if (lift == 0 || lift > 127) {
			lift = kDefaultLiftValue;
		}
		note.lift = lift;
		note.probability = hexToIntFixedLength(&hex[20], 2);
		note.iterance = project::Iterance::from_packed(hexToIntFixedLength(&hex[22], 4));
		note.fill = hexToIntFixedLength(&hex[26], 2);
	}
}

/// @brief A pattern file's rows, appended to @p rows.
void read_note_rows(Deserializer& reader, std::vector<CopiedRow>& rows) {
	char const* tag = nullptr;
	while (*(tag = reader.readNextTagOrAttributeName())) {
		if (std::strcmp(tag, "noteRow") != 0) {
			continue;
		}
		CopiedRow& row = rows.emplace_back();
		size_t filled = 0;
		while (*(tag = reader.readNextTagOrAttributeName())) {
			if (!std::strcmp(tag, "numNotes")) {
				// The file is untrusted: a repeated count starts the row again, and a count below one allots none. A
				// count too large to allocate fails as the allocation, out of memory.
				const int32_t count = reader.readTagOrAttributeValueInt();
				row.notes = NoteRun(count > 0 ? std::min(static_cast<size_t>(count), kMostNotesInARow) : 0);
				filled = 0;
			}
			else if (!std::strcmp(tag, "yNote")) {
				row.y_note = static_cast<int16_t>(reader.readTagOrAttributeValueInt());
			}
			else if (!std::strcmp(tag, "yDisplay")) {
				row.y_display = static_cast<int16_t>(reader.readTagOrAttributeValueInt());
			}
			else if (!std::strcmp(tag, "noteDataWithSplitProb")) {
				read_note_data(reader, row.notes.notes(), filled);
			}
		}
		row.notes.keep_first(filled);
	}
}

class HostNoteClipboard final : public bind::NoteClipboard {
public:
	bool copy_notes(bind::ClipWindow window, bool selected_drum_only) override {
		return copy(window, selected_drum_only, nullptr);
	}

	bool paste_notes(bind::ClipWindow window, bool overwrite) override {
		return paste(window, {.overwrite = overwrite}, false);
	}

	bool copy_automation(bind::ClipWindow window, uint8_t mod_encoder) override {
		knob_.forget();
		if (window.start == window.end) {
			return false;
		}
		const std::optional<project::ParamAddress> address = gui::ui::root_knobs::knob_address(mod_encoder);
		if (!address) {
			return false;
		}
		// The knob's param as a read shows it: the take's while the arrangement records the clip.
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		return copy_lane(knob_, bridge::paramStackFollowingTake(*currentSong, *address, memory), window.start,
		                 window.end);
	}

	bool paste_automation(bind::ClipWindow window, uint8_t mod_encoder) override {
		if (!knob_.holds()) {
			display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_NO_AUTOMATION_TO_PASTE));
			return false;
		}
		if (window.end == window.start) {
			return false;
		}
		// The knob's param, made where it is a cable not made yet, in the take while the arrangement records.
		const std::optional<project::ParamAddress> address = gui::ui::root_knobs::knob_address(mod_encoder);
		if (!address || !paste_lane(knob_, *address, window.start, window.end, edits::SetParamValue::Resolve::WRITE)) {
			display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_CANT_PASTE_AUTOMATION));
			return false;
		}
		pasted_automation();
		return true;
	}

	[[nodiscard]] bool holds_notes() const override { return !notes_.rows.empty(); }
	[[nodiscard]] bool holds_automation() const override { return knob_.holds(); }

	/// @brief The window's notes copied, and written to @p writer as a pattern file when given.
	bool copy(bind::ClipWindow window, bool selected_drum_only, Serializer* writer) {
		if (writer != nullptr) {
			writer->reset();
		}
		notes_.rows.clear();
		InstrumentClip* clip = instrument_clip_at(window.clip);
		if (clip == nullptr) {
			return false;
		}
		notes_.width = window.end - window.start;
		if (notes_.width == 0) {
			return false;
		}
		notes_.scale_type = clip->getScaleType();
		notes_.y_note_of_bottom_row = static_cast<int16_t>(clip->getYNoteFromYDisplay(0, currentSong));
		try {
			copy_rows(*clip, window, selected_drum_only);
		} catch (deluge::exception&) {
			notes_.rows.clear();
			display->displayError(Error::INSUFFICIENT_RAM);
			return false;
		}
		if (writer != nullptr) {
			write_pattern_file(*writer, notes_);
			display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_PATTERN_SAVED));
		}
		else {
			display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_NOTES_COPIED));
		}
		return true;
	}

	/// @brief A pattern file read into the notes clipboard, then pasted as @p paste says.
	Error read(Deserializer& reader, bind::ClipWindow window, PatternPaste paste_as) {
		reader.match('{');
		notes_.rows.clear();
		if (window.end == window.start) {
			return Error::NONE;
		}
		try {
			char const* tag = nullptr;
			while (*(tag = reader.readNextTagOrAttributeName())) {
				if (!std::strcmp(tag, "attributes")) {
					// An attribute the file leaves out keeps the clipboard's.
					while (*(tag = reader.readNextTagOrAttributeName())) {
						if (!std::strcmp(tag, "patternVersion")) {
							std::string version;
							reader.readTagOrAttributeValueString(version);
							if (version != kPatternFileVersion) {
								display->displayError(Error::INVALID_PATTERN_VERSION);
								return Error::INVALID_PATTERN_VERSION;
							}
						}
						else if (!std::strcmp(tag, "scaleType")) {
							notes_.scale_type = static_cast<ScaleType>(reader.readTagOrAttributeValueInt());
						}
						else if (!std::strcmp(tag, "yNoteOfBottomRow")) {
							notes_.y_note_of_bottom_row = static_cast<int16_t>(reader.readTagOrAttributeValueInt());
						}
						else if (!std::strcmp(tag, "screenWidth")) {
							notes_.width = reader.readTagOrAttributeValueInt();
						}
					}
				}
				else if (!std::strcmp(tag, "noteRows")) {
					read_note_rows(reader, notes_.rows);
				}
			}
		} catch (deluge::exception&) {
			notes_.rows.clear();
			display->displayError(Error::INSUFFICIENT_RAM);
			return Error::INSUFFICIENT_RAM;
		}
		(void)paste(window, paste_as, true);
		return Error::NONE;
	}

	/// @brief The automation editor's copy, into its own clipboard.
	void copy_editor_lane(std::optional<project::ParamAddress> lane, int32_t start, int32_t end) {
		editor_.forget();
		if (start == end) {
			return;
		}
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		(void)copy_lane(editor_, lane ? bridge::paramStackExact(*currentSong, *lane, memory) : nullptr, start, end);
	}

	/// @brief The automation editor's paste, from its own clipboard.
	bool paste_editor_lane(std::optional<project::ParamAddress> lane, int32_t start, int32_t end) {
		if (!editor_.holds()) {
			display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_NO_AUTOMATION_TO_PASTE));
			return false;
		}
		if (end == start) {
			return false;
		}
		if (!lane) {
			display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_CANT_PASTE_AUTOMATION));
			return false;
		}
		(void)paste_lane(editor_, *lane, start, end, edits::SetParamValue::Resolve::EXACT);
		pasted_automation();
		return true;
	}

	/// @brief Every clipboard emptied.
	void forget() {
		notes_ = {};
		knob_.forget();
		editor_.forget();
	}

private:
	/// @brief The rows of @p clip with notes in @p window, as the clip view shows them, into the clipboard: the rows
	///        with a held audition alone while one is held; a kit's selected drum alone with @p selected_drum_only.
	void copy_rows(InstrumentClip& clip, bind::ClipWindow window, bool selected_drum_only) {
		Kit* const kit = kit_of(clip);
		const bool auditioned_only = gui::ui::note_edit::auditioned_count() > 0;
		// Walked with a counter: sizing the rows' vector would divide by a row's size, which the A9 has no instruction
		// for.
		int32_t i = -1;
		for (NoteRow& row : clip.noteRows) {
			i++;
			int32_t y_display = 0;
			int32_t accidental_offset = 0;
			if (kit != nullptr) {
				y_display = i - clip.yScroll;
			}
			else {
				// An accidental is copied with the in-scale row it shows beside.
				accidental_offset = row.y() - clip.getDisplayAnchorYNote(row.y(), currentSong);
				y_display =
				    currentSong->project.scale.key.getYVisualFromYNote(row.y() - accidental_offset, clip.inScaleMode)
				    - clip.yScroll;
			}
			if (auditioned_only
			    && (y_display < 0 || y_display >= kDisplayHeight
			        || !gui::ui::note_edit::row_auditioned(static_cast<uint8_t>(y_display)))) {
				continue;
			}
			if (kit != nullptr && selected_drum_only) {
				if (row.drum != kit->selected_drum()) {
					continue;
				}
				y_display = 0;
			}
			const int32_t first = row.notes.firstAtOrAfter(window.start);
			const int32_t past = row.notes.firstAtOrAfter(window.end);
			if (past <= first) {
				continue;
			}
			CopiedRow& copied =
			    notes_.rows.emplace_back(CopiedRow{.notes = NoteRun(static_cast<size_t>(past - first)),
			                                       .y_display = static_cast<int16_t>(y_display),
			                                       .y_note = static_cast<int16_t>(row.y()),
			                                       .accidental_offset = static_cast<int8_t>(accidental_offset)});
			std::span<Note> out = copied.notes.notes();
			for (int32_t n = first; n < past; n++) {
				const Note& source = row.notes[n];
				Note& note = out[n - first];
				note = source;
				note.pos = source.pos - window.start;
				// The tail past the window's end is not copied.
				note.length = std::min(source.length, window.end - source.pos);
			}
		}
	}

	/// @brief The notes clipboard pasted over @p window as @p paste_as says, in a `PATTERN_PASTE` step for a pattern
	///        file (@p from_file), else a `NOTES_PASTE` step.
	bool paste(bind::ClipWindow window, PatternPaste paste_as, bool from_file) {
		if (notes_.rows.empty()) {
			return false;
		}
		InstrumentClip* clip = instrument_clip_at(window.clip);
		if (clip == nullptr) {
			return false;
		}
		const int32_t start = window.start;
		int32_t end = window.end;
		const int32_t width = end - start;
		if (width == 0) {
			return false;
		}
		const ScaleType pasted_scale = clip->getScaleType();
		float scale_factor = static_cast<float>(width) / static_cast<uint32_t>(notes_.width);
		if (paste_as.no_scaling) {
			scale_factor = 1;
			// The clip takes the pattern's width, and the view zooms out to show it all.
			if ((width > notes_.width
			     && static_cast<uint32_t>(notes_.width) <= static_cast<uint32_t>(kMaxSequenceLength))
			    || (width < notes_.width && notes_.width > 0)) {
				set_clip_length(*clip, notes_.width);
			}
			(void)views::clip_zoom_to_max();
			end = views::clip_pos_from_square(kDisplayWidth);
		}

		Action* const step = from_file
		                         ? actionLogger.getNewAction(ActionType::PATTERN_PASTE, ActionAddition::ALLOWED)
		                         : actionLogger.getNewAction(ActionType::NOTES_PASTE, ActionAddition::NOT_ALLOWED);
		edits::Context ctx{*currentSong, currentSong->project};
		const bool drum_alone = paste_as.selected_drum_only;
		if (paste_as.overwrite && !drum_alone) {
			edits::ClearArea clear{window.clip, start, end};
			if (edits::apply(ctx, clear, step) != Error::NONE) {
				return out_of_memory();
			}
		}

		if (Kit* const kit = kit_of(*clip)) {
			// The clip's rows are found by walking on from the last one found (the copied rows run bottom to top, so
			// it is one pass); its row count, a division the A9 has no instruction for, is never needed.
			auto cursor = clip->noteRows.begin();
			int32_t cursor_index = 0;
			const auto row_at = [&](int32_t index) -> NoteRow* {
				if (index < cursor_index) {
					cursor = clip->noteRows.begin();
					cursor_index = 0;
				}
				while (cursor_index < index && cursor != clip->noteRows.end()) {
					++cursor;
					++cursor_index;
				}
				return cursor != clip->noteRows.end() ? &*cursor : nullptr;
			};
			for (const CopiedRow& copied : notes_.rows) {
				const int32_t index = copied.y_display + clip->yScroll;
				if (index < 0) {
					continue;
				}
				NoteRow* target = row_at(index);
				if (target == nullptr) {
					break;
				}
				if (drum_alone) {
					// The selected drum's row: its place in the kit's drums is not its place in the clip's rows.
					Drum* const selected = kit->selected_drum();
					target = selected != nullptr ? clip->getNoteRowForDrum(selected) : nullptr;
					if (target == nullptr) {
						break;
					}
				}
				const std::optional<project::NoteRowAddress> row = bridge::address_of(*clip, *target);
				if (!row) {
					continue;
				}
				if (paste_as.overwrite && drum_alone) {
					edits::ClearRowArea clear{*row, start, end - start};
					if (edits::apply(ctx, clear, step) != Error::NONE) {
						return out_of_memory();
					}
				}
				if (!paste_row(ctx, *row, copied, scale_factor, start, end, step)) {
					return out_of_memory();
				}
			}
		}
		else {
			// From or to a clip with a scale and the other without (neither a kit), the pitches are kept rather than
			// the scale steps.
			const bool keep_pitches = notes_.scale_type != ScaleType::KIT && notes_.scale_type != pasted_scale;
			for (const CopiedRow& copied : notes_.rows) {
				const int32_t pitch =
				    keep_pitches
				        ? clip->getYNoteFromYDisplay(0, currentSong) + copied.y_note - notes_.y_note_of_bottom_row
				        : clip->getYNoteFromYDisplay(copied.y_display, currentSong) + copied.accidental_offset;
				NoteRow* target = clip->getNoteRowForYNote(pitch);
				if (target == nullptr) {
					// The row is made in the step the paste opens, as main makes it
					target = clip->create_note_row_for_pitch(pitch);
				}
				if (target == nullptr) {
					return out_of_memory();
				}
				const std::optional<project::NoteRowAddress> row = bridge::address_of(*clip, *target);
				if (row && !paste_row(ctx, *row, copied, scale_factor, start, end, step)) {
					return out_of_memory();
				}
			}
		}

		instrumentClipView.recalculateColours();
		uiNeedsRendering(&instrumentClipView);
		if (paste_as.preview_only) {
			show_preview_widths();
		}
		else {
			actionLogger.closeAction(ActionType::PATTERN_PASTE);
			display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_NOTES_PASTED));
		}
		return true;
	}

	/// @brief @p copied pasted onto @p row over [@p start, @p end) in @p step.
	static bool paste_row(edits::Context& ctx, project::NoteRowAddress row, const CopiedRow& copied, float scale_factor,
	                      int32_t start, int32_t end, Action* step) {
		edits::PasteNoteRow edit{row, copied.notes.notes(), scale_factor, start, end};
		return edits::apply(ctx, edit, step) == Error::NONE;
	}

	/// @brief The current clip's length set to @p length, as a turn of the pattern paste being built.
	static void set_clip_length(InstrumentClip& clip, int32_t length) {
		edits::Context ctx{*currentSong, currentSong->project};
		edits::SetClipLength edit{project::ClipAddress{clip.id()}, static_cast<uint32_t>(length)};
		(void)edits::apply_clip_length(ctx, edit, project::ClipId{clip.id()}, static_cast<uint32_t>(length));
	}

	/// @brief A preview's popup: the pattern's width and the view's zoom as note lengths, when they differ.
	void show_preview_widths() const {
		const uint32_t zoom = currentSong->persistentView.xZoom[NAVIGATION_CLIP];
		const int32_t copied_zoom = notes_.width / kDisplayWidth;
		if (copied_zoom == static_cast<int32_t>(zoom)) {
			return;
		}
		char buffer[29];
		etl::string<30> from;
		etl::string<30> to;
		currentSong->getNoteLengthName(from, copied_zoom, "-notes", true);
		currentSong->getNoteLengthName(to, zoom, "-notes", true);
		snprintf(buffer, sizeof(buffer), "%s -> %s", from.data(), to.data());
		display->displayPopup(buffer, 5);
	}

	/// @brief The paste ran out of memory: said so, and the paste stops where it got to.
	static bool out_of_memory() {
		display->displayError(Error::INSUFFICIENT_RAM);
		return false;
	}

	/// @brief @p lane's automation over [@p start, @p end) copied into @p into; a popup says whether there was any.
	static bool copy_lane(AutomationClip& into, ModelStackWithAutoParam* lane, int32_t start, int32_t end) {
		if (lane != nullptr && lane->autoParam != nullptr) {
			lane->autoParam->copy(start, end, &into.copied(), bridge::isCableCollection(lane->paramCollection), lane);
			if (into.holds()) {
				display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_AUTOMATION_COPIED));
				return true;
			}
		}
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_NO_AUTOMATION_TO_COPY));
		return false;
	}

	/// @brief @p from pasted onto @p lane over [@p start, @p end), scaled to it, found as @p resolve says.
	static bool paste_lane(AutomationClip& from, project::ParamAddress lane, int32_t start, int32_t end,
	                       edits::SetParamValue::Resolve resolve) {
		const float scale_factor = static_cast<float>(end - start) / from.copied().width;
		edits::Context ctx{*currentSong, currentSong->project};
		edits::PasteParamAutomation paste{lane, start, end, scale_factor, &from.copied(), resolve};
		return edits::apply(ctx, paste) == Error::NONE;
	}

	/// @brief The popup after an automation paste, and a playing song's automation re-read.
	static void pasted_automation() {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_AUTOMATION_PASTED));
		if (playbackHandler.isEitherClockActive()) {
			currentPlaybackMode->reversionDone();
		}
	}

	CopiedNotes notes_;
	AutomationClip knob_;   ///< the clip view's knobs' automation
	AutomationClip editor_; ///< the automation view's editor's automation
};

/// @brief The host's clipboard.
[[nodiscard]] HostNoteClipboard& host() {
	static constinit HostNoteClipboard clipboard;
	return clipboard;
}

/// @brief Where the clip view's gestures below send their calls: the host's, or a spec's recording fake. Only the UI
///        tier reads it, so it sits in SDRAM.
PLACE_SDRAM_BSS constinit bind::NoteClipboard* routed = nullptr;

[[nodiscard]] bind::NoteClipboard& gestures() {
	return routed != nullptr ? *routed : host();
}

} // namespace

bind::NoteClipboard& note_clipboard() {
	return host();
}

void route_note_clipboard(bind::NoteClipboard* clipboard) {
	routed = clipboard;
}

bind::ClipWindow shown_clip_window() {
	const Clip* clip = currentSong != nullptr ? currentSong->getCurrentClip() : nullptr;
	return {.clip = {.clip_id = clip != nullptr ? clip->id() : 0},
	        .start = views::clip_pos_from_square(0),
	        .end = views::clip_pos_from_square(kDisplayWidth)};
}

bool copy_shown_notes() {
	return gestures().copy_notes(shown_clip_window(), false);
}

bool paste_shown_notes(bool overwrite) {
	return gestures().paste_notes(shown_clip_window(), overwrite);
}

bool copy_knob_automation(uint8_t mod_encoder) {
	return gestures().copy_automation(shown_clip_window(), mod_encoder);
}

bool paste_knob_automation(uint8_t mod_encoder) {
	return gestures().paste_automation(shown_clip_window(), mod_encoder);
}

void write_pattern(Serializer& writer, bind::ClipWindow window, bool selected_drum_only) {
	(void)host().copy(window, selected_drum_only, &writer);
}

Error read_pattern(Deserializer& reader, bind::ClipWindow window, PatternPaste paste) {
	return host().read(reader, window, paste);
}

void clear_for_pattern(bool selected_drum_only) {
	InstrumentClip* const clip = getCurrentInstrumentClip();
	if (clip == nullptr) {
		return;
	}
	// One step with the visit's pastes, so undoing the visit puts the cleared notes back.
	Action* const step = actionLogger.getNewAction(ActionType::PATTERN_PASTE, ActionAddition::ALLOWED);
	edits::Context ctx{*currentSong, currentSong->project};
	// The notes and their expression go; the automation stays, as an overwriting paste leaves it.
	if (!selected_drum_only) {
		edits::ClearClip edit{project::ClipAddress{clip->id()}, false, true};
		(void)edits::apply(ctx, edit, step);
		return;
	}
	// A drum's visit is that drum's row alone: the kit's other drums keep their notes.
	Kit* const kit = kit_of(*clip);
	Drum* const selected = kit != nullptr ? kit->selected_drum() : nullptr;
	const NoteRow* const row = selected != nullptr ? clip->getNoteRowForDrum(selected) : nullptr;
	if (const std::optional<project::NoteRowAddress> address =
	        row != nullptr ? bridge::address_of(*clip, *row) : std::nullopt) {
		edits::ClearNoteRow edit{*address, false, true};
		(void)edits::apply(ctx, edit, step);
	}
}

void copy_lane_automation(std::optional<project::ParamAddress> lane, int32_t start, int32_t end) {
	host().copy_editor_lane(lane, start, end);
}

bool paste_lane_automation(std::optional<project::ParamAddress> lane, int32_t start, int32_t end) {
	return host().paste_editor_lane(lane, start, end);
}

void forget_note_clipboard() {
	host().forget();
}

} // namespace deluge::gui::shell_host
