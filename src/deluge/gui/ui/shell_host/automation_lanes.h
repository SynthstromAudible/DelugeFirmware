#pragma once

/// @file
/// @brief What the automation view's hosts share about a lane: where its address keeps it, the clip it is in, the
///        length it spans, and the view's columns over a window.
///
/// Nothing here divides on the integer unit: a triplets view's columns divide through the FPU
/// (`base::numeric::divide`).

#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/arrangement_rows.h"
#include "gui/ui/shell_host/knob_focus.h"
#include "model/clip/clip.h"
#include "model/edits/midi_cc_model.h"
#include "model/output.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_stack.h"
#include "model/song/song.h"
#include "modulation/midi/midi_param_collection.h"
#include "project/owner_plugin.h"
#include "project/param_address.h"
#include "ui/controls/knob_focus.h"
#include "ui/scenes/bind/param_facts.h"
#include "ui/scenes/bind/ports/automation_types.h"

#include "plugin/types/param.h"
#include "ui/controls/knob_focus.h"
#include "ui/scenes/bind/ports/arrangement_rows.h"
import std.compat;
import deluge.base.numeric.divide;

namespace deluge::gui::shell_host::automation {

/// The ticks one automation node spans: a range's ends are written one node wide.
inline constexpr int32_t kParamNodeWidth = 3;

/// The display position of knob position 0.
inline constexpr int32_t kKnobOffset = 64;

/// A MIDI clip's CCs past the real ones: its expression lanes, by dimension.
[[nodiscard]] constexpr std::optional<uint32_t> expression_of_cc(uint32_t cc) {
	switch (cc) {
	case CC_NUMBER_PITCH_BEND:
		return X_PITCH_BEND;
	case CC_NUMBER_Y_AXIS:
		return Y_SLIDE_TIMBRE;
	case CC_NUMBER_AFTERTOUCH:
		return Z_PRESSURE;
	default:
		return std::nullopt;
	}
}

/// The address a lane of @p address is kept at: a MIDI clip's pitch bend, Y and aftertouch CCs are its expression
/// lanes.
[[nodiscard]] inline project::ParamAddress lane_address(const project::ParamAddress& address) {
	if (address.space != project::ParamSpace::MIDI_CC) {
		return address;
	}
	const std::optional<uint32_t> dimension = expression_of_cc(address.id.value);
	if (!dimension) {
		return address;
	}
	project::ParamAddress at = address;
	at.space = project::ParamSpace::EXPRESSION;
	at.id = plugin::ParamId{*dimension};
	return at;
}

/// Whose table @p address's ENGINE id is in: the host chain's for the song, a clip's own, a kit's or an audio track's
/// own; the instrument's for a sound.
[[nodiscard]] inline project::OwnerPlugin plugin_of(const project::ParamAddress& address) {
	switch (address.owner.kind) {
	case project::OwnerId::Kind::SONG:
	case project::OwnerId::Kind::CLIP:
		return project::OwnerPlugin::GLOBAL_EFFECTABLE;
	case project::OwnerId::Kind::INSTRUMENT:
		if (const ::Output* output = currentSong != nullptr ? currentSong->outputForId(address.owner.id) : nullptr;
		    output != nullptr && (output->type == OutputType::KIT || output->type == OutputType::AUDIO)) {
			return project::OwnerPlugin::GLOBAL_EFFECTABLE;
		}
		return project::OwnerPlugin::INSTRUMENT;
	case project::OwnerId::Kind::DRUM:
	case project::OwnerId::Kind::NOTE_ROW:
		break;
	}
	return project::OwnerPlugin::INSTRUMENT;
}

/// Whether @p address's lane is a cable's depth (Q30), by its param's descriptor: an expression lane is not, wherever
/// its owner keeps it.
[[nodiscard]] inline bool is_cable_lane(const project::ParamAddress& address) {
	const project::ParamAddress at = lane_address(address);
	return deluge::ui::scenes::bind::is_cable(project::PluginParam{.plugin = plugin_of(at), .target = at.target()});
}

/// The song's clip @p owner's lanes are in: an audio, MIDI or CV clip's own, or the clip an instrument or drum's are.
[[nodiscard]] inline ::Clip* clip_of(const project::OwnerId& owner, std::optional<uint32_t> clip_id) {
	if (currentSong == nullptr) {
		return nullptr;
	}
	if (owner.kind == project::OwnerId::Kind::CLIP) {
		return currentSong->clipForId(owner.id);
	}
	return clip_id ? currentSong->clipForId(*clip_id) : nullptr;
}

[[nodiscard]] inline ::Clip* clip_of(const deluge::ui::scenes::bind::LaneOwner& owner) {
	return clip_of(owner.owner, owner.clip_id);
}

/// The CC @p address (a lane's address) names on a MIDI clip that does not hold it yet; none for any other param, a CC
/// the clip holds, or an owner with no MIDI clip.
[[nodiscard]] inline std::optional<uint8_t> cc_to_make(const project::ParamAddress& address) {
	if (currentSong == nullptr || address.space != project::ParamSpace::MIDI_CC) {
		return std::nullopt;
	}
	const std::optional<bridge::MidiCcs> ccs =
	    bridge::midi_ccs_at(*currentSong, {.owner = address.owner, .clip_id = address.clip_id});
	const auto cc = static_cast<int32_t>(address.id.value);
	if (!ccs || ccs->collection->findAutoParam(cc) != nullptr) {
		return std::nullopt;
	}
	return static_cast<uint8_t>(cc);
}

/// The lane @p address (a lane's address) names, as the view shows it: a display makes nothing, so a lane the owner
/// does not hold yet (a MIDI clip's CC, a cable, an expression set) is none until an edit's write makes it.
[[nodiscard]] inline std::optional<bridge::LaneTarget> lane_shown(const project::ParamAddress& address) {
	if (currentSong == nullptr) {
		return std::nullopt;
	}
	std::optional<bridge::LaneTarget> lane = bridge::lane_exact_found(*currentSong, address);
	return lane && lane->auto_param != nullptr ? lane : std::nullopt;
}

/// The length a lane spans: the arrangement's for the song, else its clip's, or its kit row's own when the row
/// loops on its own. A lane its owner does not hold yet spans its owner's length.
[[nodiscard]] inline int32_t effective_length(const project::ParamAddress& address,
                                              const std::optional<bridge::LaneTarget>& lane) {
	if (address.owner.kind == project::OwnerId::Kind::SONG) {
		return arrangement_rows().length();
	}
	if (lane) {
		return bridge::lane_timing(*lane).loop_length;
	}
	if (currentSong == nullptr) {
		return 0;
	}
	if (const std::optional<bridge::LaneTarget> sound = bridge::sound_lane_exact(*currentSong, address)) {
		return bridge::lane_timing(*sound).loop_length;
	}
	const std::optional<bridge::OwnerLane> owner = bridge::owner_lane_at(*currentSong, address);
	return owner ? bridge::lane_timing(owner->lane).loop_length : 0;
}

/// Whether the knobs are on @p clip, a CV clip: its track has no controls of its own, so the knobs hold no lane, yet
/// `main`'s knobs act on the clip's own model stack (the expression lanes the automation view edits).
[[nodiscard]] inline bool knobs_on_cv_clip(const ::Clip* clip) {
	const auto* cv = std::get_if<deluge::ui::controls::NoControlsFocus>(&deluge::gui::shell_host::knob_focus().owner);
	return clip != nullptr && cv != nullptr && deluge::gui::shell_host::knobs_on_current_song()
	       && cv->kind == deluge::ui::controls::NoControlsFocus::Kind::CvTrack && cv->clip_id == clip->id();
}

/// Whether the gold knobs act on a timeline other than @p address's: the song's for its own lanes, else its clip.
[[nodiscard]] inline bool knobs_elsewhere(const project::ParamAddress& address) {
	const ::TimelineCounter* const knobs = deluge::gui::shell_host::knob_timeline_counter();
	if (address.owner.kind == project::OwnerId::Kind::SONG) {
		return knobs != static_cast<const ::TimelineCounter*>(currentSong);
	}
	const ::Clip* const clip = clip_of(address.owner, address.clip_id);
	if (knobs == nullptr && knobs_on_cv_clip(clip)) {
		return false;
	}
	return knobs != static_cast<const ::TimelineCounter*>(clip);
}

/// The view's timeline over a window: a column's left edge, as the view lays its columns out, triplets included.
struct Columns {
	int32_t scroll = 0;
	uint32_t zoom = 0;
	bool triplets = false; ///< the triplets view, which the automation view always supports
	uint32_t level = 0;    ///< ticks in one of three triplets

