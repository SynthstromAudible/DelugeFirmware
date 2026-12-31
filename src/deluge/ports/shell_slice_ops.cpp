/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "ports/shell_slice_ops.h"
#include "base/error.h"
#include "definitions_cxx.hpp"
#include "ports/audition_voices.h"

#include "model/instrument/slice_core.h"
#include "model/instrument/sound_target.h"
#include "model/sample/sample.h"
#include "ports/browser_host.h"
#include "ports/view.h"
#include "ports/waveforms.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound_drum.h"
#include "storage/audio/async_sample_load.h"
#include "storage/audio/audio_file.h"
#include "storage/audio/latest_sample_load.h"
#include "storage/audio/sample_load_walk.h"
#include "storage/multi_range/multisample_range.h"
#include "ui/scenes/bind/ports/error_code.h"
#include "ui/scenes/browser/browser_scene.h"
#include "ui/scenes/root_kinds.h"
#include "ui/scenes/slicing/slicer_scene.h"

import std.compat;

using deluge::model::SliceCore;

namespace deluge::gui::ui {

namespace {

/// @brief @p error as the scenes say it.
deluge::ui::scenes::bind::ErrorCode error_code(Error error) {
	return {.code = static_cast<int16_t>(std::to_underlying(error))};
}

using deluge::ui::scenes::slicing::PreviewRequest;
using deluge::ui::scenes::slicing::SliceCommit;
using deluge::ui::scenes::slicing::slicer_scene;

/// @brief `SlicerScene`'s host: every call names the sound the menu edits (`menuTarget`), then does what
///        the legacy `Slicer` does through the same `SliceCore`.
class HostSliceOps final : public deluge::ui::scenes::slicing::SliceOps {
public:
	/// The preview's sound stops, as `AudioEngine::stopAnyPreviewing`'s does; its holder stays bound, because it is
	/// what keeps the sample the slicer shows loaded.
	void stop_previewing() override { AudioEngine::sampleForPreview->killAllVoices(); }
	void kill_voices() override { core_.kill_voices(); }
	void audition(const PreviewRequest& req) override {
		if (sample_ == nullptr || !retargetToMenu()) {
			return;
		}
		core_.audition(*sample_, SliceCore::AuditionTarget{.startPoint = req.start_point,
		                                                   .endPoint = req.end_point,
		                                                   .transpose = req.transpose,
		                                                   .on = req.on});
	}
	void cancel_audition() override { core_.cancel_audition(); }
	/// The slicer closed: SLICE names nothing until the next open, which looks its file up again.
	void closed() override {
		sample_ = nullptr;
		play_position_.reset();
	}
	/// The position `poll` read this tick: the scene asks while it renders, which walks no voices.
	std::optional<int32_t> play_position() override { return play_position_; }
	void restore_full_range() override { (void)core_.restore_full_range(); }
	bool begin_commit(const SliceCommit& commit) override {
		if (core_.slicing() || path_.empty() || !retargetToMenu()) {
			return false;
		}
		SliceCore::Target target{};
		target.isManual = commit.is_manual;
		target.sliceCount = commit.slice_count;
		for (int32_t i = 0; i < MAX_MANUAL_SLICES; i++) {
			target.manualPoints[i] =
			    SliceItem{.startPos = commit.points[i].start_pos, .transpose = commit.points[i].transpose};
		}
		// The slicer stays open on its sample if the slice fails, and the preview's holder is what keeps it loaded.
		core_.begin_slice(target, path_, SliceCore::Preview::Keep);
		return true;
	}

	/// @brief Open the slicer on @p path: at once, with the preview left sounding, when the preview's drum already
	/// holds
	///        that file (main's `openUI(&slicer)` stops nothing); else start loading it into the preview's drum.
	void open(std::string_view path) {
		path_ = std::string{path};
		sample_ = nullptr;
		if (const auto* held = heldPreview(); held != nullptr && held->sampleHolder.filePath == path_) {
			if (auto* sample = static_cast<Sample*>(held->sampleHolder.audioFile); sample != nullptr) {
				// An earlier open still loading would land over this one.
				open_load_.cancel();
				sample_ = sample;
				const uint64_t identity = deluge::ports::waveform_identity(*sample);
				slicer_scene().open(deluge::ui::scenes::slicing::SliceFile{.identity = identity, .path = path_},
				                    deluge::ui::scenes::browser::browser_scene().shown_waveform(identity));
				deluge::ports::shellSliceReady(true);
				return;
			}
		}
		AudioEngine::stopAnyPreviewing(); // also unbinds the preview's holder, so the load looks the path up
		MultisampleRange* range =
		    static_cast<MultisampleRange*>(AudioEngine::sampleForPreview->getOrCreateFirstRange(0));
		if (range == nullptr) {
			deluge::ports::shellSliceReady(false, error_code(Error::INSUFFICIENT_RAM));
			return;
		}
		range->sampleHolder.filePath.assign(path_);
		open_load_.request(
		    deluge::storage::SampleDemand{
		        .holder = &range->sampleHolder,
		        .manuallySelected = true,
		        .clusterLoadInstruction = CLUSTER_ENQUEUE,
		    },
		    /*context=*/nullptr, 0);
	}

