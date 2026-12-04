/// @file
/// @brief The host's `ArrangementRows`: the arrangement read from the current song, its tracks by their outputs' ids
///        and their instances as the arranger's render reads them, the extent and the zoom limit from the song's
///        instances.

#include "gui/ui/shell_host/shell_host.h"

#include "base/string_format.h"
#include "definitions_cxx.hpp"
#include "gui/views/view.h"
#include "model/clip/clip.h"
#include "model/instrument/cv_instrument.h"
#include "model/instrument/instrument.h"
#include "model/instrument/midi_instrument.h"
#include "model/instrument/non_audio_instrument.h"
#include "model/output.h"
#include "model/song/song.h"
#include "model/topology/render_instances.h"
#include "playback/mode/arrangement.h"
#include "processing/audio_output.h"
#include "ui/scenes/bind/ports/arrangement_rows.h"
#include "util/functions.h"

#include <algorithm>
#include <string>
#include <utility>

namespace deluge::gui::shell_host {

namespace {

namespace bind = deluge::ui::scenes::bind;

/// @return @p output's track, or none for an output the song has given no id.
[[nodiscard]] std::optional<project::TrackId> track_of(const ::Output& output) {
	return output.id().has_value() ? std::optional{project::TrackId{*output.id()}} : std::nullopt;
}

/// @return What the held track's screen names its kind by: a MIDI or CV track's channel, an audio track's monitoring
///         mode.
[[nodiscard]] int32_t kind_detail(const ::Output& output) {
	if (output.type == OutputType::MIDI_OUT || output.type == OutputType::CV) {
		return static_cast<const ::NonAudioInstrument&>(output).getChannel();
	}
	if (output.type == OutputType::AUDIO) {
		return static_cast<int32_t>(static_cast<const ::AudioOutput&>(output).mode);
	}
	return 0;
}

/// @return Whether @p output has a MIDI input learned to it (an audio track has none).
[[nodiscard]] bool input_learned(const ::Output& output) {
	return output.type != OutputType::AUDIO && static_cast<const ::Instrument&>(output).midiInput.containsSomething();
}

[[nodiscard]] bind::InstanceClip clip_kind_of(const ::Clip* clip) {
	if (clip == nullptr) {
		return bind::InstanceClip::EMPTY;
	}
	return clip->isArrangementOnlyClip() ? bind::InstanceClip::ARRANGEMENT_ONLY : bind::InstanceClip::SESSION;
}

/// @return Where @p song's arrangement ends, in ticks: the latest end of any track's last instance, or the play
///         position where a track records into the arrangement and it lies past them.
[[nodiscard]] int32_t arrangement_end(const ::Song& song) {
	int32_t end = 0;
	for (const ::Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		if (output->recordingInArrangement) {
			end = std::max(end, arrangement.getLivePos());
		}
		const model::InstanceList instances = model::instances_of(song, *output);
		if (!instances.empty()) {
			const model::InstanceView last = instances[instances.size() - 1];
			end = std::max(end, last.pos + last.length);
		}
	}
	return end;
}

/// @return The widest zoom, in ticks a column, for an arrangement @p length ticks long whose song counts ticks at
///         @p tick_magnitude: the default zoom while the arrangement fits a screen of it; otherwise a screen of 3 ticks
///         a column (48 ticks) doubled until it holds the arrangement, doubled once more short of the sequence limit.
[[nodiscard]] uint32_t widest_zoom(int32_t length, int32_t tick_magnitude) {
	const uint32_t default_zoom = static_cast<uint32_t>(kDefaultArrangerZoom) << tick_magnitude;
	const auto reach = static_cast<uint32_t>(length);
	if (reach < default_zoom * kDisplayWidth) {
		return default_zoom;
	}
	uint32_t screen = kDisplayWidth * 3;
	while (screen < reach) {
		screen <<= 1;
	}
	if (screen < static_cast<uint32_t>(kMaxSequenceLength >> 1)) {
		screen <<= 1;
	}
	return screen >> kDisplayWidthMagnitude;
}

class HostArrangementRows final : public bind::ArrangementRows {
public:
	[[nodiscard]] std::vector<bind::ArrangementTrack> tracks() const override {
		std::vector<bind::ArrangementTrack> list;
		if (currentSong == nullptr) {
			return list;
		}
		for (::Output* output = currentSong->live.media.first_output; output != nullptr; output = output->next) {
			const std::optional<project::TrackId> track = track_of(*output);
			if (!track) {
				continue; // a track the song has not given an id cannot be named
			}
			list.push_back({
			    .track = *track,
			    .kind = trackKindOf(output->type).value_or(project::TrackKind::SYNTH),
			    .muted = output->mutedInArrangementMode,
			    .soloing = output->soloingInArrangementMode,
			    .armed_for_recording = output->armedForRecording,
			    .wants_arrangement_record = output->wantsToBeginArrangementRecording(),
			    .recording = output->recordingInArrangement,
			    .input_learned = input_learned(*output),
			    .name = output_display_name(*output),
			    .kind_detail = kind_detail(*output),
			});
		}
		return list;
	}

	[[nodiscard]] std::optional<bind::ArrangementTrackStatus> track_status(project::TrackId track) const override {
		const ::Output* const output = output_for(track);
		if (output == nullptr) {
			return std::nullopt;
		}
		return bind::ArrangementTrackStatus{.muted = output->mutedInArrangementMode,
		                                    .soloing = output->soloingInArrangementMode,
		                                    .recording = output->recordingInArrangement};
	}

