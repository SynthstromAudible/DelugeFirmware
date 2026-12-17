/// @file
/// @brief The host's ClipCommands: each command resolved from its clip's or row's address and run on the song, so both
///        clip views' pad, button and encoder arms run this one body.
///
/// The clip screen's own movements a command asks for stay the clip root's (`instrument_clip_root.h`): its zoom and the
/// menu note editors' entries.

#include "ui/scenes/bind/ports/clip_commands.h"
#include "base/error.h"
#include "base/notify/dirty_set.h"
#include "base/notify/notice_queue.h"
#include "gui/ui/shell_host/clip_commands.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/shell_note_mode.h"

#include "board_config.h"
#include "definitions_cxx.hpp"
#include "gui/l10n/strings.h" // IWYU pragma: keep — it names String enumerators; notify.h declares the enum opaquely
#include "gui/ui/note_edit_seam.h"
#include "gui/ui/root_ui.h"
#include "gui/ui/save_browsers.h"
#include "gui/ui/shell_guest_knobs.h"
#include "gui/ui/shell_host/audition_voices.h"
#include "gui/ui/shell_host/clip_lookup.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_root.h"
#include "hid/buttons.h"
#include "hid/led/indicator_leds.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/edits/change_scale.h"
#include "model/edits/edit.h"
#include "model/edits/multiply_clip.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/scale_change_request.h"
#include "model/instrument/kit.h"
#include "model/instrument/melodic_instrument.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/project_bridge/row_stack.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "processing/sound/sound_drum.h"
#include "project/clip_address.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/topology/ids.h"
#include "ui/scenes/services/midi_learn.h"
#include "util/menu_entry.h"
#include "util/notify.h"

#include "base/error.h"
#include "base/notify/notice_queue.h"
#include "modulation/action/action_type.h"
#include "project/drum_type.h"
#include "project/topology/ids.h"
#include "ui/scenes/bind/ports/clip_commands.h"
#include <cstdint>
#include <optional>
#include <utility>
#include <variant>

namespace deluge::gui::shell_host {
namespace {

namespace bind = deluge::ui::scenes::bind;

/// @return The current clip when it is an instrument clip @p clip names, else null.
[[nodiscard]] ::InstrumentClip* current_instrument_clip_at(project::ClipId clip) {
	::Clip* current = current_clip_at({.clip_id = std::to_underlying(clip)});
	return current != nullptr && current->type == ClipType::INSTRUMENT ? static_cast<::InstrumentClip*>(current)
	                                                                   : nullptr;
}

/// @return The row @p row names on the current instrument clip; null for another clip's row or a row that is gone.
[[nodiscard]] ::NoteRow* current_row_at(project::NoteRowAddress row) {
	return current_instrument_clip_at(row.clip) != nullptr ? deluge::bridge::row_at(*currentSong, row) : nullptr;
}

/// @return The clip a row address of either kind is on.
[[nodiscard]] project::ClipId clip_of(const project::RowAddress& row) {
	return std::visit([](const auto& address) { return address.clip; }, row);
}

/// @return The kit row @p row names on the current clip, with its drum; null for a melodic clip's row, a pitch,
///         another clip's row or a row with no drum.
[[nodiscard]] ::NoteRow* current_kit_row(const project::RowAddress& row) {
	const auto* address = std::get_if<project::NoteRowAddress>(&row);
	const ::InstrumentClip* clip = current_instrument_clip_at(clip_of(row));
	if (address == nullptr || clip == nullptr || clip->output->type != OutputType::KIT) {
		return nullptr;
	}
	::NoteRow* found = current_row_at(*address);
	return found != nullptr && found->drum != nullptr ? found : nullptr;
}

class HostClipCommands final : public bind::ClipCommands {
public:
	bool transpose_key(project::ClipAddress clip, int32_t offset) override {
		if (current_instrument_clip_at(project::ClipId{clip.clip_id}) == nullptr) {
			return false;
		}
		// By octaves; SHIFT held, by a row
		const bool by_octave = !Buttons::isShiftButtonPressed();
		if (edits::change_scale(*currentSong,
		                        edits::scale::NudgeRows{.clip = clip, .direction = offset, .by_octave = by_octave})
		    != Error::NONE) {
			return false; // out of range: nothing changed and no undo step was made
		}
		deluge::base::notify::raise(deluge::base::notify::Dirty::RowColours);
		uiNeedsRendering(getRootUI(), 0xFFFFFFFF, 0xFFFFFFFF);
		return true;
	}

	bool save_kit_row(project::NoteRowAddress row) override {
		::NoteRow* kit_row = current_kit_row(row);
		if (kit_row == nullptr || kit_row->drum->type != DrumType::SOUND) {
			return false;
		}
		currentUIMode = UI_MODE_NONE;
		indicator_leds::setLedState(IndicatorLED::SAVE, false);
		return deluge::gui::ui::openKitRowSaveBrowser(*static_cast<SoundDrum*>(kit_row->drum), kit_row->paramManager);
	}

	void learn_mute_pad(project::RowAddress row, bool on) override {
		// A kit row's mute is its drum's; a melodic row's mute pad learns nothing
		if (::NoteRow* kit_row = current_kit_row(row)) {
			deluge::gui::ui::sharedMidiLearn().thing_pressed(
			    deluge::ui::scenes::services::LearnTarget::note_row_mute(kit_row->drum->id()), on);
		}
	}

