#include "gui/ui/shell_host/knob_focus.h"
#include "base/notify/outcome.h"
#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "io/midi/midi_follow.h"

#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/fx/master_channel.h"
#include "model/instrument/kit.h"
#include "model/lane_owner.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "model/timeline_counter.h"
#include "processing/sound/sound_drum.h"

#include "board_controls.hpp"
#include "gui/ui/legacy_ui_modes.h"
#include "gui/ui/root_knobs.h"
#include "gui/ui/root_ui.h"
#include "gui/ui/shell_guest_knobs.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "model/edits/param_address_for.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_stack.h"
#include "project/clip_address.h"
#include "project/fx_chain.h"
#include "project/instrument_slot.h"
#include "project/kit_row_address.h"
#include "project/note_address.h"
#include "project/owner_key.h"
#include "project/setting_group.h"
#include "storage/load/song_loader.h"
#include "ui/controls/knob_focus.h"
#include "ui/scenes/services/mod_knobs.h"
#include "ui/shell/profile.h"
#include "ui/widgets/core/led_frame.h"

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "project/clip_address.h"
#include "project/fx_chain.h"
#include "project/instrument_slot.h"
#include "project/kit_row_address.h"
#include "project/param_address.h"
#include "project/setting_group.h"
#include "ui/controls/knob_focus.h"
import std.compat;

namespace deluge::gui::shell_host {

namespace {

std::optional<project::ClipAddress> clipAddressOf(const ::Clip* clip) {
	return clip != nullptr ? std::optional{project::ClipAddress{clip->id()}} : std::nullopt;
}

/// The focus on @p output's own params, in @p clip (none for an arranger row).
deluge::ui::controls::KnobFocus outputFocus(::Output& output, const ::Clip* clip) {
	if (!output.id()) {
		return {};
	}
	const uint32_t id = *output.id();
	const std::optional<project::ClipAddress> at = clipAddressOf(clip);
	switch (output.type) {
	case OutputType::SYNTH:
		return {.owner =
		            deluge::ui::controls::SoundFocus{.slot = {project::SlotAddress::Kind::OUTPUT, id}, .clip = at}};
	case OutputType::KIT:
		return {.owner = deluge::ui::controls::ChainFocus{.chain = {project::ChainAddress::Kind::OUTPUT, id},
		                                                  .owner = deluge::ui::controls::ChainOwner::Kit,
		                                                  .clip = at}};
	case OutputType::AUDIO:
		return {.owner = deluge::ui::controls::ChainFocus{.chain = {project::ChainAddress::Kind::OUTPUT, id},
		                                                  .owner = deluge::ui::controls::ChainOwner::AudioTrack,
		                                                  .clip = at}};
	case OutputType::MIDI_OUT:
		return {.owner = deluge::ui::controls::MidiFocus{.track = project::TrackAddress{id}, .clip = at}};
	case OutputType::CV:
		return {.owner =
		            deluge::ui::controls::NoControlsFocus{.kind = deluge::ui::controls::NoControlsFocus::Kind::CvTrack,
		                                                  .track = project::TrackAddress{id},
		                                                  .clip_id = at ? std::optional{at->clip_id} : std::nullopt}};
	default:
		return {};
	}
}

/// The focus on the sound drum @p drum of @p kit, in @p clip.
deluge::ui::controls::KnobFocus drumFocus(::Kit& kit, ::SoundDrum& drum, const ::Clip* clip) {
	if (!drum.id() || !kit.id()) {
		return {};
	}
	deluge::ui::controls::SoundFocus sound{.slot = {project::SlotAddress::Kind::DRUM, *drum.id()}, .kit = *kit.id()};
	if (clip != nullptr) {
		sound.clip = project::ClipAddress{clip->id()};
		if (clip->type == ClipType::INSTRUMENT) {
			const auto& instrument_clip = static_cast<const ::InstrumentClip&>(*clip);
			if (const ::NoteRow* row = const_cast<::InstrumentClip&>(instrument_clip).getNoteRowForDrum(&drum)) {
				sound.row = bridge::address_of(instrument_clip, *row);
			}
		}
	}
	return {.owner = sound};
}

/// The focus on the MIDI or gate drum @p drum of @p kit, in @p clip: a drum with no knobs. A stack names such a drum
/// only when it is hand-built, as `InstrumentClip::getActiveModOwner` names no owner for it.
deluge::ui::controls::KnobFocus nonAudioDrumFocus(::Kit& kit, const ::Drum& drum, const ::Clip* clip) {
	if (!drum.id() || !kit.id()) {
		return {};
	}
	const bool gate = drum.type == DrumType::GATE;
	return {.owner = deluge::ui::controls::NoControlsFocus{
	            .kind = gate ? deluge::ui::controls::NoControlsFocus::Kind::GateDrum
				             : deluge::ui::controls::NoControlsFocus::Kind::MidiDrum,
	            .track = project::TrackAddress{*kit.id()},
	            .drum = project::KitRowAddress{*kit.id(), *drum.id()},
	            .clip_id = clip != nullptr ? std::optional{clip->id()} : std::nullopt}};
}

} // namespace

deluge::ui::controls::KnobFocus knob_focus_from(::Song& song, TimelineCounter* counter,
                                                const deluge::model::LaneOwner& owner) {
	deluge::ui::controls::KnobFocus focus;
	if (!deluge::model::is_none(owner) && !std::holds_alternative<deluge::model::MasterChannel*>(owner)) {
		::Clip* clip = counter != nullptr && counter != static_cast<TimelineCounter*>(&song)
		                   ? static_cast<::Clip*>(counter)
		                   : nullptr;
		// The focus keeps the session clip a take records; the write lands in the take.
		if (clip != nullptr && clip->beingRecordedFromClip != nullptr) {
			clip = clip->beingRecordedFromClip;
		}
		for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
			if (deluge::model::owner_of(*output) == owner) {
				focus = outputFocus(*output, clip);
				break;
			}
			if (output->type == OutputType::KIT) {
				auto& kit = static_cast<::Kit&>(*output);
				for (Drum* drum : kit.drums()) {
					if (drum->type == DrumType::SOUND && deluge::model::owner_of(*drum) == owner) {
						focus = drumFocus(kit, *static_cast<::SoundDrum*>(drum), clip);
						break;
					}
					// Reached from hand-built stacks only (see nonAudioDrumFocus).
					if (drum->type != DrumType::SOUND && deluge::model::owner_of(*drum) == owner) {
						focus = nonAudioDrumFocus(kit, *drum, clip);
						break;
					}
				}
				if (!std::holds_alternative<std::monostate>(focus.owner)) {
					break;
				}
			}
		}
	}
	else if (!deluge::model::is_none(owner)) {
		focus.owner = deluge::ui::controls::SongFocus{};
	}
	return focus;
}

