#include "ui/scenes/services/quantize_gesture.h"

#include <algorithm>

namespace deluge::ui::scenes::services {

void QuantizeGesture::start() {
	amount_ = 0;
	running_ = true;
}

std::optional<QuantizeGesture::Turn> QuantizeGesture::turn(int8_t offset, project::ClipAddress clip,
                                                           std::optional<std::span<const project::NoteRowAddress>> rows,
                                                           uint32_t square_ticks, bind::ClipEdits& edits) {
	if ((amount_ >= kQuantizePrecision && offset > 0) || (amount_ <= -kQuantizePrecision && offset < 0)) {
		return std::nullopt;
	}
	amount_ = static_cast<int8_t>(
	    std::clamp<int32_t>(amount_ + offset, -kQuantizePrecision, static_cast<int32_t>(kQuantizePrecision)));
	return Turn{.amount = amount_, .rows = edits.quantize(clip, rows, amount_, square_ticks)};
}

void QuantizeGesture::release(project::ClipAddress clip, bool auditions_left, bind::ClipCommands& commands) {
	commands.stop_quantize(clip);
	if (!auditions_left) {
		running_ = false;
	}
}

void QuantizeGesture::reset() {
	amount_ = 0;
	running_ = false;
}

} // namespace deluge::ui::scenes::services
