/// @file
/// @brief The host's MPE capture (`model/note/mpe_capture.h`): MPE input on a row whose notes the clip screen holds for
///        editing, written into those notes through `edits::SetParamValue`.
///
/// Each held press keeps the readings its MPE gives while it is the newest press, which the knobs' step-edit region
/// follows. A reading covers a quarter of a second: the X and Y values at the hardest pressure in it, and that
/// pressure. The note-off writes the oldest reading kept, about half a second back, else a newer one.

#include "gui/ui/shell_host/mpe_capture.h"
#include "gui/ui/shell_guest_knobs.h"
#include "gui/ui/shell_host/knob_focus.h"
#include "gui/ui/shell_runtime.h"
#include "model/note/held_region.h"
#include "ui/scenes/services/mod_knobs.h"

#include "board_config.h"
#include "definitions_cxx.hpp"
#include "gui/ui/note_edit_seam.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/param_address_for.h"
#include "model/edits/set_param_value.h"
#include "model/model_stack.h"
#include "model/note/mpe_capture.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "processing/engines/audio_engine.h"
#include "project/note_address.h"

#include "project/param_address.h"
import std.compat;

namespace deluge::gui::shell_host {
namespace {

namespace note_edit = deluge::gui::ui::note_edit;

/// @brief The expression dimension that is pressure.
constexpr size_t kPressure = 2;
/// @brief How many quarter-second readings a press keeps.
constexpr size_t kReadings = 3;
/// @brief A reading's span, in audio samples: a quarter of a second.
constexpr uint32_t kReadingSamples = kSampleRate >> 2;

/// @brief One quarter-second's expression: each dimension's value (16 bits) while the pressure was at its hardest.
struct Reading {
	std::array<int16_t, kNumExpressionDimensions> values{};
	/// Whether the reading holds a pressure; until then any pressure counts as its hardest.
	bool pressed = false;

	/// @return Whether @p pressure is at least the reading's hardest, so the values arriving with it are kept.
	[[nodiscard]] bool hardest(int16_t pressure) const { return !pressed || pressure >= values[kPressure]; }
};

/// @brief What one held press's MPE has given: its readings, newest first, and the pressure arriving now.
struct Capture {
	std::array<Reading, kReadings> readings{};
	int16_t pressure = 0;      ///< the latest pressure, which decides whether the other dimensions are kept
	uint32_t reading_from = 0; ///< the audio sample the newest reading began at
};

/// The captures, a slot each, and the press whose readings the MPE fills: the newest, which set the step-edit region.
/// The UI tier alone reads them, so they sit in SDRAM.
PLACE_SDRAM_BSS constinit std::array<Capture, note_edit::kSlots> captures;
PLACE_SDRAM_BSS constinit std::optional<uint8_t> newest_press;

/// @return The capture the MPE fills now; none before any press.
[[nodiscard]] Capture* filling() {
	return newest_press.has_value() ? &captures[*newest_press] : nullptr;
}

/// @brief The note-row stack for @p row, when the clip screen's held notes are on it and its expression params exist
///        (made first when @p make asks).
/// @return The stack with the expression params added; null otherwise.
[[nodiscard]] ModelStackWithParamCollection* held_row_expression(void* memory, project::NoteRowAddress row, bool make) {
	// With no step-edit region nothing is held for editing: the common case, answered before any lookup
	if (!deluge::model::mpe_notes_held()) {
		return nullptr;
	}
	ModelStackWithNoteRow* stack = deluge::bridge::row_stack_at(memory, *currentSong, row);
	if (stack == nullptr) {
		return nullptr;
	}
	NoteRow* note_row = stack->getNoteRowAllowNull();
	if (note_row == nullptr
	    || !deluge::gui::shell_host::step_edit_region_holds(*stack->getTimelineCounter(), *note_row)) {
		return nullptr;
	}
	if (make) {
		note_row->paramManager.ensureExpressionParamSetExists(); // a failure leaves no set, which is checked next
	}
	ParamCollectionSummary* summary = note_row->paramManager.getExpressionParamSetSummary();
	auto* params = static_cast<ExpressionParamSet*>(summary->paramCollection);
	return params != nullptr ? stack->addOtherTwoThingsAutomaticallyGivenNoteRow()->addParamCollection(params, summary)
	                         : nullptr;
}

/// @brief @p value written into expression dimension @p dimension over the step-edit region, as the knobs write.
void write_over_held_notes(ModelStackWithParamCollection& stack, int32_t dimension, int32_t value) {
	auto* params = static_cast<ExpressionParamSet*>(stack.paramCollection);
	ModelStackWithAutoParam* lane = stack.addAutoParam(dimension, &params->params[dimension]);
	const std::optional<project::ParamAddress> address = edits::addressFor(*lane);
	if (!address) {
		return;
	}
	edits::Context ctx{*currentSong, currentSong->project};
	edits::SetParamValue edit{*address,
	                          value,
	                          deluge::gui::ui::userWriteWhileRecording(),
	                          static_cast<int32_t>(deluge::gui::shell_host::mod_pos()),
	                          static_cast<int32_t>(deluge::gui::shell_host::mod_length()),
	                          edits::SetParamValue::Resolve::EXACT};
	(void)edits::apply(ctx, edit);
}

} // namespace

void mpe_capture_begin(uint8_t slot) {
	if (slot >= note_edit::kSlots) {
		return;
	}
	captures[slot] = Capture{.reading_from = AudioEngine::audioSampleTimer};
	newest_press = slot;
}

} // namespace deluge::gui::shell_host