	void poll() {
		if (!busy() && sample_ == nullptr) {
			play_position_.reset();
			return;
		}
		// The audition and the slice act on what the menu edits now; one that names no sound leaves them on
		// the one they began on.
		(void)retargetToMenu();
		poll_open();
		core_.tick_audition();
		if (const std::optional<SliceCore::SliceEnd> end = core_.tick_slice()) {
			if (end->landed) {
				// `doSlice`'s `exitAndNeverDeleteDrum` closes the menu and the browser with the slicer.
				deluge::ui::scenes::browser::browser_scene().long_press_done(true);
				if (deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kInstrumentClip)) {
					deluge::ports::view::redraw_grid();
				}
			}
			slicer_scene().commit_done(end->landed, end->error != Error::NONE ? std::optional{error_code(end->error)}
			                                                                  : std::nullopt);
		}
		play_position_ = sample_ != nullptr ? core_.play_position() : std::nullopt;
	}

	/// @brief Drop what the guest's close leaves behind: a pending open, the sample the slicer was open on and a held
	///        audition, which would otherwise land in whatever the next guest edits. A slice that is out cannot be
	///        dropped; the close is refused while one is (`slicing`). The scene lets its file go too: no slicer shows
	///        after the close, and a reopen reads afresh.
	void release() {
		open_load_.cancel();
		core_.cancel_audition();
		sample_ = nullptr;
		play_position_.reset();
		slicer_scene().open(std::nullopt);
	}

	/// @return The sample the slicer is open on, or null before an open, after a close and after a release.
	[[nodiscard]] ::Sample* sample() const { return sample_; }

	[[nodiscard]] bool slicing() const { return core_.slicing(); }
	[[nodiscard]] bool busy() const { return open_load_.pending() || core_.slicing() || core_.audition_pending(); }

private:
	/// @brief Aim the slice at the sound the menu edits; false, aiming at nothing, when the menu names no sound
	///        with a source and range (its context forgotten by a teardown), so a commit or an audition is refused.
	bool retargetToMenu() {
		const deluge::model::SoundTarget target = deluge::ports::menuTarget();
		if (target.sound == nullptr || target.source == nullptr || target.range == nullptr) {
			return false;
		}
		core_.retarget(target);
		return true;
	}

	/// @brief The preview drum's range while it holds a sample file, else null.
	static const MultisampleRange* heldPreview() {
		SourceResources& source = AudioEngine::sampleForPreview->sourceResources[0];
		if (source.ranges.empty()) {
			return nullptr;
		}
		const auto* range = static_cast<const MultisampleRange*>(source.ranges.getElement(0));
		const AudioFile* file = range->sampleHolder.audioFile;
		return file != nullptr && file->type == AudioFileType::SAMPLE ? range : nullptr;
	}

	void poll_open() {
		using Result = deluge::storage::LatestSampleLoad<uint32_t>::Result;
		using Reason = deluge::storage::AsyncSampleLoad::Reason;
		const auto outcome = open_load_.tick();
		if (!outcome.has_value()) {
			return;
		}
		const auto* range =
		    static_cast<const MultisampleRange*>(AudioEngine::sampleForPreview->getOrCreateFirstRange(0));
		Sample* sample = range != nullptr ? static_cast<Sample*>(range->sampleHolder.audioFile) : nullptr;
		if (outcome->result == Result::Bound && sample != nullptr) {
			sample_ = sample;
			const uint64_t identity = deluge::ports::waveform_identity(*sample);
			slicer_scene().open(deluge::ui::scenes::slicing::SliceFile{.identity = identity, .path = path_},
			                    deluge::ui::scenes::browser::browser_scene().shown_waveform(identity));
			deluge::ports::shellSliceReady(true);
			return;
		}
		std::optional<deluge::ui::scenes::bind::ErrorCode> error;
		if (outcome->result == Result::Failed) {
			if (outcome->reason == Reason::Stalled || outcome->reason == Reason::CardUnusable) {
				error = error_code(Error::SD_CARD);
			}
		}
		else if (outcome->error != Error::NONE) {
			error = error_code(outcome->error);
		}
		deluge::ports::shellSliceReady(false, error);
	}

	SliceCore core_{deluge::ports::audition_voices(), &deluge::ports::current_audition_clip};
	deluge::storage::LatestSampleLoad<uint32_t> open_load_{};
	std::string path_{};
	Sample* sample_ = nullptr;
	std::optional<int32_t> play_position_{};
};

HostSliceOps& host() {
	static HostSliceOps ops;
	return ops;
}

} // namespace

::Sample* shellSlicedSample() {
	return host().sample();
}

void wireShellSliceOps() {
	slicer_scene().set_ops(&host());
}

void openShellSlice(std::string_view path) {
	host().open(path);
}

void pollShellSlicer() {
	host().poll();
}

bool shellSlicerBusy() {
	return host().busy();
}

bool shellSliceOut() {
	return host().slicing();
}

void releaseShellSlicerBeforeClose() {
	host().release();
}

} // namespace deluge::gui::ui
