/// @file
/// @brief The host's `ClipScreen`: the bodies of an instrument clip screen's arms, moved here from
///        `InstrumentClipMinder::buttonAction` and `selectEncoderAction`, which call them too, so the keyboard scene
///        and the legacy clip screens run one copy.

#include "gui/ui/shell_host/clip_screen.h"
#include "gui/ui/shell_host/cc_names.h"

#include "base/notify/dirty_set.h"
#include "board_layout.hpp"
#include "gui/ui/legacy_ui_modes.h"
#include "gui/ui/root_knobs.h"
#include "gui/ui/shell_host/arrangement_rows.h"
#include "gui/ui/shell_host/engine_host.h"

#include "definitions_cxx.hpp"
#include "gui/l10n/strings.h" // IWYU pragma: keep — it names String enumerators; notify.h declares the enum opaquely
#include "gui/ui/load_browsers.h"
#include "gui/ui/root_ui.h"
#include "gui/ui/save_browsers.h"
#include "gui/ui/song_menus.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_root.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/instrument_clip_minder.h"
#include "model/edits/clear_clip.h"
#include "model/edits/clip_address_for.h"
#include "model/edits/edit.h"
#include "model/edits/move_mod_knob_cc.h"
#include "model/edits/reversible_edit.h"
#include "model/instrument/kit.h"
#include "model/instrument/midi_instrument.h"
#include "model/model_stack.h"
#include "model/session/output_swaps.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "playback/playback_handler.h"
#include "project/clip_address.h"
#include "project/owner_key.h"
#include "project/setting_group.h"
#include "project/track_kind.h"
#include "storage/flash_storage.h"
#include "storage/load/instrument_load.h"
#include "ui/scenes/bind/ports/clip_screen.h"
#include "util/functions.h"
#include "util/menu_entry.h"

#include "board_layout.hpp"
#include "modulation/action/action_type.h"
#include "project/clip_address.h"
#include "project/param_address.h"
#include "project/setting_group.h"
#include "project/track_kind.h"
#include <etl/string.h>
import std.compat;

using deluge::storage::load::AcquireSnapshot;
using deluge::storage::load::instrumentLoad;

namespace deluge::gui::shell_host {

namespace {

static_assert(static_cast<uint8_t>(deluge::ui::scenes::bind::PatternPaste::NoOverwrite)
              == static_cast<uint8_t>(deluge::gui::ui::PatternPaste::NoOverwrite));
static_assert(static_cast<uint8_t>(deluge::ui::scenes::bind::PatternPaste::NoScaling)
              == static_cast<uint8_t>(deluge::gui::ui::PatternPaste::NoScaling));

using deluge::ui::scenes::bind::ClearedWhat;
using deluge::ui::scenes::bind::ClipScreenName;
using deluge::ui::scenes::bind::MenuOpening;
using deluge::ui::scenes::bind::MidiCcName;
using deluge::ui::scenes::bind::MidiCcRefusal;
using deluge::ui::scenes::bind::MidiCcTurn;
using deluge::ui::scenes::bind::PatternPaste;
using deluge::ui::scenes::bind::PatternRefusal;
using deluge::ui::scenes::bind::SaveLoadHold;

InstrumentClip* instrument_clip_at(project::ClipAddress address) {
	::Clip* found = currentSong != nullptr ? currentSong->clipForId(address.clip_id) : nullptr;
	return found != nullptr && found->type == ClipType::INSTRUMENT ? static_cast<InstrumentClip*>(found) : nullptr;
}

/// @brief Whether a kit clip is about to save or load a pattern of its selected drum, with none selected.
bool no_drum_for_pattern(bool affect_entire) {
	return getCurrentOutputType() == OutputType::KIT && !affect_entire
	       && (getCurrentKit() == nullptr || getCurrentKit()->selected_drum() == nullptr);
}

OutputType output_type_of(project::TrackKind kind) {
	switch (kind) {
	case project::TrackKind::KIT:
		return OutputType::KIT;
	case project::TrackKind::MIDI_OUT:
		return OutputType::MIDI_OUT;
	case project::TrackKind::CV:
		return OutputType::CV;
	case project::TrackKind::AUDIO:
		return OutputType::AUDIO;
	case project::TrackKind::SYNTH:
		break;
	}
	return OutputType::SYNTH;
}

class HostClipScreen final : public deluge::ui::scenes::bind::ClipScreen {
public:
	[[nodiscard]] SaveLoadHold hold() const override {
		using deluge::gui::ui::ui_mode_is;
		return ui_mode_is(UI_MODE_HOLDING_SAVE_BUTTON)   ? SaveLoadHold::Save
		       : ui_mode_is(UI_MODE_HOLDING_LOAD_BUTTON) ? SaveLoadHold::Load
		                                                 : SaveLoadHold::None;
	}