namespace deluge::model {

std::optional<HeldRegion> held_region_for(const TimelineCounter& counter) {
	if (!gui::shell_host::step_edit_region_holds(counter)) {
		return std::nullopt;
	}
	const ui::scenes::services::ModKnobs& knobs = gui::ui::sharedModKnobs();
	return HeldRegion{.pos = knobs.mod_pos(), .length = knobs.mod_length()};
}

namespace host = deluge::gui::shell_host;

bool mpe_notes_held() {
	return currentSong != nullptr && deluge::gui::shell_host::mod_length() != 0;
}

void mpe_note_on(project::NoteRowAddress row, std::span<const int16_t, kNumExpressionDimensions> values) {
	alignas(ModelStackWithParamCollection) char memory[MODEL_STACK_MAX_SIZE];
	if (host::held_row_expression(memory, row, /*make=*/true) == nullptr) {
		return;
	}
	if (host::Capture* capture = host::filling()) {
		std::ranges::copy(values, capture->readings[0].values.begin());
		capture->readings[0].pressed = true;
	}
}

bool mpe_value(project::NoteRowAddress row, int32_t dimension, int32_t value) {
	alignas(ModelStackWithParamCollection) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithParamCollection* stack = host::held_row_expression(memory, row, /*make=*/false);
	if (stack == nullptr) {
		return false;
	}
	if (host::Capture* capture = host::filling()) {
		// A new quarter-second's reading starts from the last one's X and Y, with no pressure yet
		if (AudioEngine::audioSampleTimer - capture->reading_from >= host::kReadingSamples) {
			capture->reading_from += host::kReadingSamples;
			std::ranges::copy_backward(capture->readings.begin(), capture->readings.end() - 1, capture->readings.end());
			capture->readings[0].values[host::kPressure] = 0;
			capture->readings[0].pressed = true;
			capture->pressure = 0;
		}
		const auto reading = static_cast<int16_t>(value >> 16);
		if (dimension == static_cast<int32_t>(host::kPressure)) {
			capture->pressure = reading;
		}
		if (capture->readings[0].hardest(capture->pressure)) {
			capture->readings[0].values[dimension] = reading;
			if (dimension == static_cast<int32_t>(host::kPressure)) {
				capture->readings[0].pressed = true;
			}
		}
	}
	// An edit of the held notes: they are not deleted on release
	deluge::gui::ui::note_edit::mark_turned();
	host::write_over_held_notes(*stack, dimension, value);
	return true;
}

void mpe_note_off(project::NoteRowAddress row) {
	alignas(ModelStackWithParamCollection) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithParamCollection* stack = host::held_row_expression(memory, row, /*make=*/false);
	const host::Capture* capture = host::filling();
	if (stack == nullptr || capture == nullptr) {
		return;
	}
	// The oldest reading with a pressure: the hardest press about half a second back, else a newer one
	const auto kept = std::ranges::find_if(capture->readings.rbegin(), capture->readings.rend(),
	                                       [](const host::Reading& reading) { return reading.pressed; });
	if (kept == capture->readings.rend()) {
		return;
	}
	for (int32_t dimension = 0; dimension < kNumExpressionDimensions; dimension++) {
		host::write_over_held_notes(*stack, dimension, static_cast<int32_t>(kept->values[dimension]) << 16);
	}
	deluge::gui::ui::note_edit::mark_turned();
}

} // namespace deluge::model
