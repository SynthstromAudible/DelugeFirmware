#include "ui/scenes/bind/ports/root_views.h"
#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/ui/legacy_ui_modes.h"
#include "gui/ui/root_ui.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/song_browsers.h"
#include "gui/ui/song_menus.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_root.h"
#include "gui/views/audio_clip_root.h"
#include "gui/views/automation_root.h"
#include "gui/views/clip_transition_running.h"
#include "gui/views/instrument_clip_root.h"
#include "gui/views/performance_root.h"
#include "gui/views/session_root.h"
#include "hid/led/indicator_leds.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/output.h"
#include "model/session/output_swaps.h"
#include "model/song/song.h"
#include "ports/arrangement_rows.h"
#include "ports/engine_host.h"
#include "ports/guest_scenes.h"
#include "ports/host_ports.h"
#include "ports/knob_focus.h"
#include "ports/performance_root.h"
#include "ports/root_views.h"
#include "ports/view.h"
#include "project/clip_address.h"
#include "project/setting_group.h"
#include "project/topology/ids.h"
#include "ui/scenes/audio_clip/audio_clip_scene.h"
#include "ui/scenes/bind/ports/automation_facts.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/rename/rename_scene.h"
#include "ui/scenes/root_kinds.h"
#include "ui/scenes/session/session_scene.h"
#include "util/menu_entry.h"
#include "util/sound_menu_open.h"

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "processing/stem_export/stem_export.h"
#include "project/setting_group.h"
#include "ui/controls/knob_focus.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/root_views.h"
#include "ui/scenes/bind/target.h"
import std.compat;

import deluge.ui.gfx.color;

using deluge::ui::gfx::Color;