	[[nodiscard]] std::vector<bind::ArrangementInstance> instances(project::TrackId track, int32_t from,
	                                                               int32_t to) const override {
		std::vector<bind::ArrangementInstance> list;
		::Output* const output = output_for(track);
		if (output == nullptr) {
			return list;
		}
		const std::optional<int32_t> playing_at = play_position();
		for (const model::InstanceView instance : model::instances_of(*currentSong, *output)) {
			::Clip* const clip = instance.clip;
			const bool recording =
			    output->recordingInArrangement && clip != nullptr && clip->getCurrentlyRecordingLinearly();
			int32_t end = instance.pos + instance.length;
			if (recording && playing_at) {
				end = std::max(end, *playing_at);
			}
			if (instance.pos >= to || end <= from) {
				continue;
			}
			list.push_back({
			    .instance = instance.id,
			    .clip = clip != nullptr ? std::optional{project::ClipId{clip->id()}} : std::nullopt,
			    .clip_kind = clip_kind_of(clip),
			    .audio = clip != nullptr && clip->type == ClipType::AUDIO,
			    .section = clip != nullptr ? clip->section() : uint8_t{0},
			    .pos = instance.pos,
			    .length = instance.length,
			    .clip_length = clip != nullptr ? clip->loopLength() : 0,
			    .recording = recording,
			});
		}
		return list;
	}

	[[nodiscard]] std::optional<int32_t> play_position() const override {
		return arrangement.hasPlaybackActive() ? std::optional{arrangement.getLivePos()} : std::nullopt;
	}

	[[nodiscard]] std::optional<int32_t> arrangement_playback_start() const override {
		return currentPlaybackMode == &arrangement ? std::optional{arrangement.playbackStartedAtPos} : std::nullopt;
	}

	[[nodiscard]] std::optional<project::TrackId> track_at(int32_t place) const override {
		if (currentSong == nullptr || currentSong->live.media.first_output == nullptr) {
			return std::nullopt;
		}
		// A place past either end names the first track, as the song's own lookup by place answers.
		::Output* at = currentSong->live.media.first_output;
		int32_t i = 0;
		for (::Output* output = at; output != nullptr; output = output->next, ++i) {
			if (i == place) {
				at = output;
				break;
			}
		}
		return track_of(*at);
	}

	[[nodiscard]] int32_t length() const override { return currentSong != nullptr ? arrangement_end(*currentSong) : 0; }

	[[nodiscard]] uint32_t max_zoom() const override {
		return currentSong != nullptr ? widest_zoom(arrangement_end(*currentSong),
		                                            currentSong->project.transport.inside_world_tick_magnitude)
		                              : 0;
	}

	[[nodiscard]] bind::ArrangementNavigation navigation() const override {
		if (currentSong == nullptr) {
			return {};
		}
		const auto& persistent = currentSong->persistentView;
		return {.x_scroll = persistent.xScroll[NAVIGATION_ARRANGEMENT],
		        .x_zoom = persistent.xZoom[NAVIGATION_ARRANGEMENT],
		        .y_scroll = persistent.arrangementYScroll};
	}

	[[nodiscard]] std::array<std::optional<project::TrackId>, bind::kArrangementRowsOnScreen>
	rows_on_screen() const override {
		static_assert(bind::kArrangementRowsOnScreen == kDisplayHeight);
		std::array<std::optional<project::TrackId>, bind::kArrangementRowsOnScreen> rows{};
		if (currentSong == nullptr) {
			return rows;
		}
		int32_t row = -currentSong->persistentView.arrangementYScroll;
		for (const ::Output* output = currentSong->live.media.first_output; output != nullptr && row < kDisplayHeight;
		     output = output->next, ++row) {
			if (row >= 0) {
				rows[static_cast<std::size_t>(row)] = track_of(*output);
			}
		}
		return rows;
	}

	[[nodiscard]] bool any_soloing() const override {
		return currentSong != nullptr && currentSong->getAnyOutputsSoloingInArrangement();
	}

	[[nodiscard]] bool vu_meter() const override { return view.vuMeterShows(); }
};

} // namespace

::Output* output_for(project::TrackId track) {
	return currentSong != nullptr ? currentSong->outputForId(std::to_underlying(track)) : nullptr;
}

std::string output_display_name(::Output& output) {
	if (!output.name.empty()) {
		return output.name.c_str();
	}
	if (output.type == OutputType::MIDI_OUT) {
		const int32_t channel = static_cast<::NonAudioInstrument&>(output).getChannel();
		if (channel < 16) {
			char buffer[12];
			slotToString(channel + 1, static_cast<::MIDIInstrument&>(output).channelSuffix, buffer, 1);
			return buffer;
		}
		return channel == MIDI_CHANNEL_MPE_LOWER_ZONE   ? "Lower"
		       : channel == MIDI_CHANNEL_MPE_UPPER_ZONE ? "Upper"
		                                                : "Transpose";
	}
	if (output.type == OutputType::CV) {
		const int32_t channel = static_cast<::NonAudioInstrument&>(output).getChannel();
		return channel < both ? std::to_string(channel + 1) : std::string{"1 and 2"};
	}
	return {};
}

const deluge::ui::scenes::bind::ArrangementRows& arrangement_rows() {
	static constinit const HostArrangementRows rows;
	return rows;
}

} // namespace deluge::gui::shell_host