	/// The columns over @p window.
	[[nodiscard]] static constexpr Columns over(deluge::ui::scenes::bind::LaneWindow window) {
		return {
		    .scroll = window.x_scroll,
		    .zoom = window.x_zoom,
		    .triplets = window.triplets_on,
		    .level = window.triplets_level,
		};
	}

	/// The tick at @p square's left edge. A triplets view's undefined squares repeat the next square's edge.
	[[nodiscard]] int32_t pos(int32_t square) const {
		if (triplets && zoom < level) {
			const uint32_t block = level * 3;
			const auto prev_block_start = static_cast<int32_t>(
			    static_cast<uint32_t>(base::numeric::trunc_div(static_cast<uint32_t>(scroll), block)) * block);
			const auto block_start_rel =
			    static_cast<int32_t>(base::numeric::trunc_div(prev_block_start - scroll, 3)) * 4;
			const auto zoom_triplet = static_cast<uint32_t>(base::numeric::trunc_div(int64_t{zoom} * 4, 3));
			auto rel = static_cast<int32_t>(static_cast<uint32_t>(square) * zoom_triplet
			                                - static_cast<uint32_t>(block_start_rel));
			const auto blocks_in =
			    static_cast<uint32_t>(base::numeric::trunc_div(static_cast<uint32_t>(rel), int64_t{level} * 4));
			const auto triplets_in = static_cast<uint32_t>(base::numeric::trunc_div(static_cast<uint32_t>(rel), level));
			if ((triplets_in & 3U) == 3U) {
				rel = static_cast<int32_t>((blocks_in + 1) * level * 3);
			}
			else {
				rel -= static_cast<int32_t>(blocks_in * level);
			}
			return rel + prev_block_start;
		}
		if (triplets && zoom < level * 2) {
			return static_cast<int32_t>(static_cast<uint32_t>(scroll) + static_cast<uint32_t>(square) * zoom
			                            + ((static_cast<uint32_t>(square) & 1U) * level >> 1));
		}
		return static_cast<int32_t>(static_cast<uint32_t>(scroll) + static_cast<uint32_t>(square) * zoom);
	}

	/// Whether @p square is a square of the timeline: a triplets view zoomed in leaves every fourth undefined.
	[[nodiscard]] bool defined(int32_t square) const {
		return !triplets || zoom > level || pos(square + 1) > pos(square);
	}

	/// The ticks @p square spans, cut at @p length.
	[[nodiscard]] int32_t width(int32_t square, int32_t length) const {
		return std::min(length, pos(square + 1)) - pos(square);
	}
};

} // namespace deluge::gui::shell_host::automation