deluge::ui::controls::KnobFocus knob_focus_of_clip(::Clip& clip) {
	if (clip.output == nullptr) {
		return {};
	}
	if (clip.output->type != OutputType::KIT || static_cast<::InstrumentClip&>(clip).affectEntire) {
		return outputFocus(*clip.output, &clip);
	}
	// Without affect-entire a kit's knobs are its selected sound row's, which the clip has a note row for.
	auto& kit = static_cast<::Kit&>(*clip.output);
	::Drum* selected = kit.selected_drum();
	if (selected == nullptr || selected->type != DrumType::SOUND
	    || static_cast<::InstrumentClip&>(clip).getNoteRowForDrum(selected) == nullptr) {
		return {};
	}
	return drumFocus(kit, *static_cast<::SoundDrum*>(selected), &clip);
}

namespace {

namespace services = deluge::ui::scenes::services;

const uint32_t kModButtonUIModes[] = {UI_MODE_AUDITIONING,
                                      UI_MODE_CLIP_PRESSED_IN_SONG_VIEW,
                                      UI_MODE_NOTES_PRESSED,
                                      UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION,
                                      UI_MODE_LOADING_SONG_ESSENTIAL_SAMPLES,
                                      0};

/// The song the compressor view was opened in, as an identity only: a new song starts out of it.
const ::Song* comp_song = nullptr;

/// Put the knobs on @p owner, its lanes in @p timeline, and refresh what shows them.
void focus_knobs_from(TimelineCounter* timeline, const deluge::model::LaneOwner& owner, bool send_midi_feedback) {
	services::ModKnobs& knobs = deluge::gui::ui::sharedModKnobs();
	if (comp_song != currentSong) {
		knobs.reset_comp();
		comp_song = currentSong;
	}
	knobs.set_focus(currentSong != nullptr ? knob_focus_from(*currentSong, timeline, owner)
	                                       : deluge::ui::controls::KnobFocus{},
	                false);
	deluge::gui::ui::root_knobs::refresh_indicators();
	deluge::gui::shell_host::rewrite_view_leds();
	// A VU meter still showing in a session, arranger or performance sidebar redraws: affect-entire turned off, or a
	// clip selected.
	if (deluge::gui::ui::root_knobs::vu_cache().rendered && !rootUIIsClipMinderScreen()) {
		uiNeedsRendering(getRootUI(), 0);
	}
	// The learned params' values may have changed: MIDI follow's CCs go again.
	if (send_midi_feedback) {
		deluge::midi::follow::send_feedback();
	}
}

} // namespace

