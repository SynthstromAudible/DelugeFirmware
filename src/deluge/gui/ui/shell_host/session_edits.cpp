/// @file
/// @brief The host's `SessionEdits` and `SessionMenus` over the session model's edits
/// (`model/session/session_model.h`).

#include "gui/ui/shell_host/session_edits.h"
#include "gui/ui/legacy_ui_modes.h"

#include "base/notify/outcome.h"
#include "gui/ui/shell_host/arrangement_edits.h"
#include "gui/views/arranger_root.h"

#include "base/notify/dirty_set.h"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/arrangement_rows.h"
#include "gui/ui/shell_host/knob_focus.h"
#include "hid/buttons.h"
#include "model/clip/clip_array.h"
#include "model/output.h"
#include "model/project_bridge/clips.h"
#include "model/project_bridge/media_pool.h"
#include "model/project_bridge/song_live.h"
#include "model/session/session_model.h"
#include "model/song/song_view_state.h"
#include "project/clip_address.h"
#include "project/track_kind.h"
#include "storage/preset_acquisition.h"
#include "ui/scenes/bind/ports/session_menus.h"

#include "gui/ui/shell_runtime.h"
#include "model/clip/clip.h"
#include "model/instrument/instrument.h"
#include "model/song/song.h"
#include "storage/load/preset_acquirer.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "util/outcome.h"

import std.compat;

using deluge::storage::load::presetAcquirer;

namespace deluge::gui::shell_host {

void toggle_affect_entire() {
	currentSong->persistentView.affectEntire = !currentSong->persistentView.affectEntire;
	deluge::gui::shell_host::focus_knobs_on(currentSong);
}

namespace {

namespace sm = deluge::model::session_model;
using ::deluge::ui::scenes::bind::ClipPlace;
using ::deluge::ui::scenes::bind::EditRefusal;

::Clip* clip_for(project::ClipAddress address) {
	return currentSong != nullptr ? currentSong->clipForId(address.clip_id) : nullptr;
}

Output* output_for(uint32_t id) {
	for (Output* output = currentSong->live.media.first_output; output != nullptr; output = output->next) {
		if (output->id() == std::optional<uint32_t>{id}) {
			return output;
		}
	}
	return nullptr;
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
	default:
		return OutputType::SYNTH;
	}
}

std::expected<project::ClipAddress, EditRefusal> address_of(std::expected<::Clip*, EditRefusal> made) {
	if (!made) {
		return std::unexpected{made.error()};
	}
	return project::ClipAddress{.clip_id = (*made)->id()};
}

class HostSessionEdits final : public deluge::ui::scenes::bind::SessionEdits {
public:
	std::expected<project::ClipAddress, EditRefusal> create_clip(project::TrackKind kind, ClipPlace place) override {
		const OutputType type = output_type_of(kind);
		const std::optional<int32_t> index = place.row;
		if (type == OutputType::AUDIO) {
			return address_of(sm::create_audio_clip(index));
		}
		if (type == OutputType::SYNTH || type == OutputType::KIT) {
			// The preset comes off the card: the acquisition's completion makes the clip.
			storage::PresetRequest request{
			    .consumer = storage::PresetConsumer::SessionNewTrack,
			    .outputType = type,
			    .availability = Availability::INSTRUMENT_UNUSED,
			    .clipIndex = index.value_or(0),
			};
			return presetAcquirer.dispatch(request) ? std::unexpected{EditRefusal::Pending}
			                                        : std::unexpected{EditRefusal::NothingThere};
		}
		return address_of(sm::create_instrument_clip(type, index, nullptr));
	}

	std::expected<project::ClipAddress, EditRefusal> clone_clip(project::ClipAddress from, ClipPlace place) override {
		::Clip* source = clip_for(from);
		if (source == nullptr) {
			return std::unexpected{EditRefusal::NothingThere};
		}
		if (place.row) {
			const int32_t source_index = currentSong->live.clips.session_clips.getIndexForClip(source);
			return address_of(sm::clone_rows(*source, *place.row, *place.row < source_index));
		}
		Output* target = place.track ? output_for(*place.track) : nullptr;
		// Onto the new-track column, a synth or kit's copy needs a preset for its new track, off the card: the
		// acquisition's completion copies it and says "COPIED" (legacy's `gridClonePad`).
		if (target == nullptr && source->type == ClipType::INSTRUMENT
		    && (source->output->type == OutputType::SYNTH || source->output->type == OutputType::KIT)) {
			if (source->getCurrentlyRecordingLinearly()) {
				return std::unexpected{EditRefusal::CantCloneRecording};
			}
			storage::PresetRequest request{
			    .consumer = storage::PresetConsumer::SessionNewTrackClone,
			    .outputType = source->output->type,
			    .availability = Availability::INSTRUMENT_UNUSED,
			    .targetSection = place.section,
			    // The source's liveness is re-checked when the preset lands: a clip deleted meanwhile is not read.
			    .oldInstrument = static_cast<Instrument*>(source->output),
			    .sourceClip = source,
			};
			return presetAcquirer.dispatch(request) ? std::unexpected{EditRefusal::Pending}
			                                        : std::unexpected{EditRefusal::NothingThere};
		}
		return address_of(sm::grid_create_clip(place.section, target, source, nullptr));
	}

	std::expected<project::ClipAddress, EditRefusal> create_clip_in_track(uint32_t output_id,
	                                                                      uint8_t section) override {
		Output* output = output_for(output_id);
		if (output == nullptr) {
			return std::unexpected{EditRefusal::NothingThere};
		}
		return address_of(sm::grid_create_clip_in_track(section, *output));
	}

