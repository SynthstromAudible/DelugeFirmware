#pragma once
/// @file
/// @brief A session scene played by gestures on a real song: the rows or grid layout, the pads, buttons and encoders a
///        player uses, and the song's own state read back (a clip's launch flags, the undo log, the mapping table).
///
/// `Play` owns a rig on a song of the case's kind and the scene on its own shell over a fake board. A gesture is fed
/// the way the board feeds it (through the input lowering and the router's order), then the shell ticks, so a hold's
/// timers run and a launch's effect on the song is in place by the time the call returns. Nothing here reads a pad
/// colour or a pixel: a spec asserts what a gesture does to the song, which modes are up and what an undo restores.

#include "definitions_cxx.hpp"
#include "gui/ui/shell_guest_knobs.h"
#include "gui/ui/shell_host/session_facts.h"
#include "model/action/action_logger.h"
#include "model/clip/clip.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "storage/flash_storage.h"
#include "support/popup_capture.h"
#include "support/scene_steps.h"
#include "support/session_rig.h"
#include "support/session_song.h"
#include "ui/scenes/session/session_scene.h"
#include "ui/shell/profile.h"
#include "ui/widgets/core/input.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace deluge::ui::test::session_behaviour {

namespace ss = deluge::ui::test::session;
namespace diff = deluge::ui::test::differential;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

namespace detail {
inline ss::Rig* g_rig = nullptr;
inline ss::SongKind g_kind = ss::SongKind::EightClips;
inline bool g_playing = false;
inline void enter_view() {
	g_rig->reseed(g_kind);
	if (g_playing) {
		ss::Rig::play();
	}
}
} // namespace detail

/// @brief The kind an empty row's press makes while it lives, restored after: a MIDI clip needs no preset read, so the
///        press makes its clip at once.
class NewClipKind {
public:
	explicit NewClipKind(OutputType kind)
	    : kind_(FlashStorage::defaultNewClipType), use_last_(FlashStorage::defaultUseLastClipType) {
		FlashStorage::defaultNewClipType = kind;
		FlashStorage::defaultUseLastClipType = false;
	}
	NewClipKind(const NewClipKind&) = delete;
	NewClipKind& operator=(const NewClipKind&) = delete;
	~NewClipKind() {
		FlashStorage::defaultNewClipType = kind_;
		FlashStorage::defaultUseLastClipType = use_last_;
	}

private:
	OutputType kind_;
	bool use_last_;
};

/// @brief The grid layout's settings while it lives, restored after: which mode a mode pad's release leaves, whether a
///        Launch press selects before it launches, what an empty pad on a track does, the loop pads and the playhead.
class GridPrefs {
public:
	struct Values {
		GridDefaultActiveMode mode = GridDefaultActiveModeSelection;
		bool green_selection = false;
		bool empty_pads_unarm = false;
		bool empty_pads_create_rec = false;
		bool loop_pads = false;
	};
	explicit GridPrefs(const Values& v)
	    : mode_(FlashStorage::defaultGridActiveMode), green_(FlashStorage::gridAllowGreenSelection),
	      unarm_(FlashStorage::gridEmptyPadsUnarm), create_rec_(FlashStorage::gridEmptyPadsCreateRec),
	      loop_(runtimeFeatureSettings.get(RuntimeFeatureSettingType::EnableGridViewLoopPads)) {
		FlashStorage::defaultGridActiveMode = v.mode;
		FlashStorage::gridAllowGreenSelection = v.green_selection;
		FlashStorage::gridEmptyPadsUnarm = v.empty_pads_unarm;
		FlashStorage::gridEmptyPadsCreateRec = v.empty_pads_create_rec;
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::EnableGridViewLoopPads,
		                           v.loop_pads ? RuntimeFeatureStateToggle::On : RuntimeFeatureStateToggle::Off);
	}
	GridPrefs(const GridPrefs&) = delete;
	GridPrefs& operator=(const GridPrefs&) = delete;
	~GridPrefs() {
		FlashStorage::defaultGridActiveMode = mode_;
		FlashStorage::gridAllowGreenSelection = green_;
		FlashStorage::gridEmptyPadsUnarm = unarm_;
		FlashStorage::gridEmptyPadsCreateRec = create_rec_;
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::EnableGridViewLoopPads, loop_);
	}