void rewrite_view_leds() {
	deluge::gui::ui::sharedModKnobs().rewrite_leds(deluge::gui::ui::shellRuntime().nowMs());
	resend_view_leds();
}

void resend_view_leds() {
	using deluge::ui::shell::ButtonId;
	using deluge::ui::widgets::core::LedId;
	// The LEDs `setModLedStates` writes: AFFECT ENTIRE, CLIP, SESSION and the mod LEDs.
	std::array<LedId, 3 + kNumModButtons> leds{static_cast<LedId>(ButtonId::AffectEntire),
	                                           static_cast<LedId>(ButtonId::Clip),
	                                           static_cast<LedId>(ButtonId::Session)};
	for (int32_t i = 0; i < kNumModButtons; ++i) {
		leds[3 + i] = static_cast<LedId>(static_cast<uint8_t>(ButtonId::Mod0) + i);
	}
	deluge::gui::ui::shellRuntime().shell().resend_leds(leds);
}

void focus_knobs_on(TimelineCounter* counter, bool send_midi_feedback) {
	// A take the arrangement records is named by its session clip.
	const ActiveModOwner active =
	    counter != nullptr ? counter->getActiveModOwner(deluge::gui::ui::root_is_song_or_arranger()) : ActiveModOwner{};
	focus_knobs_from(active.timeline, active.owner, send_midi_feedback);
}

void focus_knobs_on(const deluge::model::LaneOwner& owner) {
	focus_knobs_from(nullptr, owner, true);
}

void release_knobs() {
	deluge::gui::ui::sharedModKnobs().release();
}

void set_mod_region(uint32_t pos, uint32_t length, std::optional<deluge::project::NoteRowAddress> row) {
	deluge::gui::ui::sharedModKnobs().set_mod_region(pos, length, row);
	deluge::gui::ui::root_knobs::refresh_indicators();
}

const deluge::ui::controls::KnobFocus& knob_focus() {
	return deluge::gui::ui::sharedModKnobs().focus();
}

int32_t knob_mode() {
	const deluge::ui::controls::KnobFocus& focus = deluge::gui::ui::sharedModKnobs().focus();
	if (deluge::ui::controls::has_no_knobs(focus) || !knobs_on_current_song()) {
		return -1;
	}
	return deluge::ui::controls::knob_mode(currentSong->project, focus, kDelugeControls);
}

bool knobs_on_clip_context() {
	return deluge::gui::ui::sharedModKnobs().on_clip_context();
}

std::optional<uint32_t> knobs_clip_id() {
	return deluge::gui::ui::sharedModKnobs().clip_id();
}

uint32_t mod_pos() {
	return deluge::gui::ui::sharedModKnobs().mod_pos();
}

uint32_t mod_length() {
	return deluge::gui::ui::sharedModKnobs().mod_length();
}

void refresh_knob_owner() {
	deluge::gui::ui::sharedModKnobs().publish();
}

bool knobs_on_current_song() {
	return currentSong != nullptr && deluge::gui::ui::sharedModKnobs().focus_kept();
}

std::optional<deluge::bridge::LaneTarget> knob_owner_lane() {
	return knobs_on_current_song() ? deluge::bridge::knobLaneAt(*currentSong, deluge::gui::ui::sharedModKnobs().focus())
	                               : std::nullopt;
}