	void learn_audition_pad(project::RowAddress row, bool on) override {
		::InstrumentClip* clip = current_instrument_clip_at(clip_of(row));
		if (clip == nullptr) {
			return;
		}
		// A kit learns the row's drum, which a row the clip does not hold has none of; a melodic clip learns its
		// instrument whatever the row
		using deluge::ui::scenes::services::LearnTarget;
		if (clip->output->type != OutputType::KIT) {
			if (const std::optional<uint32_t> id = clip->output->id()) {
				deluge::gui::ui::sharedMidiLearn().thing_pressed(LearnTarget::instrument_input(*id), on);
			}
		}
		else if (::NoteRow* kit_row = current_kit_row(row)) {
			if (const std::optional<uint32_t> id = kit_row->drum->id()) {
				deluge::gui::ui::sharedMidiLearn().thing_pressed(LearnTarget::drum_input(*id), on);
			}
		}
	}

	void start_quantize(project::ClipAddress clip) override {
		if (current_clip_at(clip) == nullptr) {
			return;
		}
		deluge::gui::ui::note_edit::set_silent(true);
		auditions().reassess_all(current_audition_clip());
		enterUIMode(UI_MODE_QUANTIZE);
	}

	bool stop_quantize(project::ClipAddress clip) override {
		// Quantize stays while another audition is held
		if (current_clip_at(clip) == nullptr || deluge::gui::ui::note_edit::auditioned_count() != 0) {
			return false;
		}
		exitUIMode(UI_MODE_QUANTIZE);
		return true;
	}

	bool open_note_editor(project::ClipAddress clip) override {
		::Clip* current = current_clip_at(clip);
		// Site 12 of `gui/ui/menu_entry.cpp`'s table: the note editor named as `NoteMode::NoteEditor`, `openMenu`
		// clearing a kit's affect-entire itself
		return current != nullptr
		       && deluge::gui::ui::openMenu(current, /*sourceIndex=*/0, /*performanceView=*/false,
		                                    /*sessionOrArrangerRoot=*/false, /*sessionViewRoot=*/false,
		                                    /*kitGlobalFx=*/false, deluge::gui::ui::MenuNode::ContextRoot,
		                                    deluge::gui::ui::NoteMode::NoteEditor);
	}

	bool open_note_row_editor(project::ClipAddress clip, bool play_direction) override {
		::Clip* current = current_clip_at(clip);
		// Site 13 of `gui/ui/menu_entry.cpp`'s table; with the guest open it re-roots the open menu
		return current != nullptr && deluge::gui::ui::openShellNoteRowEditor(current, play_direction);
	}

	void refresh_note_menu(bind::NoteMenuRefresh what) override {
		if (deluge::gui::ui::activeNoteMode() == deluge::gui::ui::NoteModeKind::None) {
			return;
		}
		switch (what) {
		case bind::NoteMenuRefresh::ReadAgain:
			deluge::gui::ui::noteModeReadValueAgain();
			break;
		case bind::NoteMenuRefresh::ParamMenuOn:
			deluge::gui::ui::noteModeToggleNoteEditorParamMenu(1);
			break;
		case bind::NoteMenuRefresh::ParamMenuOff:
			deluge::gui::ui::noteModeToggleNoteEditorParamMenu(0);
			break;
		case bind::NoteMenuRefresh::ReadAgainOffRoot:
			if (runtimeFeatureSettings.get(RuntimeFeatureSettingType::HorizontalMenus) == RuntimeFeatureStateToggle::On
			    || !deluge::gui::ui::noteModeCurrentMenuItemIs(deluge::gui::ui::NoteModeMenuItem::NoteRowEditorRoot)) {
				deluge::gui::ui::noteModeReadValueAgain();
			}
			break;
		}
	}

	bool double_length(project::ClipAddress clip) override {
		::Clip* current = current_clip_at(clip);
		if (current == nullptr) {
			return false;
		}
		if (current->loopLength() > (kMaxSequenceLength >> 1)) {
			(void)deluge::base::notify::notice_popup(deluge::l10n::String::STRING_FOR_MAXIMUM_LENGTH_REACHED, 0, false);
			return false;
		}
		// One step, stamped with the zoom and scroll the doubled clip is shown at
		Action* step = nullptr;
		edits::Context ctx{*currentSong, currentSong->project};
		edits::MultiplyClip edit{clip};
		const Error error = edits::apply(
		    ctx, edit, edits::StepOpening{.type = ActionType::CLIP_MULTIPLY, .addition = ActionAddition::NOT_ALLOWED},
		    &step);
		if (error != Error::NONE) {
			deluge::base::notify::notice(error);
			return false;
		}
		(void)instrumentClipZoomToMax(false);
		if (step != nullptr) {
			step->xZoomClip[AFTER] = currentSong->persistentView.xZoom[NAVIGATION_CLIP];
			step->xScrollClip[AFTER] = currentSong->persistentView.xScroll[NAVIGATION_CLIP];
		}
		instrumentClipDisplayZoomLevel();
		deluge::base::notify::notice("Clip multiplied", deluge::base::notify::Notice::Kind::Console);
		return true;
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

void learn_mute_pad(project::RowAddress row, bool on) {
	commands().learn_mute_pad(row, on);
}

void learn_audition_pad(project::RowAddress row, bool on) {
	commands().learn_audition_pad(row, on);
}

bool stop_quantize(project::ClipAddress clip) {
	return commands().stop_quantize(clip);
}

bool double_clip_length(project::ClipAddress clip) {
	return commands().double_length(clip);
}

} // namespace deluge::gui::shell_host