private:
	GridDefaultActiveMode mode_;
	bool green_;
	bool unarm_;
	bool create_rec_;
	uint32_t loop_;
};

/// @brief A scene on a fresh song of @p kind, stopped or playing, played by gestures.
class Play {
public:
	explicit Play(ss::SongKind kind = ss::SongKind::EightClips, bool playing = false) : rig_(kind) {
		detail::g_rig = &rig_;
		detail::g_kind = kind;
		detail::g_playing = playing;
		side_.emplace(detail::enter_view, popups_);
		side_->enter();
		frame();
	}
	Play(const Play&) = delete;
	Play& operator=(const Play&) = delete;
	~Play() {
		side_.reset();
		detail::g_rig = nullptr;
		detail::g_kind = ss::SongKind::EightClips;
		detail::g_playing = false;
	}

	/// @name Gestures
	/// @{
	Play& hold(ButtonId b) { return step(diff::Step::press(b, true)); }
	Play& release(ButtonId b) { return step(diff::Step::press(b, false)); }
	Play& tap(ButtonId b) { return hold(b).release(b); }
	Play& down(uint8_t x, uint8_t y) { return step(diff::Step::pad(x, y, true)); }
	Play& up(uint8_t x, uint8_t y) { return step(diff::Step::pad(x, y, false)); }
	Play& pad(uint8_t x, uint8_t y) { return down(x, y).up(x, y); }
	/// @brief A pad pressed and still held @p ms later.
	Play& down_for(uint8_t x, uint8_t y, uint16_t ms) { return step(diff::Step::pad(x, y, true).then_wait(ms)); }
	/// @brief A pad pressed, held @p ms and let go.
	Play& long_pad(uint8_t x, uint8_t y, uint16_t ms) { return down_for(x, y, ms).up(x, y); }
	/// @brief A button pressed and still held @p ms later.
	Play& hold_for(ButtonId b, uint16_t ms) { return step(diff::Step::press(b, true).then_wait(ms)); }
	Play& turn(EncoderRole role, int8_t detents) { return step(diff::Step::turn(role, detents)); }
	/// @brief @p ms pass with no input: the shell ticks, and a due timer fires.
	Play& wait(uint16_t ms) {
		at_ += ms;
		frame();
		return *this;
	}
	/// @brief SESSION held while SELECT turns @p detents: the other layout.
	Play& layout(int8_t detents = 1) {
		return hold(ButtonId::Session).turn(EncoderRole::Select, detents).release(ButtonId::Session);
	}
	/// @brief The grid layout's column of clip @p index's track, and its row (the clip's section from the bottom, less
	///        the grid's scroll): the pad that is the clip's.
	[[nodiscard]] uint8_t grid_x(int32_t index) const {
		const auto tracks = deluge::gui::shell_host::session_facts().grid_tracks();
		const uint32_t id = clip(index)->output->id().value_or(0);
		for (size_t i = 0; i < tracks.size(); ++i) {
			if (tracks[i] == id) {
				return static_cast<uint8_t>(i - grid_scroll_x());
			}
		}
		return 255;
	}
	[[nodiscard]] uint8_t grid_y(int32_t index) const {
		return static_cast<uint8_t>(7 - section(index) + grid_scroll_y());
	}
	/// @brief The grid's tracks.
	[[nodiscard]] int32_t grid_tracks() const {
		return static_cast<int32_t>(deluge::gui::shell_host::session_facts().grid_tracks().size());
	}
	/// @brief The grid layout's Launch or Edit mode, chosen by its mode pad.
	Play& launch_mode() { return pad(17, 7); }
	Play& edit_mode() { return pad(17, 6); }
	/// @brief The song's Undo and Redo, as the buttons' log steps.
	bool undo() { return actionLogger.revert(BEFORE, false, false); }
	bool redo() { return actionLogger.revert(AFTER, false, false); }
	/// @}

