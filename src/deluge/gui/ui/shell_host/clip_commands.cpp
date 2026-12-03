/// @file
/// @brief The host's ClipCommands: each command is the instrument clip view's own, the one its pad, button or encoder
///        arm runs, on the pad row the address shows.

#include "gui/ui/shell_host/shell_host.h"

#include "board_config.h"
#include "definitions_cxx.hpp"
#include "gui/views/instrument_clip_view.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/output.h"
#include "model/song/song.h"
#include "project/clip_address.h"
#include "project/note_address.h"
#include "project/note_params.h"

#include <cstdint>
#include <optional>

namespace deluge::gui::shell_host {
namespace {

namespace bind = deluge::ui::scenes::bind;

/// @return The current clip when @p clip addresses it, else null.
[[nodiscard]] ::Clip* current_clip_at(project::ClipAddress clip) {
	::Clip* current = currentSong != nullptr ? currentSong->getCurrentClip() : nullptr;
	return current != nullptr && current->id() == clip.clip_id ? current : nullptr;
}

/// @return The current clip when it is an instrument clip, else null.
[[nodiscard]] ::InstrumentClip* current_instrument_clip() {
	::Clip* current = currentSong != nullptr ? currentSong->getCurrentClip() : nullptr;
	return current != nullptr && current->type == ClipType::INSTRUMENT ? static_cast<::InstrumentClip*>(current)
	                                                                   : nullptr;
}

class HostClipCommands final : public bind::ClipCommands {
public:
	bool transpose_key(project::ClipAddress clip, int32_t offset) override {
		::Clip* current = current_clip_at(clip);
		if (current == nullptr || current->type != ClipType::INSTRUMENT) {
			return false;
		}
		return instrumentClipView.transpose_key(offset);
	}

	bool save_kit_row(project::NoteRowAddress row) override {
		const std::optional<int32_t> y = instrumentClipView.row_display_y(row);
		return y.has_value() && instrumentClipView.save_kit_row(*y);
	}

	void learn_mute_pad(project::RowTarget row, bool on) override {
		if (const std::optional<int32_t> y = instrumentClipView.row_display_y(row); y.has_value()) {
			(void)instrumentClipView.commandLearnMutePad(*y, on ? 1 : 0);
		}
	}

	void learn_audition_pad(project::RowTarget row, bool on) override {
		::InstrumentClip* clip = current_instrument_clip();
		if (clip == nullptr) {
			return;
		}
		const OutputType type = clip->output->type;
		const std::optional<int32_t> y = instrumentClipView.row_display_y(row);
		// a kit learns the row's drum, which a row the clip does not hold has none of; a melodic clip learns its
		// instrument whatever the row
		if (type == OutputType::KIT && !y.has_value()) {
			return;
		}
		(void)instrumentClipView.commandLearnAuditionPad(clip, clip->output, type, y.value_or(0), on ? 1 : 0);
	}

	void stop_quantize(project::ClipAddress clip) override {
		if (current_clip_at(clip) != nullptr) {
			instrumentClipView.end_quantize();
		}
	}

	bool double_length(project::ClipAddress clip) override {
		::Clip* current = current_clip_at(clip);
		if (current == nullptr) {
			return false;
		}
		const int32_t before = current->loopLength();
		instrumentClipView.doubleClipLengthAction();
		return current->loopLength() != before;
	}
};

/// @brief Where the free functions below send their calls: the host's, or a spec's recording fake. Only the UI tier
///        reads it, so it sits in SDRAM.
PLACE_SDRAM_BSS constinit bind::ClipCommands* routed = nullptr;

[[nodiscard]] bind::ClipCommands& commands() {
	return routed != nullptr ? *routed : clip_commands();
}

} // namespace

bind::ClipCommands& clip_commands() {
	// Constant-initialised, so it links as `.data` into SDRAM with the host's other port objects (`sdram_sections.x`).
	static constinit HostClipCommands host;
	return host;
}

void route_clip_commands(bind::ClipCommands* commands) {
	routed = commands;
}

bool transpose_clip_key(project::ClipAddress clip, int32_t offset) {
	return commands().transpose_key(clip, offset);
}

bool save_kit_row(project::NoteRowAddress row) {
	return commands().save_kit_row(row);
}

void learn_mute_pad(project::RowTarget row, bool on) {
	commands().learn_mute_pad(row, on);
}

void learn_audition_pad(project::RowTarget row, bool on) {
	commands().learn_audition_pad(row, on);
}

void stop_quantize(project::ClipAddress clip) {
	commands().stop_quantize(clip);
}

bool double_clip_length(project::ClipAddress clip) {
	return commands().double_length(clip);
}

} // namespace deluge::gui::shell_host