	void end_hold() override { deluge::gui::ui::end_save_load_hold(); }

	bool open_preset_save() override { return deluge::gui::ui::openPresetSaveBrowser(); }

	std::expected<bool, PatternRefusal> open_pattern_save(bool affect_entire) override {
		if (no_drum_for_pattern(affect_entire)) {
			return std::unexpected{PatternRefusal::NoDrum};
		}
		return deluge::gui::ui::openPatternSaveBrowser();
	}

	bool open_midi_device_browser(bool save) override {
		return save ? deluge::gui::ui::openMidiDeviceSaveBrowser() : deluge::gui::ui::openMidiDeviceLoadBrowser();
	}

	std::expected<bool, PatternRefusal> open_pattern_load(PatternPaste paste, bool affect_entire) override {
		// Need to stop Playback before loading a new Pattern to prevent Stuck notes on big Midi files
		playbackHandler.endPlayback();
		if (no_drum_for_pattern(affect_entire)) {
			return std::unexpected{PatternRefusal::NoDrum};
		}
		return deluge::gui::ui::openPatternLoadBrowser(static_cast<deluge::gui::ui::PatternPaste>(paste));
	}

	bool open_preset_load(project::TrackKind kind) override {
		InstrumentClip* clip = getCurrentInstrumentClip();
		const OutputType new_type = output_type_of(kind);
		const OutputType old_type = clip->output->type;
		// A clip does not change to or from a kit while it or its output holds notes.
		if (old_type != new_type && (old_type == OutputType::KIT || new_type == OutputType::KIT)
		    && InstrumentClip::refusedForNotes(clip, clip->output)) {
			return false;
		}
		return deluge::gui::ui::openPresetLoadBrowser(new_type, *static_cast<Instrument*>(clip->output), clip);
	}

	[[nodiscard]] std::string key_name() const override {
		etl::string<40> name;
		currentSong->getCurrentRootNoteAndScaleName(name);
		return std::string{name.c_str()};
	}

	bool open_scale_list() override { return deluge::gui::ui::openSongMenu(deluge::gui::ui::SongMenu::SelectScale); }

	bool open_menu(MenuOpening opening) override {
		// Sites 6 and 7 of `gui/ui/menu_entry.cpp`'s table: the kit's global FX when affect-entire; from the
		// arrangement, the song's root; with a note held, the note editor's.
		const bool kit_global_fx = deluge::gui::ui::editKitAffectEntire();
		Clip* const clip = opening.arrangement ? nullptr : getCurrentClip();
		return deluge::gui::ui::openMenu(clip, /*sourceIndex=*/0, /*performanceView=*/false,
		                                 /*sessionOrArrangerRoot=*/opening.arrangement, /*sessionViewRoot=*/false,
		                                 kit_global_fx, deluge::gui::ui::MenuNode::ContextRoot,
		                                 opening.note_editor ? deluge::gui::ui::NoteMode::NoteEditorFromUiMode
		                                                     : deluge::gui::ui::NoteMode::None);
	}

	ClearedWhat clear_clip() override {
		// Everything, unless the setting keeps the automation; the automation view's overview clears its lanes
		// through its own edits.
		const bool clear_automation = !FlashStorage::automationClear;
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		deluge::edits::ClearClip edit{*deluge::edits::clipAddressFor(*getCurrentClip()), clear_automation,
		                              /*clearSequenceAndMPE=*/true};
		(void)deluge::edits::apply(
		    ctx, edit,
		    deluge::edits::StepOpening{.type = ActionType::CLIP_CLEAR, .addition = ActionAddition::NOT_ALLOWED});
		base::notify::raise(base::notify::Dirty::GridMain);
		return FlashStorage::automationClear ? ClearedWhat::Notes : ClearedWhat::Everything;
	}

