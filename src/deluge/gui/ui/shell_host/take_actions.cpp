#include "ui/scenes/bind/ports/take_actions.h"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/take_actions.h"
#include "gui/ui/take_visit.h"
#include "model/sample/sample_recorder.h"
#include "processing/engines/audio_engine.h"
#include "processing/recording/foreground_recording.h"

#include "ui/scenes/bind/ports/take_actions.h"
import std;

namespace deluge::gui::shell_host {
namespace {

/// The input take the recorder screen runs: one recorder, held from `begin` to `finish` or `orphan`.
class HostTakeActions final : public deluge::ui::scenes::bind::TakeActions {
public:
	[[nodiscard]] bool begin(deluge::ui::scenes::bind::TakeChannels channels) override {
		if (take_ != nullptr) {
			// One take at a time: a second would leave the first published with nothing to finish it.
			return false;
		}
		const bool stereo = channels == deluge::ui::scenes::bind::TakeChannels::STEREO;
		const AudioInputChannel mode = stereo ? AudioInputChannel::STEREO : AudioInputChannel::LEFT;
		take_ = AudioEngine::getNewRecorder(stereo ? 2 : 1, AudioRecordingFolder::RECORD, mode, false, false,
		                                    kInternalButtonPressLatency, false, nullptr, {false});
		if (take_ == nullptr) {
			return false;
		}
		take_->allowFileAlterationAfter = true;
		take_->allowNormalization = true;
		// The render keeps measuring the input for the meter after a threshold take triggers.
		take_->monitorInputLevels.store(take_->startValueThreshold > 0, std::memory_order_relaxed);
		// Publishing is what input monitoring follows (`AudioEngine::setMonitoringMode`).
		AudioEngine::setForegroundRecording(take_, mode);
		return true;
	}
	void end_soon() override {
		if (take_ != nullptr) {
			take_->endSyncedRecording(kInternalButtonPressLatency);
		}
	}
	[[nodiscard]] deluge::ui::scenes::bind::InputLevels take_levels() override {
		if (take_ == nullptr) {
			return {};
		}
		const auto level = take_->getInputLevels();
		return {.left = level.l, .right = level.r};
	}
	[[nodiscard]] bool take_clipped() override {
		// Cleared only once read set: the audio routine raises the flag concurrently, and an unconditional store
		// could wipe a clip it raised between the read and the store.
		if (take_ == nullptr || !take_->recordingClippedRecently) {
			return false;
		}
		take_->recordingClippedRecently = false;
		return true;
	}
	void finish() override {
		if (take_ == nullptr) {
			return;
		}
		take_->pointerHeldElsewhere = false;
		// Unpublished before the discard: `setMonitoringMode`, which runs from the audio routine, dereferences the
		// published recorder, so it must never name one being freed.
		AudioEngine::setForegroundRecording(nullptr, AudioInputChannel::NONE);
		AudioEngine::discardRecorder(take_);
		take_ = nullptr;
	}
	void orphan() override {
		if (take_ == nullptr) {
			return;
		}
		deluge::recording::orphanInputTake();
		take_ = nullptr;
	}

	bool open_visit() override {
		(void)ui::open_take_visit(); // a drum creator's take may have opened it for the row it made
		return ui::take_running();
	}
	void close_visit(bool kept) override {
		ui::close_take_visit(kept ? ui::TakeVisitEnd::Kept : ui::TakeVisitEnd::NotKept);
	}
	/// @brief The take held, or null.
	[[nodiscard]] ::SampleRecorder* take() const { return take_; }

private:
	::SampleRecorder* take_{nullptr}; ///< the take held between `begin` and `finish` or `orphan`
};

/// Constant-initialised, so it links as `.data` into SDRAM with the host's other port objects (`sdram_sections.x`).
constinit HostTakeActions host_take_actions;

} // namespace

deluge::ui::scenes::bind::TakeActions& take_actions() {
	return host_take_actions;
}

::SampleRecorder* input_take() {
	return host_take_actions.take();
}

} // namespace deluge::gui::shell_host
