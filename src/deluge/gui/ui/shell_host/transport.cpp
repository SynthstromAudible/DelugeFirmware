#include "ui/scenes/bind/ports/transport.h"
#include "gui/ui/legacy_ui_modes.h"
#include "gui/ui/shell_host/transport.h"
#include "model/song/song.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/playback_mode.h"
#include "playback/playback_handler.h"

#include "ui/scenes/bind/ports/transport.h"
import std.compat;

namespace deluge::gui::shell_host {
namespace {

static_assert(static_cast<int>(RecordingMode::OFF)
              == std::to_underlying(deluge::ui::scenes::bind::TransportRecording::OFF));
static_assert(static_cast<int>(RecordingMode::NORMAL)
              == std::to_underlying(deluge::ui::scenes::bind::TransportRecording::NORMAL));
static_assert(static_cast<int>(RecordingMode::ARRANGEMENT)
              == std::to_underlying(deluge::ui::scenes::bind::TransportRecording::ARRANGEMENT));

/// The transport's state, read from `playbackHandler`, `currentPlaybackMode`, `actionLogger` and the current song.
class HostTransport final : public deluge::ui::scenes::bind::Transport {
public:
	[[nodiscard]] bool playing() const override { return playbackHandler.playbackState != 0; }
	[[nodiscard]] bool clocks_active() const override { return playbackHandler.isEitherClockActive(); }
	[[nodiscard]] deluge::ui::scenes::bind::TransportRecording recording() const override {
		using deluge::ui::scenes::bind::TransportRecording;
		switch (playbackHandler.recording) {
		case RecordingMode::OFF:
			return TransportRecording::OFF;
		case RecordingMode::NORMAL:
			return TransportRecording::NORMAL;
		case RecordingMode::ARRANGEMENT:
			return TransportRecording::ARRANGEMENT;
		}
		return TransportRecording::OFF;
	}
	[[nodiscard]] bool metronome_on() const override { return playbackHandler.metronomeOn; }
	[[nodiscard]] bool undo_allowed() const override { return deluge::gui::ui::reversion_allowed(); }
	[[nodiscard]] bool record_allowed() const override { return deluge::gui::ui::record_toggle_allowed(); }
	[[nodiscard]] bool midi_tap_allowed() const override { return deluge::gui::ui::midi_tap_allowed(); }
	[[nodiscard]] bool loop_allowed() const override { return deluge::gui::ui::loop_allowed(); }
	[[nodiscard]] bool overdubs_pending() const override {
		return currentSong != nullptr && currentSong->hasAnyPendingNextOverdubs();
	}
	[[nodiscard]] int32_t count_in_visual() const override { return playbackHandler.count_in_visual(); }
	[[nodiscard]] bool count_in_active() const override { return playbackHandler.count_in_active(); }
	[[nodiscard]] uint16_t tap_presses() const override { return playbackHandler.tap_presses(); }
	[[nodiscard]] bool fill_held() const override { return currentSong != nullptr && currentSong->isFillModeActive(); }
	[[nodiscard]] bool arrangement_mode() const override { return currentPlaybackMode == &arrangement; }
	[[nodiscard]] std::optional<int32_t> arrangement_playback_start() const override {
		return arrangement_mode() ? std::optional{arrangement.playbackStartedAtPos} : std::nullopt;
	}
};

} // namespace

const deluge::ui::scenes::bind::Transport& transport() {
	static const HostTransport state;
	return state;
}

} // namespace deluge::gui::shell_host