namespace deluge::ports {
namespace {

using deluge::ui::scenes::bind::AutomationEntry;
using deluge::ui::scenes::bind::kVelocityShortcut;

/// The other root views and the menu, each reached as the audio clip view's own arm reaches it.
static_assert(deluge::ui::scenes::bind::kOverviewColumns == kDisplayWidth
              && deluge::ui::scenes::bind::kOverviewRows == kDisplayHeight);

class HostRootViews final : public deluge::ui::scenes::bind::RootViews,
                            public deluge::ui::scenes::bind::AutomationLeaves {
public:
	void back_to_arranger() override { pending = Open::ARRANGER_BACK; }
	void to_audio_clip() override { pending = Open::AUDIO_CLIP; }
	void to_keyboard() override { pending = Open::KEYBOARD; }
	void to_session_or_arranger() override { pending = Open::SESSION_OR_ARRANGER; }
	void to_automation(AutomationEntry entry) override {
		pending = Open::AUTOMATION;
		pending_entry = entry;
	}
	void to_instrument_clip() override { pending = Open::INSTRUMENT_CLIP; }

	[[nodiscard]] bool menu_shortcut_pad(uint8_t x, uint8_t y, bool on) override {
		return deluge::gui::ui::menuShortcutPadAction(x, y, on) != ActionResult::NOT_DEALT_WITH;
	}

	void next_audio_output(int8_t direction) override {
		::Clip* clip = getCurrentClip();
		if (clip != nullptr && clip->type == ClipType::AUDIO) {
			deluge::model::output_swaps::navigate_audio_outputs(direction, *static_cast<AudioClip*>(clip),
			                                                    swap_context());
		}
	}

	void open_clip_menu() override { pending = Open::CLIP_MENU; }

	void to_clip_view(std::optional<deluge::project::ClipAddress> clip) override {
		pending = Open::CLIP_VIEW;
		pending_clip = clip;
	}
	void to_arranger() override { pending = Open::ARRANGER; }
	void to_arranger_holding(deluge::project::ClipAddress clip, uint8_t x, uint8_t y,
	                         const deluge::ui::scenes::bind::ArrangementPlacement& placed) override {
		pending = Open::ARRANGER_HOLDING;
		pending_clip = clip;
		held = Held{.x = x, .y = y, .placed = placed};
	}
	void to_performance() override { pending = Open::PERFORMANCE; }
	void open_song_menu() override { pending = Open::SONG_MENU; }
	void to_session() override { pending = Open::SESSION; }
	void to_session_holding(deluge::project::ClipAddress clip, uint8_t x, uint8_t y) override {
		pending = Open::SESSION_HOLDING;
		pending_clip = clip;
		held = Held{.x = x, .y = y};
	}
	void into_clip(deluge::project::ClipAddress clip, uint8_t x, uint8_t y, int32_t instance_start) override {
		pending = Open::INTO_CLIP;
		pending_clip = clip;
		held = Held{.x = x, .y = y};
		pending_instance_start = instance_start;
	}
	void open_track_name(deluge::project::TrackId track) override {
		pending = Open::TRACK_NAME;
		pending_track = track;
	}
	void open_stem_export_cancel() override { pending = Open::STEM_EXPORT_CANCEL; }

	void open_song_saver() override { pending = Open::SAVER; }
	void open_song_loader() override { pending = Open::LOADER; }
	void open_clear_song() override { pending = Open::CLEAR_SONG; }

	/// The view or UI a press asked for, which `dispatchRootViewOpens` opens after the tick.
	enum class Open : uint8_t {
		NONE,
		SESSION_OR_ARRANGER,
		AUTOMATION,
		INSTRUMENT_CLIP,
		CLIP_MENU,
		SAVER,
		LOADER,
		CLEAR_SONG,
		CLIP_VIEW,
		ARRANGER,
		ARRANGER_HOLDING,
		PERFORMANCE,
		SONG_MENU,
		SESSION,
		SESSION_HOLDING,
		INTO_CLIP,
		TRACK_NAME,
		STEM_EXPORT_CANCEL,
		ARRANGER_BACK,
		AUDIO_CLIP,
		KEYBOARD
	};
	Open pending = Open::NONE;
	/// How `AUTOMATION` opens the view.
	AutomationEntry pending_entry{};
	/// The clip `CLIP_VIEW` and `INTO_CLIP` enter (none: the current clip) and `ARRANGER_HOLDING` and
	/// `SESSION_HOLDING` hold.
	std::optional<deluge::project::ClipAddress> pending_clip{};
	/// Where `INTO_CLIP`'s instance starts.
	int32_t pending_instance_start = 0;
	/// The track whose name `TRACK_NAME` opens.
	std::optional<deluge::project::TrackId> pending_track{};
	/// The pad `ARRANGER_HOLDING`, `SESSION_HOLDING` and `INTO_CLIP` act from, and where `ARRANGER_HOLDING`'s instance
	/// was placed.
	struct Held {
		uint8_t x = 0;
		uint8_t y = 0;
		deluge::ui::scenes::bind::ArrangementPlacement placed{};
	};
	Held held{};

	void clip_shortcut_overview(deluge::ui::scenes::bind::OverviewPads& pads) override {
		Color colours[kDisplayHeight][kDisplayWidth]{};
		deluge::gui::ui::clipShortcutsOverviewColours(colours);
		for (size_t y = 0; y < pads.size(); ++y) {
			for (size_t x = 0; x < pads[y].size(); ++x) {
				const Color c = colours[y][x];
				pads[y][x] = {.r = c.r, .g = c.g, .b = c.b};
			}
		}
	}
};

HostRootViews& host_root_views() {
	// Constant-initialised, so it links as `.data` into SDRAM with the host's other port objects (`sdram_sections.x`).
	static constinit HostRootViews host;
	return host;
}

} // namespace

deluge::ui::scenes::bind::RootViews& root_views() {
	return host_root_views();
}

deluge::ui::scenes::bind::AutomationLeaves& automation_leaves() {
	return host_root_views();
}

void open_automation_from_clip() {
	automation_set_entry(AutomationEntry{});
}

void open_automation_note_velocity(uint8_t x, uint8_t y) {
	automation_set_entry({.mode = AutomationEntry::Mode::NOTE_VELOCITY,
	                      .velocity_shortcut = deluge::ui::scenes::bind::ShortcutPad{.x = x, .y = y}});
}

bool velocity_shortcut_at(int32_t x, int32_t y) {
	return x == kVelocityShortcut.x && y == kVelocityShortcut.y;
}

void open_instrument_clip() {
	instrumentClipOpenNow();
}

void automation_params_drum_changed() {
	automation_show_overview();
}

void sessionAsRoot() {
	(void)change_root(deluge::ui::scenes::root_kind::kSession);
}

void sessionToClipView(std::optional<deluge::project::ClipAddress> address) {
	if (!address) {
		sessionTransitionToViewForClip();
	}
	else if (::Clip* clip = currentSong->clipForId(address->clip_id); clip != nullptr) {
		sessionTransitionToViewForClip(clip);
	}
}

void updateCompressorLeds() {
	static int counter = 0;
	// A record count-in or a running stem export held the UI mode `main` reads here as busy.
	if (!deluge::ports::view::none_held() || deluge::gui::ui::engine_mode_active()) {
		return;
	}
	// The compressor view is the song's: the meter is the master compressor's.
	if (deluge::ports::knob_mode() == 4 && deluge::ports::knob_comp().editing) { // upper
		counter = (counter + 1) % 5;
		if (counter == 0) {
			indicator_leds::setMeterLevel(1,
			                              currentSong->live.master_channel.core().compressor().dsp().gain_reduction());
		}
	}
}

void sessionToArranger() {
	currentSong->persistentView.xZoomForReturnToSongView = currentSong->persistentView.xZoom[NAVIGATION_CLIP];
	currentSong->persistentView.xScrollForReturnToSongView = currentSong->persistentView.xScroll[NAVIGATION_CLIP];
	(void)change_root(deluge::ui::scenes::root_kind::kArranger);
}

void sessionToArrangerHolding(::Output& output, const deluge::ui::scenes::bind::ArrangementPlacement& placed, uint8_t x,
                              uint8_t y) {
	arrangerHoldFromSession(output, static_cast<deluge::project::InstanceId>(placed.instance_id), placed.length,
	                        placed.later_by, x, y);
	sessionToArranger();
}

void arranger_to_session() {
	currentSong->persistentView.xScroll[NAVIGATION_CLIP] = currentSong->persistentView.xScrollForReturnToSongView;
	currentSong->persistentView.xZoom[NAVIGATION_CLIP] = currentSong->persistentView.xZoomForReturnToSongView;
	(void)change_root(deluge::ui::scenes::root_kind::kSession);
}

void arranger_to_session_holding(deluge::project::ClipAddress address, uint8_t x, uint8_t y) {
	::Clip* const clip = currentSong->clipForId(address.clip_id);
	if (clip == nullptr) {
		return;
	}
	// The row the clip shows on, read before the session opens: the move scrolled the session to show it there.
	const int32_t index = currentSong->live.clips.session_clips.getIndexForClip(clip);
	const int32_t row = index - currentSong->persistentView.songViewYScroll;
	arranger_to_session();
	// The rows hold the clip under the pad still pressed, its release doing nothing; the grid holds none.
	deluge::gui::end_clip_transition_hold();
	if (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeRows && index >= 0) {
		deluge::ui::scenes::session::session_scene().take_held_clip(address, x, y, row);
	}
	deluge::ports::focus_knobs_on(clip);
}

void arranger_into_clip(deluge::project::ClipAddress address, uint8_t x, uint8_t y, int32_t instance_start) {
	(void)arrangerTransitionToClip(currentSong->clipForId(address.clip_id), x, y, instance_start);
}

void open_automation_from_arranger() {
	automation_set_entry({.from = AutomationEntry::From::ARRANGEMENT});
}

void open_performance_from_keyboard() {
	performanceViewOpenedByKeyboard();
	(void)change_root(deluge::ui::scenes::root_kind::kPerformance);
}

void open_track_name_scene(deluge::project::TrackId track) {
	namespace rename = deluge::ui::scenes::rename;
	// A CV track has no name to edit: the arranger's NAME shortcut passes it by.
	::Output* const output = output_for(track);
	if (output == nullptr || output->type == OutputType::CV) {
		return;
	}
	deluge::ui::scenes::menu::MenuContext ctx{};
	ctx.ports = host_ports();
	ctx.model = &currentSong->project;
	ctx.addresses.track = deluge::project::TrackAddress{.output_id = std::to_underlying(track)};
	rename::rename_scene().open(ctx);
	const deluge::ui::shell::SceneId scene{.kind = rename::kRenameSceneKind,
	                                       .arg = std::to_underlying(rename::TargetId::Output)};
	(void)open_guest_scene(scene);
}

void forgetRootViewOpens() {
	HostRootViews& host = host_root_views();
	host.pending = HostRootViews::Open::NONE;
	host.pending_clip.reset();
	host.pending_track.reset();
	host.pending_instance_start = 0;
	host.held = HostRootViews::Held{};
	host.pending_entry = AutomationEntry{};
}

namespace {
/// @brief Leaves a clip screen for the arranger when the clip belongs there and the arranger takes it, otherwise for
/// the
///        session.
void transitionToArrangerOrSession() {
	if (currentSong->persistentView.lastClipInstanceEnteredStartPos != -1
	    || getCurrentClip()->isArrangementOnlyClip()) {
		if (arrangerTransitionToArrangementEditor()) {
			return;
		}
	}
	sessionTransitionToSessionView();
}
} // namespace

void dispatchRootViewOpens() {
	HostRootViews& host = host_root_views();
	const HostRootViews::Open open = std::exchange(host.pending, HostRootViews::Open::NONE);
	switch (open) {
	case HostRootViews::Open::SESSION_OR_ARRANGER:
		// `AudioClipView::buttonAction`'s SESSION short-press arm: its timer goes before the transition starts.
		deluge::gui::ui::ShellRuntime::cancelWake();
		if (::RootUI* root = getRootUI(); root != nullptr) {
			if (root->toClipMinder() != nullptr) {
				transitionToArrangerOrSession();
			}
		}
		break;
	case HostRootViews::Open::AUTOMATION:
		automation_set_entry(host.pending_entry);
		break;
	case HostRootViews::Open::INSTRUMENT_CLIP:
		instrumentClipOpenNow();
		break;
	case HostRootViews::Open::CLIP_MENU:
		// Site 5 of `gui/ui/menu_entry.cpp`'s table: an audio clip under a clip-minder root. The view drops its marker
		// once the menu is open, as `AudioClipView::buttonAction`'s SELECT arm does on `openMenu`'s success.
		if (deluge::gui::ui::openMenu(getCurrentClip(), /*sourceIndex=*/0, /*performanceView=*/false,
		                              /*sessionOrArrangerRoot=*/false, /*sessionViewRoot=*/false,
		                              /*kitGlobalFx=*/false)) {
			deluge::ui::scenes::audio_clip::audio_clip_scene().clip_menu_opened();
		}
		break;
	case HostRootViews::Open::SAVER:
		(void)deluge::gui::ui::openSongBrowser(deluge::gui::ui::SongBrowser::Save);
		break;
	case HostRootViews::Open::LOADER:
		(void)deluge::gui::ui::openSongBrowser(deluge::gui::ui::SongBrowser::Load);
		break;
	case HostRootViews::Open::CLEAR_SONG:
		(void)deluge::gui::ui::openSongMenu(deluge::gui::ui::SongMenu::ClearSong);
		break;
	case HostRootViews::Open::CLIP_VIEW:
		sessionToClipView(host.pending_clip);
		break;
	case HostRootViews::Open::ARRANGER:
		sessionToArranger();
		break;
	case HostRootViews::Open::ARRANGER_HOLDING:
		if (::Clip* clip = host.pending_clip ? currentSong->clipForId(host.pending_clip->clip_id) : nullptr;
		    clip != nullptr) {
			sessionToArrangerHolding(*clip->output, host.held.placed, host.held.x, host.held.y);
		}
		break;
	case HostRootViews::Open::SONG_MENU:
		// Site 2 of `gui/ui/menu_entry.cpp`'s table, as the session's SELECT arm opens it; under the arranger its
		// site 3, the same root with the session view not the root.
		(void)deluge::gui::ui::openMenu(
		    /*clip=*/nullptr, /*sourceIndex=*/0, /*performanceView=*/false,
		    /*sessionOrArrangerRoot=*/true,
		    /*sessionViewRoot=*/!deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kArranger),
		    /*kitGlobalFx=*/false);
		break;
	case HostRootViews::Open::PERFORMANCE:
		open_performance_from_keyboard();
		break;
	case HostRootViews::Open::SESSION:
		arranger_to_session();
		break;
	case HostRootViews::Open::SESSION_HOLDING:
		if (host.pending_clip) {
			arranger_to_session_holding(*host.pending_clip, host.held.x, host.held.y);
		}
		break;
	case HostRootViews::Open::INTO_CLIP:
		if (host.pending_clip) {
			arranger_into_clip(*host.pending_clip, host.held.x, host.held.y, host.pending_instance_start);
		}
		break;
	case HostRootViews::Open::TRACK_NAME:
		if (host.pending_track) {
			open_track_name_scene(*host.pending_track);
		}
		break;
	case HostRootViews::Open::STEM_EXPORT_CANCEL:
		(void)deluge::gui::ui::openSongMenu(deluge::gui::ui::SongMenu::CancelStemExport);
		break;
	case HostRootViews::Open::ARRANGER_BACK:
		(void)change_root(deluge::ui::scenes::root_kind::kArranger);
		break;
	case HostRootViews::Open::AUDIO_CLIP:
		(void)change_root(deluge::ui::scenes::root_kind::kAudioClip);
		break;
	case HostRootViews::Open::KEYBOARD:
		(void)change_root(deluge::ui::scenes::root_kind::kKeyboard);
		break;
	case HostRootViews::Open::NONE:
		break;
	}
	// The performance view's own transitions, asked for through its own port.
	dispatchPerformanceRootOpens();
}

} // namespace deluge::ports
