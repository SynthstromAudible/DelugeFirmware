/// @file
/// @brief The host's `SessionFacts`: the session clips, the grid's tracks, the sections and the resting screen, read
///        from the song and the transport as legacy's session view reads them.

#include "ports/session_facts.h"
#include "board_layout.hpp"
#include "gui/ui/shell_guest_knobs.h"
#include "playback/mode/playback_mode.h"
#include "ports/arrangement_rows.h"
#include "ports/view.h"
#include "project/clip_address.h"
#include "project/track_kind.h"
#include "ui/scenes/bind/ports/pad_colour.h"
#include "ui/scenes/services/global_controls.h"
#include "ui/scenes/session/session_scene.h"

#include "definitions_cxx.hpp"
#include "gui/ui/ui.h"
#include "gui/views/session_root.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip.h"
#include "model/instrument/instrument.h"
#include "model/model_stack.h"
#include "model/output.h"
#include "model/sample/sample.h"
#include "model/sample/sample_recorder.h"
#include "model/sample/waveform_scan.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "processing/stem_export/stem_export.h"
#include "project/mapping_table.h"
#include "storage/flash_storage.h"
#include "ui/scenes/bind/ports/session_facts.h"
#include "ui/views/waveform/peaks.h"

import std.compat;
#include <etl/string.h>

#include "board_layout.hpp"
#include "project/arrangement.h"
#include "project/clip_address.h"
#include "project/track_kind.h"
#include "ui/scenes/bind/ports/clip_facts.h"

import deluge.ui.gfx.color;

using deluge::ui::gfx::Color;

namespace deluge::ports {

namespace {

using deluge::ui::scenes::bind::RowImage;
using deluge::ui::scenes::bind::RowWaveform;
using deluge::ui::scenes::bind::SectionFact;
using deluge::ui::scenes::bind::SessionClipFact;
using deluge::ui::scenes::bind::SessionScreen;

project::TrackKind kind_of(OutputType type) {
	switch (type) {
	case OutputType::KIT:
		return project::TrackKind::KIT;
	case OutputType::MIDI_OUT:
		return project::TrackKind::MIDI_OUT;
	case OutputType::CV:
		return project::TrackKind::CV;
	case OutputType::AUDIO:
		return project::TrackKind::AUDIO;
	default:
		return project::TrackKind::SYNTH;
	}
}

deluge::ui::scenes::bind::PadColour pad_colour(Color c) {
	return {.r = c.r, .g = c.g, .b = c.b};
}

SessionClipFact fact_of(::Clip& clip) {
	const bool audio = clip.type == ClipType::AUDIO;
	const bool learnable = clip.output->type != OutputType::AUDIO && clip.output->type != OutputType::NONE;
	return SessionClipFact{
	    .clip = project::ClipAddress{.clip_id = clip.id()},
	    .output_id = clip.output->id().value_or(0),
	    .kind = kind_of(clip.output->type),
	    .audio = audio,
	    .section = clip.section(),
	    .launch_style = clip.launchStyle(),
	    .active = clip.activeIfNoSolo,
	    .soloing = clip.soloingInSessionMode,
	    .armed = clip.armState != ArmState::OFF,
	    .armed_to_solo = clip.armState == ArmState::ON_TO_SOLO,
	    .armed_for_recording = clip.armedForRecording,
	    .wants_linear_record = clip.wantsToBeginLinearRecording(currentSong),
	    .recording = clip.getCurrentlyRecordingLinearly(),
	    .overdub_clone = audio && static_cast<AudioClip&>(clip).overdubsShouldCloneOutput,
	    .pending_overdub = clip.isPendingOverdub,
	    .loop_length = static_cast<uint32_t>(clip.loopLength()),
	    .has_mute_command = clip.muteMIDICommand.containsSomething(),
	    .input_learned = learnable && static_cast<Instrument*>(clip.output)->midiInput.containsSomething(),
	    .output_hue = clip.output->colour,
	    .track_name = output_display_name(*clip.output),
	    .clip_name = clip.name,
	    .kind_detail = output_kind_detail(*clip.output),
	};
}

::Clip* clip_for(project::ClipAddress address) {
	return currentSong != nullptr ? currentSong->clipForId(address.clip_id) : nullptr;
}

class HostSessionFacts final : public deluge::ui::scenes::bind::SessionFacts {
public:
	[[nodiscard]] std::vector<SessionClipFact> clips() const override {
		std::vector<SessionClipFact> out;
		if (currentSong == nullptr) {
			return out;
		}
		for (::Clip* clip : currentSong->live.clips.session_clips) {
			out.push_back(fact_of(*clip));
		}
		return out;
	}