TimelineCounter* knob_timeline_counter() {
	const std::optional<deluge::bridge::LaneTarget> lane = knob_owner_lane();
	return lane ? lane->timeline : nullptr;
}

bool step_edit_region_holds(const TimelineCounter& counter) {
	const services::ModKnobs& knobs = deluge::gui::ui::sharedModKnobs();
	// A region is a clip's step edit: the song's own params never take one.
	if (knobs.mod_length() == 0 || currentSong == nullptr || &counter == currentSong) {
		return false;
	}
	const auto& clip = static_cast<const ::Clip&>(counter);
	if (knobs.step_edit_region_holds(clip.id())) {
		return true;
	}
	// A take the arrangement records holds the session clip's region: matched by identity, never dereferenced.
	if (clip.beingRecordedFromClip != nullptr && knobs.focus_kept()) {
		if (const std::optional<uint32_t> session = knobs.clip_id()) {
			return clip.beingRecordedFromClip == currentSong->clipForId(*session);
		}
	}
	return false;
}

bool step_edit_region_holds(const TimelineCounter& counter, const NoteRow& row) {
	const std::optional<deluge::project::NoteRowAddress>& held = deluge::gui::ui::sharedModKnobs().focus().region.row;
	if (!held || !step_edit_region_holds(counter)) {
		return false;
	}
	const auto& clip = static_cast<const ::InstrumentClip&>(counter);
	if (deluge::bridge::address_of(clip, row) == held) {
		return true;
	}
	// A take's rows are copies with ids of their own: the held row's place in the session clip names its copy.
	if (clip.beingRecordedFromClip == nullptr) {
		return false;
	}
	int32_t held_place = -1;
	if (deluge::bridge::row_at(*currentSong, *held, &held_place) == nullptr) {
		return false;
	}
	const NoteRow* copy = held_place < std::ssize(clip.noteRows) ? &clip.noteRows[held_place] : nullptr;
	return copy == &row;
}

void end_knobs_stutter() {
	if (!knobs_on_current_song()) {
		return;
	}
	if (const std::optional<deluge::project::ParamAddress> owner =
	        deluge::ui::controls::knob_owner(deluge::gui::ui::sharedModKnobs().focus())) {
		(void)deluge::bridge::stutterAt(*currentSong, *owner, false);
	}
}

bool mod_button_ui_mode_in_range() {
	// Once the loaded song has swapped in, `main`'s mode was none of the listed ones: the mod buttons wait for the
	// new song's UI.
	using deluge::base::notify::ArmState;
	const deluge::storage::load::SongLoader& loader = deluge::storage::load::songLoader;
	const bool swapped_in = loader.arm_engaged() && loader.arm_state() == ArmState::NewSongPlaying;
	// The list names neither a record count-in's mode nor a stem export's.
	return !swapped_in && isUIModeWithinRange(kModButtonUIModes) && !deluge::gui::ui::engine_mode_active();
}

const deluge::ui::controls::CompView& knob_comp() {
	static constexpr deluge::ui::controls::CompView kNone{};
	const deluge::ui::controls::KnobFocus& focus = deluge::gui::ui::sharedModKnobs().focus();
	return std::holds_alternative<deluge::ui::controls::SongFocus>(focus.owner) ? focus.comp : kNone;
}

void install_knob_resolvers(services::ModKnobs& knobs) {
	knobs.set_focus_request_handler([](uint32_t clip_id) {
		if (::Clip* const clip = currentSong != nullptr ? currentSong->clipForId(clip_id) : nullptr) {
			focus_knobs_on(clip);
		}
	});
	knobs.set_owner_resolver(
	    [](const deluge::ui::controls::KnobFocus& focus) -> std::optional<deluge::project::OwnerKey> {
		    if (currentSong == nullptr || std::holds_alternative<std::monostate>(focus.owner)) {
			    return std::nullopt;
		    }
		    const std::optional<deluge::bridge::LaneTarget> lane = deluge::bridge::knobLaneAt(*currentSong, focus);
		    const std::optional<deluge::project::ParamAddress> owner =
		        lane ? deluge::edits::ownerAddressFor(*lane) : std::nullopt;
		    return owner ? std::optional{deluge::project::OwnerKey::of(*owner)} : std::nullopt;
	    });
}

} // namespace deluge::gui::shell_host