	std::expected<void, EditRefusal> remove_clip(project::ClipAddress address) override {
		::Clip* clip = clip_for(address);
		if (clip == nullptr) {
			return std::unexpected{EditRefusal::NothingThere};
		}
		return sm::remove_clip(*clip, false);
	}

	std::expected<void, EditRefusal> delete_clip(project::ClipAddress address) override {
		::Clip* clip = clip_for(address);
		if (clip == nullptr) {
			return std::unexpected{EditRefusal::NothingThere};
		}
		return sm::remove_clip(*clip, true);
	}

	std::expected<project::ClipAddress, EditRefusal> convert_to_audio(project::ClipAddress address) override {
		::Clip* clip = clip_for(address);
		if (clip == nullptr) {
			return std::unexpected{EditRefusal::NothingThere};
		}
		return address_of(sm::convert_to_audio(*clip));
	}

	std::expected<project::ClipAddress, EditRefusal> pending_overdub(project::ClipAddress above, int32_t row,
	                                                                 bool continuous_layering) override {
		::Clip* source = clip_for(above);
		if (source == nullptr) {
			return std::unexpected{EditRefusal::NothingThere};
		}
		return address_of(sm::pending_overdub(
		    *source, row, continuous_layering ? OverDubType::ContinuousLayering : OverDubType::Normal));
	}

	std::expected<deluge::ui::scenes::bind::ArrangementPlacement, EditRefusal>
	insert_into_arrangement(project::ClipAddress address, int32_t pressed_x, int32_t pressed_y) override {
		::Clip* clip = clip_for(address);
		if (clip == nullptr) {
			return std::unexpected{EditRefusal::NothingThere};
		}
		return sm::insert_into_arrangement(*clip, arrangerColumnPos(pressed_x), pressed_y, arrangement_edits());
	}

	void shift_clip_colour(project::ClipAddress address, int8_t offset) override {
		if (::Clip* clip = clip_for(address)) {
			sm::shift_clip_colour(*clip, offset);
		}
	}

	std::expected<project::ClipAddress, EditRefusal> create_grid_track(project::TrackKind kind,
	                                                                   uint8_t section) override {
		const OutputType type = output_type_of(kind);
		if (type == OutputType::SYNTH || type == OutputType::KIT) {
			// The preset comes off the card: the acquisition's completion makes and places the clip.
			storage::PresetRequest request{
			    .consumer = storage::PresetConsumer::SessionNewTrackGrid,
			    .outputType = type,
			    .availability = Availability::INSTRUMENT_UNUSED,
			    .targetSection = section,
			};
			return presetAcquirer.dispatch(request) ? std::unexpected{EditRefusal::Pending}
			                                        : std::unexpected{EditRefusal::NothingThere};
		}
		return address_of(sm::grid_new_track(type, section, nullptr));
	}

	void focus_clip(std::optional<project::ClipAddress> address) override {
		if (!address) {
			sm::focus_clip(nullptr);
		}
		else if (::Clip* clip = clip_for(*address)) {
			sm::focus_clip(clip);
		}
	}

	bool record_arrangement() override {
		Buttons::recordButtonPressUsedUp = true; // RECORD's press is spent on the arrangement, recorded or not
		return sm::record_arrangement(::deluge::gui::ui::play_request());
	}

	bool transpose(int8_t offset, bool master) override {
		if (master) {
			currentSong->adjustMasterTransposeInterval(offset);
			return true;
		}
		return currentSong->transpose(offset);
	}

	void toggle_affect_entire() override { shell_host::toggle_affect_entire(); }

	bool end_arrangement_record() override { return sm::end_arrangement_record(); }

	void set_rows_scroll(int32_t scroll) override { currentSong->persistentView.songViewYScroll = scroll; }

	void set_layout(bool grid) override { sm::set_layout(grid); }

	void show_layout(bool grid) override {
		if (grid) {
			sm::give_tracks_hues(); // as the grid's first draw gives them
		}
		currentSong->persistentView.sessionLayout =
		    grid ? SessionLayoutType::SessionLayoutTypeGrid : SessionLayoutType::SessionLayoutTypeRows;
	}

	void scroll_grid(int32_t dx, int32_t dy) override { sm::scroll_grid(dx, dy); }

	bool move_clip(project::ClipAddress address, int8_t direction) override {
		::Clip* clip = clip_for(address);
		return clip != nullptr && sm::move_clip(*clip, direction);
	}
};

class HostSessionMenus final : public ::deluge::ui::scenes::bind::SessionMenus {
public:
	void convert_to_audio(project::ClipAddress address) override {
		// The session view's own convert: the model's edit, then the new clip takes the knobs and its name shows.
		if (::Clip* clip = clip_for(address)) {
			if (const auto made = sm::convert_to_audio(*clip); made) {
				deluge::gui::shell_host::focus_knobs_on(*made);
				deluge::outcome::raise(
				    deluge::outcome::OutcomeKind::OutputTypeBlink,
				    deluge::base::notify::BlinkOutcome{static_cast<uint8_t>(OutputType::AUDIO), (*made)->id()});
				base::notify::raise(base::notify::Dirty::OutputChanged);
				gui::ui::ShellRuntime::armTickSoon();
			}
		}
	}
};

} // namespace

::deluge::ui::scenes::bind::SessionMenus& session_menus() {
	static constinit HostSessionMenus menus;
	return menus;
}

deluge::ui::scenes::bind::SessionEdits& session_edits() {
	static constinit HostSessionEdits edits;
	return edits;
}

} // namespace deluge::gui::shell_host