	[[nodiscard]] std::vector<uint32_t> grid_tracks() const override {
		// Legacy's grid numbers the outputs that have an active clip from the end of the output list, so the list's
		// first such output is the rightmost track.
		std::vector<uint32_t> out;
		if (currentSong == nullptr) {
			return out;
		}
		for (Output* output = currentSong->live.media.first_output; output != nullptr; output = output->next) {
			if (output->getActiveClip() != nullptr) {
				out.push_back(output->id().value_or(0));
			}
		}
		std::ranges::reverse(out);
		return out;
	}

	[[nodiscard]] std::optional<SessionClipFact> clip_at(uint32_t output_id, uint8_t section) const override {
		if (currentSong == nullptr) {
			return std::nullopt;
		}
		for (::Clip* clip : currentSong->live.clips.session_clips) {
			if (clip->output->id() == std::optional<uint32_t>{output_id} && clip->section() == section) {
				return fact_of(*clip);
			}
		}
		return std::nullopt;
	}

	[[nodiscard]] SectionFact section(uint8_t s) const override {
		if (currentSong == nullptr || s >= kMaxNumSections) {
			return {};
		}
		return SectionFact{
		    .colour = pad_colour(defaultClipSectionColours[s]),
		    .repeats = currentSong->project.arrangement.sections[s].num_repetitions,
		    .learned = currentSong->project.mappings.find(project::SectionLaunchTarget{s}) != nullptr,
		};
	}

	[[nodiscard]] RowImage row_image(project::ClipAddress address) const override {
		RowImage out;
		::Clip* clip = clip_for(address);
		if (clip == nullptr) {
			return out;
		}
		if (clip->isPendingOverdub) {
			out.pads.fill({.r = 30, .g = 0, .b = 0});
			return out;
		}
		if (clip->type != ClipType::AUDIO) {
			return out; // an instrument clip's row is drawn from its notes (`ClipRowFacts::clip_row_cells`)
		}
		auto* const audio = static_cast<::AudioClip*>(clip);
		RowWaveform wave{.colour = pad_colour(audio->getColour()),
		                 .reversed = audio->sampleControls.isCurrentlyReversed()};
		const auto& view = currentSong->persistentView;
		const uint32_t zoom = view.xZoom[NAVIGATION_CLIP];
		const int32_t scroll = sessionClipLocalScroll(clip, view.xScroll[NAVIGATION_CLIP], zoom);
		// The sample being recorded while a recording runs (none once it is aborted or full), else the clip's
		::Sample* const sample = audio->recorder != nullptr ? (audio->recorder->status == RecorderStatus::ABORTED
		                                                               || audio->recorder->reachedMaxFileSize
		                                                           ? nullptr
		                                                           : audio->recorder->sample)
		                                                    : static_cast<::Sample*>(audio->sampleHolder.audioFile);
		if (sample != nullptr) {
			int64_t scroll_samples = 0;
			int64_t zoom_samples = 0;
			audio->getScrollAndZoomInSamples(scroll, static_cast<int32_t>(zoom), &scroll_samples, &zoom_samples);
			// The whole row's read: reversed or not, it covers every source column.
			const deluge::ui::views::waveform::PeakRead read = deluge::sample::waveform_columns(
			    *sample,
			    audio->recorder != nullptr ? std::optional<uint64_t>{audio->recorder->numSamplesCaptured}
				                           : std::nullopt,
			    {.scroll = scroll_samples, .zoom = zoom_samples});
			out.complete = !read.pending(0, kDisplayWidth);
			if (out.complete) {
				const int32_t max_peak = sample->getMaxPeakFromZero();
				for (int32_t x = 0; x < kDisplayWidth; ++x) {
					const std::optional<deluge::ui::views::waveform::Peak> peak = read.column(x).peak();
					wave.brightness[x] = peak ? deluge::ui::views::waveform::single_row_brightness(*peak, max_peak) : 0;
				}
			}
		}
		out.waveform = wave;
		return out;
	}

