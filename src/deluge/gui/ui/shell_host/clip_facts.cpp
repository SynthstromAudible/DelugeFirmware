#include "ui/scenes/bind/ports/clip_facts.h"
#include "definitions_cxx.hpp"
#include "gui/colour/pad_colour.h"
#include "gui/ui/shell_guest_knobs.h"
#include "gui/ui/shell_host/clip_facts.h"
#include "gui/ui/ui.h"
#include "gui/views/keyboard_root.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/instrument_clip_minder.h"
#include "model/drum/drum.h"
#include "model/instrument/instrument.h"
#include "model/instrument/kit.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/song/song.h"
#include "model/song/song_view_state.h"
#include "music/key.h"
#include "music/pitch.h"
#include "playback/playback_handler.h"
#include "project/clip_address.h"
#include "project/keyboard_state.h"
#include "project/mapping_table.h"
#include "storage/flash_storage.h"
#include "ui/gfx/grid/rgb.h"
#include "ui/scenes/bind/ports/clip_facts.h"
#include "ui/scenes/bind/ports/keyboard_facts.h"
#include "ui/scenes/services/midi_learn.h"
#include "util/note_editor_open.h"
#include "util/sound_menu_open.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <variant>

namespace deluge::gui::shell_host {
namespace {

using deluge::ui::scenes::bind::PadColour;
using deluge::ui::scenes::services::LearnKind;

PadColour pad_colour(RGB c) {
	return PadColour{.r = c.r, .g = c.g, .b = c.b};
}

/// @brief The sidebar's facts of @p clip, as main's `InstrumentClipView::drawMuteSquare` and `drawAuditionSquare` read
/// them.
deluge::ui::scenes::bind::ClipSidebarFact sidebar_of(InstrumentClip& clip) {
	const bool kit = clip.output->type == OutputType::KIT;
	const bool selecting_ranges = deluge::gui::ui::rangeDependentMenuOpen();
	deluge::ui::scenes::bind::ClipSidebarFact out{
	    .kit = kit,
	    .affect_entire_hides_drum =
	        kit && clip.affectEntire && getCurrentUI()->getUIContextType() != UIType::INSTRUMENT_CLIP,
	    .scale_mode_button = currentUIMode == UI_MODE_SCALE_MODE_BUTTON_PRESSED,
	    .selecting_ranges = selecting_ranges,
	    .note_row_editor = deluge::gui::ui::noteRowEditorOpen(),
	    .active = pad_colour(deluge::gui::padColourRGB(FlashStorage::PAD_COLOUR_ACTIVE)),
	    .muted = pad_colour(deluge::gui::padColourRGB(FlashStorage::PAD_COLOUR_MUTED)),
	};
	const deluge::music::Key& key = currentSong->project.scale.key;
	const Drum* const selected = kit ? static_cast<Kit*>(clip.output)->selected_drum() : nullptr;
	const deluge::ui::scenes::services::LearnTarget& held = deluge::gui::ui::sharedMidiLearn().pressed();
	for (size_t y = 0; y < out.rows.size(); ++y) {
		const auto display_y = static_cast<int32_t>(y);
		NoteRow* row = clip.getNoteRowOnScreen(display_y, currentSong);
		const int32_t pitch = clip.getYNoteFromYDisplay(display_y, currentSong);
		Drum* const drum = row != nullptr ? row->drum : nullptr;
		const std::optional<uint32_t> drum_id = drum != nullptr ? drum->id() : std::nullopt;
		out.rows[y] = {
		    .has_row = row != nullptr,
		    .muted = row != nullptr && row->muted(),
		    .colour =
		        pad_colour(clip.getMainColourFromY(pitch, row != nullptr ? row->getColourOffset(&clip) : int8_t{0})),
		    .root_note = !kit && deluge::music::same_pitch_class(pitch, key.root),
		    .default_root_flash = !kit && InstrumentClipMinder::flashDefaultRootNoteOn
		                          && deluge::music::same_pitch_class(pitch, InstrumentClipMinder::defaultRootNote),
		    .default_root = !kit && deluge::music::same_pitch_class(pitch, InstrumentClipMinder::defaultRootNote),
		    .selected_drum = kit && drum != nullptr && drum == selected,
		    .mute_learned = drum != nullptr && drum->muteMIDICommand.containsSomething(),
		    .mute_learn_held = held.kind == LearnKind::NOTEROW_MUTE && drum_id.has_value()
		                       && held.mapping == project::MappingTarget{project::DrumMuteTarget{*drum_id}},
		    .input_learned = kit ? drum != nullptr && drum->midiInput.containsSomething()
		                         : static_cast<Instrument*>(clip.output)->midiInput.containsSomething(),
		    .input_learn_held = held.kind == LearnKind::INSTRUMENT_INPUT
		                        || (held.kind == LearnKind::DRUM_INPUT && drum_id.has_value()
		                            && held.mapping == project::MappingTarget{project::LaneInputTarget{*drum_id}}),
		    .within_range = selecting_ranges && deluge::gui::ui::noteWithinCurrentRange(pitch),
		};
	}
	return out;
}

/// The clip facts, answered from the running app: each clip is found by its id in the current song.
class HostClipFacts final : public deluge::ui::scenes::bind::ClipFacts {
public:
	[[nodiscard]] std::optional<deluge::ui::scenes::bind::AudioClipFact>
	audio_clip(project::ClipAddress clip) const override {
		::AudioClip* audio = audio_clip_at(clip);
		if (audio == nullptr || audio->output == nullptr || !audio->output->id()) {
			return std::nullopt;
		}
		return deluge::ui::scenes::bind::AudioClipFact{
		    .track_id = *audio->output->id(),
		    .max_zoom = audio->getMaxZoom(),
		    .unarmed = audio->armState == ArmState::OFF,
		    .reversed = audio->sampleControls.isCurrentlyReversed(),
		    .session_index = currentSong->live.clips.session_clips.getIndexForClip(audio),
		};
	}
	[[nodiscard]] bool clip_playing(project::ClipAddress clip) const override {
		::AudioClip* audio = audio_clip_at(clip);
		return audio != nullptr && playbackHandler.playbackState != 0u && currentSong->isClipActive(audio)
		       && playbackHandler.ticksLeftInCountIn == 0u;
	}
	[[nodiscard]] int32_t clip_live_pos(project::ClipAddress clip) const override {
		::AudioClip* audio = audio_clip_at(clip);
		return audio != nullptr ? static_cast<int32_t>(audio->getLivePos()) : 0;
	}
	[[nodiscard]] bool clip_arrangement_only(project::ClipAddress clip) const override {
		const ::Clip* found = currentSong != nullptr ? currentSong->clipForId(clip.clip_id) : nullptr;
		return found != nullptr && found->isArrangementOnlyClip();
	}
	[[nodiscard]] bool clip_recording_linearly(project::ClipAddress clip) const override {
		::AudioClip* audio = audio_clip_at(clip);
		return audio != nullptr && audio->getCurrentlyRecordingLinearly();
	}
	[[nodiscard]] std::pair<int64_t, int64_t> audio_clip_samples(project::ClipAddress clip, int32_t scroll,
	                                                             int32_t zoom) const override {
		::AudioClip* audio = audio_clip_at(clip);
		if (audio == nullptr) {
			return {0, 0};
		}
		int64_t scroll_samples = 0;
		int64_t zoom_samples = 0;
		audio->getScrollAndZoomInSamples(scroll, zoom, &scroll_samples, &zoom_samples);
		return {scroll_samples, zoom_samples};
	}
	[[nodiscard]] std::optional<deluge::ui::scenes::bind::IsomorphicKeyboard> isomorphic_keyboard() const override {
		InstrumentClip* clip = getCurrentInstrumentClip();
		if (getRootUI() != &keyboardScreen || clip == nullptr
		    || clip->keyboardState.layout != deluge::project::KeyboardLayout::Isomorphic) {
			return std::nullopt;
		}
		return deluge::ui::scenes::bind::IsomorphicKeyboard{
		    .scroll_offset = clip->keyboardState.isomorphic.scroll_offset,
		    .row_interval = clip->keyboardState.isomorphic.row_interval};
	}
	[[nodiscard]] std::optional<deluge::ui::scenes::bind::ClipNavigation> clip_navigation() const override {
		if (currentSong == nullptr) {
			return std::nullopt;
		}
		const PersistentViewState& view = currentSong->persistentView;
		return deluge::ui::scenes::bind::ClipNavigation{.x_scroll = view.xScroll[NAVIGATION_CLIP],
		                                                .x_zoom = view.xZoom[NAVIGATION_CLIP],
		                                                .triplets_on = view.tripletsOn,
		                                                .triplets_level = view.tripletsLevel};
	}
	[[nodiscard]] std::optional<deluge::ui::scenes::bind::ClipSidebarFact>
	clip_sidebar(project::ClipAddress clip) const override {
		::Clip* found = currentSong != nullptr ? currentSong->clipForId(clip.clip_id) : nullptr;
		if (found == nullptr || found->type != ClipType::INSTRUMENT || found->output == nullptr) {
			return std::nullopt;
		}
		return sidebar_of(*static_cast<InstrumentClip*>(found));
	}
};

} // namespace

::AudioClip* audio_clip_at(project::ClipAddress clip) {
	::Clip* found = currentSong != nullptr ? currentSong->clipForId(clip.clip_id) : nullptr;
	return found != nullptr && found->type == ClipType::AUDIO ? static_cast<::AudioClip*>(found) : nullptr;
}

const deluge::ui::scenes::bind::ClipFacts& clip_facts() {
	static const HostClipFacts facts;
	return facts;
}

} // namespace deluge::gui::shell_host
