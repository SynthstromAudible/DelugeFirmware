#include "ui/scenes/services/quantize_gesture.h"

#include "base/notify/notice_queue.h"
#include "gui/l10n/strings.h"
#include "project/clip_address.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "ui/scenes/bind/ports/clip_commands.h"
#include "ui/scenes/bind/ports/clip_edits.h"
#include "ui/scenes/l10n_bridge.h"
#include "ui/scenes/services/note_edit_session.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace deluge::ui::scenes::services {

namespace {

/// Legacy's `PopupType::QUANTIZE` (`shell/notices.h` numbers them).
constexpr uint8_t kPopupTypeQuantize = 8;

std::string_view text(l10n::String id) {
	return text_lookup(static_cast<uint16_t>(id));
}

std::string_view reach_words(int32_t direction, QuantizeReach reach) {
	if (reach == QuantizeReach::Held) {
		return text(direction >= 0 ? l10n::String::STRING_FOR_QUANTIZE : l10n::String::STRING_FOR_HUMANIZE);
	}
	return text(direction >= 0 ? l10n::String::STRING_FOR_QUANTIZE_ALL : l10n::String::STRING_FOR_HUMANIZE_ALL);
}

} // namespace

void QuantizeGesture::raise(const QuantizeWords& words) {
	popup_ = base::notify::notice_popup(words.text, words.popup_type, true);
}

QuantizeWords quantize_start_words(int32_t direction, QuantizeReach reach) {
	return {.text = std::string{reach_words(direction, reach)}, .popup_type = kPopupTypeQuantize};
}

QuantizeWords quantize_words(int32_t amount, QuantizeReach reach) {
	std::string words{reach_words(amount, reach)};
	words += ' ';
	words += std::to_string((amount < 0 ? -amount : amount) * 10);
	words += '%';
	return {.text = std::move(words), .popup_type = kPopupTypeQuantize};
}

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
	if (commands.stop_quantize(clip) && base::notify::popup_up(popup_)) {
		base::notify::notice_kind(base::notify::Notice::Kind::CancelPopup);
	}
	if (!auditions_left) {
		running_ = false;
	}
}

void QuantizeGesture::reset() {
	amount_ = 0;
	running_ = false;
}

void QuantizeGesture::tempo_turn(int8_t offset, QuantizeReach reach, project::ClipAddress clip,
                                 NoteEditSession& session, uint32_t square_ticks, bind::ClipEdits& edits,
                                 bind::ClipCommands* commands) {
	if (!running_) {
		if (commands != nullptr) {
			commands->start_quantize(clip);
		}
		start();
		raise(quantize_start_words(offset, reach));
		return;
	}
	session.block_turns(TurnAxis::HORIZONTAL);
	std::vector<project::NoteRowAddress> held;
	if (reach == QuantizeReach::Held) {
		for (uint8_t y = 0; y < kNoteRowsOnScreen; ++y) {
			const std::optional<project::RowAddress> row = session.auditioned_row(y);
			if (const auto* named = row.has_value() ? std::get_if<project::NoteRowAddress>(&*row) : nullptr) {
				held.push_back(*named);
			}
		}
	}
	const std::optional<std::span<const project::NoteRowAddress>> rows =
	    reach == QuantizeReach::Held ? std::optional{std::span<const project::NoteRowAddress>{held}} : std::nullopt;
	if (const std::optional<Turn> t = turn(offset, clip, rows, square_ticks, edits)) {
		raise(quantize_words(t->amount, reach));
		session.mark_row_edited();
	}
}

} // namespace deluge::ui::scenes::services
