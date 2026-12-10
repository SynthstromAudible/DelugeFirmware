#include "gui/context_menu/audio_input_selector.h"
#include "gui/ui/root_ui.h"
#include "gui/ui/shell_automation_glue.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/song_browsers.h"
#include "gui/ui/song_menus.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/arranger_root.h"
#include "gui/views/arranger_view.h"
#include "gui/views/audio_clip_root.h"
#include "gui/views/automation_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/keyboard_root.h"
#include "gui/views/performance_root.h"
#include "gui/views/session_root.h"
#include "gui/views/view.h"
#include "hid/led/indicator_leds.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip.h"
#include "model/clip/clip_minder.h"
#include "model/clip/instrument_clip.h"
#include "model/output.h"
#include "model/song/song.h"
#include "processing/audio_output.h"
#include "ui/scenes/audio_clip/audio_clip_scene.h"
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/rename/rename_scene.h"
#include "ui/scenes/session/session_scene.h"
#include "util/menu_entry.h"
#include "util/sound_menu_open.h"

#include <utility>

namespace deluge::gui::shell_host {
namespace {

using deluge::ui::scenes::bind::AutomationEntry;

/// The pad that, with an audition held, opens the automation view's note editor on velocity.
constexpr deluge::ui::scenes::bind::ShortcutPad kVelocityShortcut{.x = 15, .y = 1};

/// The table an @p address's ENGINE id is in, for the current clip's owner: a song's, an audio clip's, a kit's
/// affect-entire or an audio track's params are the host chain's; a sound's (a synth, a kit row) the instrument's.
deluge::project::OwnerPlugin owner_plugin_of(const deluge::project::ParamAddress& address) {
	using Kind = deluge::project::OwnerId::Kind;
	switch (address.owner.kind) {
	case Kind::SONG:
	case Kind::CLIP:
		return deluge::project::OwnerPlugin::GLOBAL_EFFECTABLE;
	case Kind::INSTRUMENT:
		if (const ::Clip* clip = getCurrentClip();
		    clip != nullptr && clip->output != nullptr
		    && (clip->output->type == OutputType::KIT || clip->output->type == OutputType::AUDIO)) {
			return deluge::project::OwnerPlugin::GLOBAL_EFFECTABLE;
		}
		return deluge::project::OwnerPlugin::INSTRUMENT;
	case Kind::DRUM:
	case Kind::NOTE_ROW:
		break;
	}
	return deluge::project::OwnerPlugin::INSTRUMENT;
}

/// Open the automation view as @p entry says, now: the writes each entry makes, then the root switch.
void open_automation(const AutomationEntry& entry) {
	const bool on_arrangement = entry.from == AutomationEntry::From::ARRANGEMENT;
	automation_context_from(entry.from);
	switch (entry.mode) {
	case AutomationEntry::Mode::RESUME:
		break;
	case AutomationEntry::Mode::OVERVIEW:
		automationView.initParameterSelection(false);
		break;
	case AutomationEntry::Mode::PARAM:
		if (entry.param) {
			deluge::gui::ui::select_automation_param(
			    {.plugin = owner_plugin_of(*entry.param), .target = entry.param->target()}, !on_arrangement);
		}
		break;
	case AutomationEntry::Mode::NOTE_VELOCITY: {
		::Clip* clip = getCurrentClip();
		// A kit under affect-entire opens on its fold.
		if (on_arrangement || clip == nullptr) {
			return;
		}
		if (automationView.inAutomationEditor()) {
			automationView.initParameterSelection(false);
		}
		automationView.automationParamType = AutomationParamType::NOTE_VELOCITY;
		if (entry.velocity_shortcut) {
			clip->lastSelectedParamShortcutX = entry.velocity_shortcut->x;
			clip->lastSelectedParamShortcutY = entry.velocity_shortcut->y;
		}
		break;
	}
	}
	// The scene opens on the entry itself when it is the root the switch opens.
	deluge::ui::scenes::automation::automation_scene().request(entry);
	changeRootUI(&automationView);
	if (entry.mode == AutomationEntry::Mode::NOTE_VELOCITY) {
		// The AFFECT ENTIRE LED shows the note editor's fold, as `main` lights it on the entry.
		view.setModLedStates();
	}
}

/// Open the instrument clip view on the current clip, now, its colours worked out again.
void open_instrument_clip_now() {
	instrumentClipView.recalculateColours();
	changeRootUI(&instrumentClipView);
}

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
			view.navigateThroughAudioOutputsForAudioClip(direction, static_cast<AudioClip*>(clip));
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
	void open_audio_input(deluge::project::TrackId track) override {
		pending = Open::AUDIO_INPUT;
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
		AUDIO_INPUT,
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
	/// The track whose name `TRACK_NAME` opens, or whose input `AUDIO_INPUT` offers.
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
		RGB colours[kDisplayHeight][kDisplayWidth]{};
		deluge::gui::ui::clipShortcutsOverviewColours(colours);
		for (size_t y = 0; y < pads.size(); ++y) {
			for (size_t x = 0; x < pads[y].size(); ++x) {
				const RGB c = colours[y][x];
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

void automation_context_from(AutomationEntry::From from) {
	automationView.onArrangerView = from == AutomationEntry::From::ARRANGEMENT;
	deluge::ui::scenes::automation::automation_scene().resume_from(from);
}

void open_automation_from_clip() {
	open_automation(AutomationEntry{});
}

void open_automation_note_velocity(uint8_t x, uint8_t y) {
	open_automation({.mode = AutomationEntry::Mode::NOTE_VELOCITY,
	                 .velocity_shortcut = deluge::ui::scenes::bind::ShortcutPad{.x = x, .y = y}});
}

bool velocity_shortcut_at(int32_t x, int32_t y) {
	return x == kVelocityShortcut.x && y == kVelocityShortcut.y;
}

void open_instrument_clip() {
	open_instrument_clip_now();
}

void automation_params_drum_changed() {
	automationView.initParameterSelection();
}

void sessionAsRoot() {
	changeRootUI(&sessionView);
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
	if (currentUIMode != UI_MODE_NONE) {
		return;
	}
	// The compressor view is the song's: the meter is the master compressor's.
	if (view.knobMode() == 4 && view.knobComp().editing) { // upper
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
	changeRootUI(&arrangerView);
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
	changeRootUI(&sessionView);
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
	currentUIMode = UI_MODE_NONE;
	if (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeRows && index >= 0) {
		deluge::ui::scenes::session::session_scene().take_held_clip(address, x, y, row);
	}
	view.setActiveModControllableTimelineCounter(clip);
}

void arranger_into_clip(deluge::project::ClipAddress address, uint8_t x, uint8_t y, int32_t instance_start) {
	(void)arrangerTransitionToClip(currentSong->clipForId(address.clip_id), x, y, instance_start);
}

void open_automation_from_arranger() {
	open_automation({.from = AutomationEntry::From::ARRANGEMENT});
}

void open_performance_from_keyboard() {
	performanceViewOpenedByKeyboard();
	changeRootUI(&performanceView);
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

void dispatchRootViewOpens() {
	HostRootViews& host = host_root_views();
	const HostRootViews::Open open = std::exchange(host.pending, HostRootViews::Open::NONE);
	switch (open) {
	case HostRootViews::Open::SESSION_OR_ARRANGER:
		// `AudioClipView::buttonAction`'s SESSION short-press arm: its timer goes before the transition starts.
		uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);
		if (::RootUI* root = getRootUI(); root != nullptr) {
			if (ClipMinder* minder = root->toClipMinder(); minder != nullptr) {
				minder->transitionToArrangerOrSession();
			}
		}
		break;
	case HostRootViews::Open::AUTOMATION:
		open_automation(host.pending_entry);
		break;
	case HostRootViews::Open::INSTRUMENT_CLIP:
		open_instrument_clip_now();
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
		(void)deluge::gui::ui::openMenu(/*clip=*/nullptr, /*sourceIndex=*/0, /*performanceView=*/false,
		                                /*sessionOrArrangerRoot=*/true,
		                                /*sessionViewRoot=*/!arrangerIs(getRootUI()),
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
	case HostRootViews::Open::AUDIO_INPUT:
		if (::Output* const output = host.pending_track ? output_for(*host.pending_track) : nullptr;
		    output != nullptr && output->type == OutputType::AUDIO) {
			deluge::gui::context_menu::audioInputSelector.audioOutput = static_cast<AudioOutput*>(output);
			deluge::gui::context_menu::audioInputSelector.setupAndCheckAvailability();
			openUI(&deluge::gui::context_menu::audioInputSelector);
		}
		break;
	case HostRootViews::Open::STEM_EXPORT_CANCEL:
		(void)deluge::gui::ui::openSongMenu(deluge::gui::ui::SongMenu::CancelStemExport);
		break;
	case HostRootViews::Open::ARRANGER_BACK:
		changeRootUI(&arrangerView);
		break;
	case HostRootViews::Open::AUDIO_CLIP:
		changeRootUI(&audioClipView);
		break;
	case HostRootViews::Open::KEYBOARD:
		changeRootUI(&keyboardScreen);
		break;
	case HostRootViews::Open::NONE:
		break;
	}
	// The performance view's own transitions, asked for through its own port.
	dispatchPerformanceRootOpens();
}

} // namespace deluge::gui::shell_host
