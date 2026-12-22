#pragma once
/// @file
/// @brief A note row's MPE (expression) lanes for the note-edit specs: a value written over a region, a value read at
///        a position, outside any undo step.

#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param.h"
#include "modulation/automation/lane_ops.h"
#include "modulation/params/param_collection_summary.h"
#include "modulation/params/param_set.h"
#include "processing/players/playing_value.h"
#include "project/interpolation.h"
#include "project/lane_write_scope.h"
#include "project/note_address.h"
#include "project/while_recording.h"

#include <cstdint>
#include <optional>

namespace deluge::ui::test::note_expression {

/// @brief The expression dimension the MPE examples write.
inline constexpr int32_t kPressure = 2;

/// @return A 16-bit reading as the expression param stores it.
constexpr int32_t stored(int32_t reading) {
	return reading << 16;
}

/// @brief Expression dimension @p dimension of @p row set to @p value over [@p pos, @p pos + @p length).
inline void set_expression(project::NoteRowAddress row, int32_t dimension, uint32_t pos, uint32_t length,
                           int32_t value) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* stack = deluge::bridge::row_stack_at(memory, *currentSong, row);
	NoteRow* note_row = stack->getNoteRow();
	(void)note_row->paramManager.ensureExpressionParamSetExists(false);
	ParamCollectionSummary* summary = note_row->paramManager.getExpressionParamSetSummary();
	auto* params = static_cast<ExpressionParamSet*>(summary->paramCollection);
	ModelStackWithAutoParam* lane = stack->addOtherTwoThingsAutomaticallyGivenNoteRow()->addParam(
	    params, summary, dimension, &params->params[dimension]);
	const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Load}; // a spec's seed: no step holds it
	deluge::automation::set_value_possibly_for_region(
	    deluge::bridge::target_of(*lane, std::nullopt), value, static_cast<int32_t>(pos), static_cast<int32_t>(length),
	    deluge::project::Interpolation::step(), deluge::project::WhileRecording::Record);
}

/// @return Expression dimension @p dimension's value on @p row at @p pos; 0 where the row has no expression.
inline int32_t expression_at(project::NoteRowAddress row, int32_t dimension, int32_t pos) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* stack = deluge::bridge::row_stack_at(memory, *currentSong, row);
	NoteRow* note_row = stack != nullptr ? stack->getNoteRowAllowNull() : nullptr;
	if (note_row == nullptr) {
		return 0;
	}
	ParamCollectionSummary* summary = note_row->paramManager.getExpressionParamSetSummary();
	auto* params = static_cast<ExpressionParamSet*>(summary->paramCollection);
	if (params == nullptr) {
		return 0;
	}
	ModelStackWithAutoParam* lane = stack->addOtherTwoThingsAutomaticallyGivenNoteRow()->addParam(
	    params, summary, dimension, &params->params[dimension]);
	return deluge::players::valuePossiblyAtPos(*lane, pos);
}

} // namespace deluge::ui::test::note_expression