	[[nodiscard]] SessionScreen screen() const override {
		SessionScreen out;
		if (currentSong == nullptr) {
			return out;
		}
		out.song_name = currentSong->project.metadata.name;
		etl::string<10> tempo;
		playbackHandler.getTempoStringForOLED(
		    playbackHandler.calculateBPM(playbackHandler.getTimePerInternalTickFloat()), tempo);
		out.tempo = tempo.c_str();
		etl::string<40> root_and_scale;
		currentSong->getCurrentRootNoteAndScaleName(root_and_scale);
		out.root_and_scale = root_and_scale.c_str();
		out.resampling_at_loop_end = arrangement_playing() && playbackHandler.stopOutputRecordingAtLoopEnd;
		out.stem_export = stemExport.processStarted;
		out.repeats_til_launch = session.numRepeatsTilLaunch;
		out.recording = playbackHandler.recording == RecordingMode::NORMAL;
		out.recording_arrangement = playbackHandler.recording == RecordingMode::ARRANGEMENT;
		etl::string<30> zoom;
		currentSong->getNoteLengthName(zoom, currentSong->persistentView.xZoom[NAVIGATION_CLIP], "-notes", true);
		out.zoom = zoom.c_str();
		return out;
	}

	[[nodiscard]] std::optional<int32_t> launch_countdown() const override {
		if (!playbackHandler.isEitherClockActive() || currentPlaybackMode != &session
		    || session.launchEventAtSwungTickCount == 0) {
			return std::nullopt;
		}
		return session.getNumSixteenthNotesRemainingTilLaunch();
	}

	[[nodiscard]] bool arrangement_playing() const override {
		return playbackHandler.playbackState != 0 && currentPlaybackMode == &arrangement;
	}

	[[nodiscard]] bool session_playing() const override {
		return playbackHandler.playbackState != 0 && currentPlaybackMode == &session;
	}

	[[nodiscard]] bool any_soloing() const override {
		return currentSong != nullptr && currentSong->getAnyClipsSoloing();
	}

	[[nodiscard]] deluge::ui::scenes::bind::GridSettings grid_settings() const override {
		using Mode = deluge::ui::scenes::bind::GridSettings::DefaultMode;
		return deluge::ui::scenes::bind::GridSettings{
		    .default_mode = FlashStorage::defaultGridActiveMode == GridDefaultActiveModeGreen  ? Mode::Launch
			                : FlashStorage::defaultGridActiveMode == GridDefaultActiveModeBlue ? Mode::Edit
			                                                                                   : Mode::Selection,
		    .green_selection = FlashStorage::gridAllowGreenSelection,
		    .empty_pads_unarm = FlashStorage::gridEmptyPadsUnarm,
		    .empty_pads_create_rec = FlashStorage::gridEmptyPadsCreateRec,
		    .loop_pads = runtimeFeatureSettings.get(RuntimeFeatureSettingType::EnableGridViewLoopPads)
		                 == RuntimeFeatureStateToggle::On,
		    .launch_playhead = runtimeFeatureSettings.get(RuntimeFeatureSettingType::EnableLaunchEventPlayhead)
		                       == RuntimeFeatureStateToggle::On,
		};
	}

	[[nodiscard]] bool grid_layout() const override {
		return currentSong != nullptr
		       && currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid;
	}

	[[nodiscard]] int32_t grid_scroll_x() const override {
		return currentSong != nullptr ? currentSong->persistentView.songGridScrollX : 0;
	}

	[[nodiscard]] int32_t grid_scroll_y() const override {
		// A song file's scroll is read as written, so it is held to the sections here as the grid's own scroll is.
		return currentSong != nullptr ? std::clamp<int32_t>(currentSong->persistentView.songGridScrollY, 0,
		                                                    kMaxNumSections - kDisplayHeight)
		                              : 0;
	}

	[[nodiscard]] deluge::ui::scenes::bind::SessionNavigation navigation() const override {
		deluge::ui::scenes::bind::SessionNavigation out{};
		if (currentSong == nullptr) {
			return out;
		}
		const auto& v = currentSong->persistentView;
		out.clip = {.x_scroll = v.xScroll[NAVIGATION_CLIP],
		            .x_zoom = v.xZoom[NAVIGATION_CLIP],
		            .triplets_on = v.tripletsOn,
		            .triplets_level = v.tripletsLevel};
		if (::Clip* longest = currentSong->getLongestClip(true, false); longest != nullptr) {
			out.max_zoom = longest->getMaxZoom();
			out.max_length = static_cast<uint32_t>(longest->loopLength());
		}
		return out;
	}