	/// @name What the song holds
	/// @{
	[[nodiscard]] Clip* clip(int32_t index) const { return currentSong->live.clips.session_clips[index]; }
	[[nodiscard]] int32_t clips() const {
		return static_cast<int32_t>(std::ssize(currentSong->live.clips.session_clips));
	}
	[[nodiscard]] bool active(int32_t index) const { return clip(index)->activeIfNoSolo; }
	[[nodiscard]] bool armed(int32_t index) const { return clip(index)->armState != ArmState::OFF; }
	[[nodiscard]] bool soloing(int32_t index) const { return clip(index)->soloingInSessionMode; }
	[[nodiscard]] bool armed_to_record(int32_t index) const { return clip(index)->armedForRecording; }
	[[nodiscard]] int32_t section(int32_t index) const { return clip(index)->section(); }
	[[nodiscard]] char type(int32_t index) const { return ss::type_letter(*clip(index)); }
	/// @brief The session index of the song's current clip, or -1.
	[[nodiscard]] int32_t current_index() const {
		for (int32_t i = 0; i < clips(); ++i) {
			if (clip(i) == currentSong->getCurrentClip()) {
				return i;
			}
		}
		return -1;
	}
	[[nodiscard]] int32_t repeats(uint8_t section) const {
		return currentSong->project.arrangement.sections[section].num_repetitions;
	}
	[[nodiscard]] bool grid_layout() const {
		return currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid;
	}
	[[nodiscard]] int32_t rows_scroll() const { return currentSong->persistentView.songViewYScroll; }
	[[nodiscard]] int32_t grid_scroll_x() const { return currentSong->persistentView.songGridScrollX; }
	[[nodiscard]] int32_t grid_scroll_y() const { return currentSong->persistentView.songGridScrollY; }
	[[nodiscard]] int32_t undo_depth() const { return ss::undo_steps(); }
	/// @brief The song as the session edits it, and the launch log: equal strings are equal song states.
	[[nodiscard]] std::string digest() const { return ss::song_digest() + " | " + ss::launch_log(); }
	[[nodiscard]] bool queued() const { return ::session.launchEventAtSwungTickCount != 0; }
	[[nodiscard]] bool playing() const { return playbackHandler.playbackState != 0; }
	/// @}

	/// @name What the scene is in
	/// @{
	[[nodiscard]] deluge::ui::scenes::session::SessionScene& scene() const {
		return deluge::ui::scenes::session::session_scene();
	}
	[[nodiscard]] bool idle() const { return scene().idle(); }
	[[nodiscard]] bool holds_clip() const { return scene().held_clip().has_value(); }
	[[nodiscard]] bool learning() const { return scene().learning(); }
	/// @brief Whether a UI is open over the session (a context menu, the song's menu).
	[[nodiscard]] bool ui_over_session() const { return over_; }
	[[nodiscard]] std::string view() const { return ss::view_digest(); }
	/// @brief Whether a clip's view is opening or open: the session is not the root, or a transition animates.
	[[nodiscard]] bool entering_clip() const {
		const std::string v = view();
		return v.find("root=s") == std::string::npos || v.find("anim=-") == std::string::npos;
	}
	[[nodiscard]] deluge::ui::scenes::services::MidiLearn& learn() { return deluge::gui::ui::sharedMidiLearn(); }
	/// @brief What the popups the gestures raised since the last `clear_popups` said, one a line.
	[[nodiscard]] const std::string& popups() const { return popups_seen_; }
	void clear_popups() { popups_seen_.clear(); }
	/// @brief The current time on the scene's clock.
	[[nodiscard]] uint32_t now() const { return at_; }
	/// @}

	/// @brief Run the song menu's MIDI learn or macros entry, as the song menu's actions do.
	bool enter_menu_learn() { return scene().enter_midi_learn(); }

	ss::Rig& rig() { return rig_; }

private:
	Play& step(const diff::Step& s) {
		at_ += 1;
		side_->feed(s, at_);
		at_ += s.wait_ms;
		frame();
		return *this;
	}
	void frame() {
		const diff::Frame f = side_->frame(at_);
		popups_seen_ += f.popups;
		over_ = f.oled == ss::kUiOverView;
	}

	ss::Rig rig_;
	deluge::ui::scenes::spec::PopupCapture popups_;
	std::optional<ss::SceneSide> side_;
	uint32_t at_ = diff::kFirstFrameMs;
	std::string popups_seen_;
	bool over_ = false;
};

} // namespace deluge::ui::test::session_behaviour