	void navigate_presets(int8_t offset) override {
		deluge::model::output_swaps::navigate_presets_for_clip(offset, *getCurrentInstrumentClip(), swap_context());
	}

	[[nodiscard]] bool selecting_midi_cc() const override {
		return deluge::gui::ui::ui_mode_is(UI_MODE_SELECTING_MIDI_CC);
	}

	MidiCcTurn turn_midi_cc(int8_t offset, bool select_held) override {
		if (InstrumentClipMinder::editingMIDICCForWhichModKnob >= kNumPhysicalModKnobs) {
			return std::nullopt;
		}
		auto* instrument = static_cast<MIDIInstrument*>(getCurrentOutput());
		const uint8_t knob = InstrumentClipMinder::editingMIDICCForWhichModKnob;
		int32_t new_cc = 0;
		if (!select_held) {
			new_cc = instrument->changeControlNumberForModKnob(offset, knob, instrument->modKnobMode);
			deluge::gui::ui::root_knobs::refresh_indicators();
		}
		else {
			const std::optional<int32_t> moved = deluge::edits::moveModKnobCCFor(
			    deluge::project::TrackAddress{currentSong->outputIdFor(*instrument)},
			    static_cast<uint8_t>(instrument->modKnobMode * kNumPhysicalModKnobs + knob), offset);
			new_cc = moved.value_or(-1);
			if (new_cc == -1) {
				return std::unexpected{MidiCcRefusal::NoneUnused};
			}
		}
		const deluge::project::OwnerKey key{.owner = deluge::project::OwnerId::clip(getCurrentInstrumentClip()->id())};
		etl::string<30> name;
		(void)deluge::gui::shell_host::append_cc_name(name, new_cc, instrument->getNameFromCC(new_cc));
		return MidiCcName{.name = std::string{name.c_str()},
		                  .automated = instrument->doesAutomationExistOnMIDIParam(*currentSong, key, new_cc)};
	}

	[[nodiscard]] ClipScreenName name(project::ClipAddress address) const override {
		InstrumentClip* clip = instrument_clip_at(address);
		if (clip == nullptr || clip->output == nullptr) {
			return {};
		}
		Output& output = *clip->output;
		// A navigation that landed and is still loading names the preset it landed on, with no section line.
		if (const AcquireSnapshot* candidate = instrumentLoad.walk_candidate(clip)) {
			type_ = getOutputTypeName(output.type, 0);
			name_ = candidate->existing != nullptr ? output_display_name(*candidate->existing) : candidate->name;
			info_.clear();
			return {.type_text = type_, .name = name_, .info = info_};
		}
		const int32_t channel = output.type == OutputType::MIDI_OUT || output.type == OutputType::CV
		                            ? static_cast<NonAudioInstrument&>(output).getChannel()
		                            : 0;
		type_ = getOutputTypeName(output.type, channel);
		name_ = output_display_name(output);
		info_ = clip->name.empty() ? "Section " + std::to_string(clip->section() + 1)
		                           : std::to_string(clip->section() + 1) + ": " + clip->name.c_str();
		return {.type_text = type_, .name = name_, .info = info_};
	}

	[[nodiscard]] bool wrap_editing(project::ClipAddress clip) const override {
		InstrumentClip* ic = instrument_clip_at(clip);
		return ic != nullptr && ic->wrapEditing;
	}

private:
	mutable std::string type_;
	mutable std::string name_;
	mutable std::string info_;
};

} // namespace

deluge::ui::scenes::bind::ClipScreen& clip_screen() {
	static HostClipScreen host;
	return host;
}

void redraw_clip_grid(uint32_t main_rows, uint32_t side_rows) {
	if (main_rows != 0) {
		base::notify::raise(base::notify::Dirty::GridMain);
	}
	if (side_rows != 0) {
		base::notify::raise(base::notify::Dirty::GridSidebar);
	}
}

} // namespace deluge::gui::shell_host