	[[nodiscard]] deluge::ui::scenes::bind::RowPlay row_play(deluge::project::ClipAddress address) const override {
		deluge::ui::scenes::bind::RowPlay out{};
		::Clip* clip = currentSong != nullptr ? currentSong->clipForId(address.clip_id) : nullptr;
		if (clip == nullptr || playbackHandler.playbackState == 0 || !currentSong->isClipActive(clip)
		    || playbackHandler.ticksLeftInCountIn != 0) {
			return out;
		}
		out.shown = true;
		out.recording_linearly = clip->getCurrentlyRecordingLinearly();
		out.armed = clip->armState != ArmState::OFF;
		if (!playbackHandler.isEitherClockActive()) {
			out.tempoless = true;
			return out;
		}
		const auto& v = currentSong->persistentView;
		const uint32_t zoom = v.xZoom[NAVIGATION_CLIP];
		out.local_scroll = static_cast<int32_t>(std::min<uint32_t>(
		    (clip->loopLength() - 1) / (zoom * kDisplayWidth) * zoom * kDisplayWidth, v.xScroll[NAVIGATION_CLIP]));
		::Clip* to = clip->getClipToRecordTo();
		int32_t live = to->getLivePos();
		// Recording to another clip: its position folded into this one's loop, reversed again where it plays back.
		if (to != clip) {
			const int32_t repeat = static_cast<int32_t>(static_cast<uint32_t>(live) / clip->loopLength());
			live -= repeat * clip->loopLength();
			if (clip->sequenceDirectionMode == SequenceDirection::REVERSE
			    || (clip->sequenceDirectionMode == SequenceDirection::PINGPONG && (repeat & 1) != 0)) {
				live = -live;
				if (live < 0) {
					live += clip->loopLength();
				}
			}
		}
		out.live_pos = live;
		return out;
	}

	[[nodiscard]] std::optional<project::ClipAddress> current_clip() const override {
		const ::Clip* const clip = currentSong != nullptr ? currentSong->getCurrentClip() : nullptr;
		return clip != nullptr ? std::optional{project::ClipAddress{.clip_id = clip->id()}} : std::nullopt;
	}

	[[nodiscard]] bool frontmost() const override {
		return deluge::ports::view::root_takes_input()
		       && deluge::ports::view::root_is(deluge::ui::scenes::session::kSessionSceneKind);
	}

	[[nodiscard]] bool transitioning() const override {
		// Exclusive modes, which a held button's mode bits ORed in do not end.
		for (const uint32_t mode : {UI_MODE_INSTRUMENT_CLIP_EXPANDING, UI_MODE_INSTRUMENT_CLIP_COLLAPSING,
		                            UI_MODE_AUDIO_CLIP_EXPANDING, UI_MODE_AUDIO_CLIP_COLLAPSING,
		                            UI_MODE_EXPLODE_ANIMATION, UI_MODE_IMPLODE_ANIMATION, UI_MODE_ANIMATION_FADE}) {
			if (isUIModeActive(mode)) {
				return true;
			}
		}
		return false;
	}

	[[nodiscard]] int32_t rows_scroll() const override {
		return currentSong != nullptr ? currentSong->persistentView.songViewYScroll : 0;
	}

	[[nodiscard]] bool any_armed() const override {
		if (currentSong == nullptr) {
			return false;
		}
		const auto& clips = currentSong->live.clips.session_clips;
		return std::ranges::any_of(clips, [](const ::Clip* clip) { return clip->armState != ArmState::OFF; });
	}

	[[nodiscard]] bool arm_flash_on() const override {
		return deluge::gui::ui::sharedGlobalControls().clip_arm_flash_on();
	}

	[[nodiscard]] project::TrackKind new_track_kind(std::optional<project::TrackKind> last) const override {
		if (FlashStorage::defaultUseLastClipType && last) {
			return *last;
		}
		return kind_of(FlashStorage::defaultNewClipType);
	}

	[[nodiscard]] project::TrackKind new_clip_kind(std::optional<project::TrackKind> last) const override {
		project::TrackKind kind = kind_of(FlashStorage::defaultNewClipType);
		if (FlashStorage::defaultUseLastClipType && last) {
			kind = *last;
		}
		// Neither a CV nor an audio clip first: an audio clip cannot become another type, and a third CV clip
		// blocks every other.
		if (FlashStorage::defaultNewClipType == OutputType::NONE || kind == project::TrackKind::CV
		    || kind == project::TrackKind::AUDIO) {
			kind = project::TrackKind::SYNTH;
		}
		return kind;
	}
};

} // namespace

const deluge::ui::scenes::bind::SessionFacts& session_facts() {
	static constinit HostSessionFacts facts;
	return facts;
}

} // namespace deluge::ports
