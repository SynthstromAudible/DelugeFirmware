#pragma once
/// @file
/// @brief The automation view's differential rig: a song for each of the view's contexts, the live side that drives
///        the automation view (the scene's root view) through legacy's hooks, and the digests it and the frozen frames
///        are compared on.
///
/// The rig stands on the note-editing rig (`note_edit_rig.h`): its songs (an instrument clip with notes on three rows,
/// an audio clip after it in the session), its live side (the device's hooks, held buttons, due timers, the root's
/// render hooks) and its undo and UI readers. This header adds the contexts the automation view has beyond that rig's
/// (a CV clip, the audio clip, the arrangement), entered as the device enters them, and the automation digests.
///
/// The digests read the song, the undo log and the view's public state, never a frame. `lane_digest` holds every
/// automated lane (its owner, collection and key, and each node's position, value and interpolation), the selected
/// param of every clip and of the song, the editor's param type, the undo depth and the last step's type.
/// `ui_digest` holds the mode, the context, the press count and held auditions in the note-edit session, the UI
/// mode's bits, the root and current UI, the interpolation and pad-selection toggles, and the lit LEDs.

#include "base/notify/dirty_set.h"
#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/knob_focus.h"
#include "gui/ui/shell_runtime.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "processing/engines/audio_engine.h"
#include "project/owner_plugin.h"
#include "project/param_address.h"
#include "project/topology/ids.h"
#include "support/differential/differential.h"
#include "support/note_edit_rig.h"
#include "support/popup_capture.h"
#include "support/session_rig.h"
#include "ui/gfx/grid/rgb.h"
#include "ui/scenes/bind/ports/automation_facts.h"
#include "ui/scenes/bind/ports/automation_types.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/menu/node.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/widgets/core/input.h"
#include "unit/ui/widgets/support/frames.h"

#include "board_config.h"
#include "gui/ui/shell_guest_note_session.h"
#include "gui/ui/shell_guest_services.h"
#include "gui/ui/shell_host/clip_facts.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/note_clipboard.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/shell_host_ui.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_root.h"
#include "gui/views/automation_root.h"
#include "hid/led/indicator_leds.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/kit.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "modulation/params/param_collection.h"
#include "modulation/params/param_collection_summary.h"
#include "modulation/params/param_manager.h"
#include "processing/players/playing_value.h"
#include "project/baselines.h"
#include "project/param_automation.h"
#include "project/param_node.h"
#include "project/song.h"
#include "ui/scenes/arranger/arranger_scene.h"
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/bind/ports/clip_facts.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/registry.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/shell/shell.h"
#include "ui/widgets/core/led_frame.h"

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "plugin/types/param.h"
#include "project/owner_plugin.h"
#include "project/param_address.h"
#include "ui/gfx/grid/rgb.h"
#include "ui/scenes/bind/ports/automation_facts.h"
#include "ui/scenes/bind/ports/automation_types.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/menu/context.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace indicator_leds {
// The gold knobs' indicator levels as legacy's LEDs last set them (`indicator_leds.cpp`), which no header names.
extern uint8_t knobIndicatorLevels[];
extern bool knobIndicatorBipolar[];
} // namespace indicator_leds

namespace deluge::ui::test::automation {

namespace diff = deluge::ui::test::differential;
namespace ne = deluge::ui::test::note_edit;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

/// @brief The context a case plays in. The clip contexts are the instrument clip's kinds (`KIT` with a drum
///        selected, `KIT_AFFECT_ENTIRE` with the clip's affect-entire on, `KIT_NO_ROW` with neither), `AUDIO` the
///        session's audio clip, and `ARRANGEMENT` the song's params, entered from the arranger with the instrument
///        clip arranged at its start.
enum class SongKind : uint8_t { SYNTH, KIT, KIT_AFFECT_ENTIRE, MIDI, CV, AUDIO, ARRANGEMENT, KIT_NO_ROW };

/// @brief The note-editing rig's song a context plays on: its own kind for the instrument clip contexts, the synth
///        song (whose session holds the audio clip) for the audio clip and the arrangement.
[[nodiscard]] constexpr ne::SongKind song_of(SongKind kind) {
	switch (kind) {
	case SongKind::KIT:
	case SongKind::KIT_NO_ROW:
		return ne::SongKind::KIT;
	case SongKind::KIT_AFFECT_ENTIRE:
		return ne::SongKind::KIT_AFFECT_ENTIRE;
	case SongKind::MIDI:
		return ne::SongKind::MIDI;
	case SongKind::CV:
		return ne::SongKind::CV;
	case SongKind::SYNTH:
	case SongKind::AUDIO:
	case SongKind::ARRANGEMENT:
		return ne::SongKind::SYNTH;
	}
	return ne::SongKind::SYNTH;
}

/// @brief The session's audio clip the current clip, opening in the automation view, the knobs on it: what a CLIP
///        press over the audio clip in the session leaves before the view opens.
inline void make_audio_clip_current() {
	for (Clip* clip : currentSong->live.clips.session_clips) {
		if (clip->type == ClipType::AUDIO) {
			clip->onAutomationClipView = true;
			currentSong->setCurrentClip(clip);
			deluge::gui::shell_host::focus_knobs_on(clip, false);
			return;
		}
	}
}

/// @brief The kit's selected drum cleared, its clip's affect-entire off: a kit with no row to show lanes of.
inline void clear_kit_row() {
	Clip* const clip = currentSong->getCurrentClip();
	static_cast<InstrumentClip*>(clip)->affectEntire = false;
	static_cast<Kit*>(clip->output)->select_drum(nullptr);
}

/// @brief A song of the case's context, current, the transport stopped and the undo log empty: the note-editing
///        rig's song, set up for the context. `reseed` puts a fresh one in place, so every case starts from the same
///        model.
struct Rig {
	ne::Rig base;
	SongKind kind;
	/// Whether the case's run plays from its start.
	bool playing = false;
	/// Run on each fresh song of a clip context with nothing of its own to set up, when a case sets it.
	void (*prepare)() = nullptr;

	/// @brief The note-editing rig's first song, of @p k's kind, set up for the context: the base builds the song once,
	///        and this sets it up as `reseed` sets up each later one.
	explicit Rig(SongKind k) : base(song_of(k)), kind(k) {
		configure();
		set_up();
	}

	/// @brief A fresh song of @p k in place of the last, set up as the context opens on it, in the order the live
	///        side's entry sets it up: the song, the clip opening in the view, the arrangement, the audio clip made
	///        current.
	void reseed(SongKind k) {
		kind = k;
		configure();
		base.reseed();
		set_up();
	}

	/// @brief The song in place set up for the context: the clip opening in the view, the clip arranged for the
	///        arrangement, the audio clip made current.
	void set_up() {
		base.f.clip->onAutomationClipView = true;
		if (base.start == ne::Start::ARRANGER) {
			base.arrange_clip(*base.f.clip);
		}
		if (base.prepare != nullptr) {
			base.prepare();
		}
	}

	/// @brief Start the song on the internal clock, as PLAY does, with no count-in.
	static void play() { ne::Rig::play(); }

	/// @brief The note-editing rig's settings for the context: its song, where the case starts (the automation view,
	///        or the arranger the arrangement's CLIP leaves from), and the audio clip made current.
	void configure() {
		base.kind = song_of(kind);
		base.start = kind == SongKind::ARRANGEMENT ? ne::Start::ARRANGER : ne::Start::AUTOMATION;
		base.opens_in = ne::ClipOpensIn::AUTOMATION;
		base.prepare = kind == SongKind::AUDIO        ? make_audio_clip_current
		               : kind == SongKind::KIT_NO_ROW ? clear_kit_row
		                                              : prepare;
		base.playing = playing;
		base.record_store = false;
	}
};

/// @brief The current clip's navigation as the scene reads it for its lanes and its velocity columns.
[[nodiscard]] inline deluge::ui::scenes::bind::LaneWindow clip_window() {
	const std::optional<deluge::ui::scenes::bind::ClipNavigation> nav =
	    deluge::gui::shell_host::clip_facts().clip_navigation();
	if (!nav) {
		return {};
	}
	return {.x_scroll = nav->x_scroll,
	        .x_zoom = nav->x_zoom,
	        .triplets_on = nav->triplets_on,
	        .triplets_level = nav->triplets_level};
}

/// @brief The nodes of the lane @p address names, each with its value outright (its owner's baseline, the lane's clip
///        offset and its own offset), ascending by position; none where the song holds no such lane.
inline std::vector<deluge::project::ParamNode> nodes_of(const deluge::project::ParamAddress& address) {
	std::vector<deluge::project::ParamNode> out;
	if (const deluge::project::DocAutoParam* lane = currentSong->project.resolveParam(address)) {
		const int32_t baseline = deluge::project::baseline_for(currentSong->project, address);
		for (const deluge::project::RelativeParamNode& node : lane->nodes()) {
			out.push_back({.pos = node.pos,
			               .value = deluge::project::node_value(baseline, *lane, node),
			               .interpolated = node.interpolated()});
		}
	}
	return out;
}

namespace detail {

/// @brief Whether `append_lanes` writes each lane's playing value too (`live=`, `-` where no player plays it): the
///        cases whose value after the edits is played as well as stored.
inline bool g_live_values = false;

/// @brief Whether `lane_digest` writes the gold knobs' indicator levels too (`knobs=<level><b if bipolar>,...`, a
///        blinking one marked `*`): the cases whose gold turns the editor claims under a menu.
inline bool g_knob_levels = false;

/// @brief Every automated lane of @p params, each `[owner p<collection> k<key> n=<nodes>: pos/value~ ...]`, a node
///        ramped to from the one before marked `~`.
inline void append_lanes(std::string& out, std::string_view owner, ParamManager& params) {
	for (int32_t i = 0; i < PARAM_COLLECTIONS_STORAGE_NUM; ++i) {
		ParamCollection* const collection = params.summaries[i].paramCollection;
		if (collection == nullptr) {
			continue;
		}
		collection->forEachLane([&](int32_t key, const deluge::project::DocAutoParam& lane) {
			if (lane.nodes().empty()) {
				return;
			}
			out += std::format(" [{} p{} k{} n={}:", owner, i, key, lane.nodes().size());
			const int32_t baseline = collection->baselineOf(key);
			for (const deluge::project::RelativeParamNode& node : lane.nodes()) {
				out += std::format(" {}/{}{}", node.pos, deluge::project::node_value(baseline, lane, node),
				                   node.interpolated() ? "~" : "");
			}
			if (g_live_values) {
				const std::optional<int32_t> live = deluge::players::playingValue(*collection, key);
				out += live ? std::format(" live={}", *live) : std::string{" live=-"};
			}
			out += ']';
		});
	}
}

/// @brief A selected param as `<plugin>:<space>:<id>@x,y` (its shortcut pad), or `-` for none.
inline std::string selection_text(const std::optional<deluge::project::PluginParam>& param, int32_t x, int32_t y) {
	if (!param) {
		return "-";
	}
	return std::format("{}:{}:{}@{},{}", std::to_underlying(param->plugin), std::to_underlying(param->target.space),
	                   param->target.id.value, x, y);
}

/// @brief How many steps the redo log holds.
[[nodiscard]] inline int32_t redo_steps() {
	int32_t n = 0;
	for (const Action* a = actionLogger.firstAction[AFTER]; a != nullptr; a = a->nextAction) {
		n++;
	}
	return n;
}

} // namespace detail

/// @brief The lanes as the automation view edits them: every automated lane of the song, of each session clip and of
///        each of an instrument clip's rows (`song`, `c<i>`, `c<i>r<j>`), the selected param of the song and of each
///        session clip, the editor's param type @p type (`P` a sound's params, `V` note velocity), then the undo and
///        redo depths and the type of the last undo step (`-` for none).
[[nodiscard]] inline std::string lane_digest(char type) {
	std::string out = "lanes:";
	detail::append_lanes(out, "song", currentSong->paramManager);
	const auto& clips = currentSong->live.clips.session_clips;
	for (int32_t i = 0; i < std::ssize(clips); ++i) {
		Clip* const clip = clips[i];
		detail::append_lanes(out, std::format("c{}", i), clip->paramManager);
		if (clip->type == ClipType::INSTRUMENT) {
			auto& rows = static_cast<InstrumentClip*>(clip)->noteRows;
			for (int32_t r = 0; r < std::ssize(rows); ++r) {
				detail::append_lanes(out, std::format("c{}r{}", i, r), rows[r].paramManager);
			}
		}
	}
	out += std::format(" | sel song={}",
	                   detail::selection_text(currentSong->selectedParam, currentSong->lastSelectedParamShortcutX,
	                                          currentSong->lastSelectedParamShortcutY));
	for (int32_t i = 0; i < std::ssize(clips); ++i) {
		const Clip* const clip = clips[i];
		out += std::format(" c{}={}", i,
		                   detail::selection_text(clip->selectedParam, clip->lastSelectedParamShortcutX,
		                                          clip->lastSelectedParamShortcutY));
	}
	const Action* const last = actionLogger.firstAction[BEFORE];
	out += std::format(" | type={} undo={} redo={} last={}", type, ne::undo_steps(), detail::redo_steps(),
	                   last != nullptr ? std::format("{}", static_cast<int32_t>(last->type)) : std::string{"-"});
	if (detail::g_knob_levels) {
		out += " knobs=";
		for (int32_t k = 0; k < NUM_LEVEL_INDICATORS; ++k) {
			out += std::format("{}{}{}{}", k != 0 ? "," : "", indicator_leds::knobIndicatorLevels[k],
			                   indicator_leds::knobIndicatorBipolar[k] ? "b" : "",
			                   indicator_leds::isKnobIndicatorBlinking(k) ? "*" : "");
		}
	}
	return out;
}

/// @brief The context the view shows: `arr` the arrangement (@p arrangement), `audio` an audio clip, else the
///        instrument clip's kind (`synth`, `kit`, `kit_entire`, `midi`, `cv`).
[[nodiscard]] inline std::string_view context_text(bool arrangement) {
	if (arrangement) {
		return "arr";
	}
	const Clip* const clip = currentSong->getCurrentClip();
	if (clip == nullptr) {
		return "-";
	}
	if (clip->type == ClipType::AUDIO) {
		return "audio";
	}
	switch (clip->output->type) {
	case OutputType::SYNTH:
		return "synth";
	case OutputType::KIT:
		return static_cast<const InstrumentClip*>(clip)->affectEntire ? "kit_entire" : "kit";
	case OutputType::MIDI_OUT:
		return "midi";
	case OutputType::CV:
		return "cv";
	default:
		return "?";
	}
}

/// @brief The view's state around the lanes, as either side holds it.
struct ViewState {
	char mode = '-';    ///< `o` overview, `p` param editor, `n` note editor, `-` another root
	bool arrangement{}; ///< the arrangement context
	char root = '-';    ///< the root UI (`note_edit::ui_letter`)
	char current = '-'; ///< the current UI
	bool interpolation{};
	bool pad_selection{};
	bool menu_view{};
	std::string leds; ///< the lit LEDs of the buttons the scene owns (`owned_leds`)
};

/// @brief The buttons whose LEDs the scene declares: the type buttons, BACK and AFFECT ENTIRE.
inline constexpr std::array kOwnedLeds{ButtonId::Synth, ButtonId::Kit,  ButtonId::Midi,
                                       ButtonId::Cv,    ButtonId::Back, ButtonId::AffectEntire};

/// @brief The owned LEDs @p lit says are on, each `b<ButtonId>`, a blinking one marked `*`.
template <typename Lit>
[[nodiscard]] std::string owned_leds(Lit lit) {
	std::string out;
	for (const ButtonId b : kOwnedLeds) {
		if (const char state = lit(b); state != 0) {
			out += std::format("b{}{} ", static_cast<int>(b), state == '*' ? "*" : "");
		}
	}
	return out;
}

/// @brief The view's state around the lanes: the mode, the context, the note-edit session's press count and held
///        audition rows (a bit each, row 0 lowest), the root and current UI, the interpolation and pad-selection
///        toggles and whether the view sits under the menu, then the owned LEDs (`ViewState::leds`), which the scene
///        declares and the services leave alone.
[[nodiscard]] inline std::string ui_digest(const ViewState& v) {
	const auto& session = deluge::gui::ui::shared_note_edit_session();
	std::string out = std::format("mode={} ctx={} presses={} held={:02x}", v.mode, context_text(v.arrangement),
	                              session.count(), static_cast<uint32_t>(session.auditioned_rows().to_ulong()));
	out += std::format(" root={} ui={} interp={} padsel={} menu={}", v.root, v.current, v.interpolation ? 1 : 0,
	                   v.pad_selection ? 1 : 0, v.menu_view ? 1 : 0);
	out += " leds=" + v.leds;
	return out;
}

/// @brief Which root the menu opened at and how deep it stands, when the menu is the UI over the view (a banner over it
///        takes no input, and leaves it so): the root's index
///        in `MenuScene::roots()` (`MenuContext::Root`), or `?` for a node outside them; empty with no menu on top. The
///        root the context chose counts as its slot, so a CV output's CV-titled MIDI/CV root (`MenuScene::root_for`)
///        is that root's index.
[[nodiscard]] inline std::string menu_root_text() {
	using deluge::ui::scenes::menu::MenuScene;
	auto& menu = deluge::ui::scenes::menu_scene();
	if (&deluge::gui::ui::shellRuntime().shell().stack().input_top() != &menu) {
		return {};
	}
	const deluge::ui::scenes::menu::Node* const root = menu.state().path[0];
	const std::span<const deluge::ui::scenes::menu::Node* const> roots = MenuScene::roots();
	const auto at = std::ranges::find(roots, root);
	std::string index = at == roots.end() ? std::string{"?"} : std::to_string(std::distance(roots.begin(), at));
	if (at == roots.end() && root != nullptr && root == MenuScene::root_for(menu.menu_context())) {
		index = std::to_string(static_cast<size_t>(menu.menu_context().root));
	}
	return std::format(" menu_root={} depth={}", index, static_cast<int>(menu.state().depth));
}

/// @brief RECORD's press time, as the button matrix stamps it for the step @p s fed at the clock now: the arranger's
///        500 ms under another root count from it.
inline void stamp_record_press(const diff::Step& s) {
	if (s.kind == diff::Step::Kind::Button && s.button == ButtonId::Record && s.down) {
		Buttons::timeRecordButtonPressed = AudioEngine::audioSampleTimer;
	}
}

/// @brief The arranger's scene as each case starts: no hold, no record-arming view and RECORD up. The view runs its
///        frame in the arrangement context, so nothing of one case reaches the next.
inline void reset_arranger_scene() {
	deluge::ui::scenes::arranger::arranger_scene().reset();
	Buttons::timeRecordButtonPressed = AudioEngine::audioSampleTimer;
}

/// @brief The automation view, the scene's root view (`automationView`), driven through the device's hooks as its
///        input reaches it: each frame's model the automation digests, read from the scene through the root's free
///        functions, its LEDs off the shared shell (a blink the shell's own or legacy's blinker).
///
/// One popup capture is in force at a time, the last made: `share_popups` points this side's frames at a capture
/// made after it.
class ShimSide final : public diff::Side {
public:
	/// @param rig The context's song.
	explicit ShimSide(Rig& rig) : rig_(rig), live_(rig.base) {}
	~ShimSide() override { scene().reset(); }
	ShimSide(const ShimSide&) = delete;
	ShimSide& operator=(const ShimSide&) = delete;

	/// @brief The popups this side records.
	[[nodiscard]] deluge::ui::scenes::spec::PopupCapture& popups() {
		return shared_popups_ != nullptr ? *shared_popups_ : live_.popups();
	}
	/// @brief Read the popups from @p popups, the capture in force.
	void share_popups(deluge::ui::scenes::spec::PopupCapture& popups) { shared_popups_ = &popups; }

	/// @brief The automation scene the root view hosts.
	static deluge::ui::scenes::automation::AutomationScene& scene() {
		return deluge::ui::scenes::automation::automation_scene();
	}

	/// @brief The velocity this side's pad presses strike at from here on (64 unless set).
	void strike_at(uint8_t velocity) { live_.strike_at(velocity); }
	/// @brief Draw the OLED of a scene the shared shell holds over the view as the shell shows it, and the view's own
	///        main pads beneath it, rather than "a UI over the view": for a spec comparing that scene against legacy's
	///        frames of the UI it stands for, which hold the view's pads under it.
	void show_screens_over() { screens_over_ = true; }

	/// @brief How many times the scene ran the arrangement's frame over its ticks every millisecond from @p first_ms
	///        to @p last_ms after the shell's clock now, the host's frame counted on its way through.
	[[nodiscard]] uint32_t arrangement_frames(uint32_t first_ms, uint32_t last_ms) {
		struct Counting final : deluge::ui::scenes::bind::AutomationArrangement {
			deluge::ui::scenes::bind::AutomationArrangement* inner = nullptr;
			uint32_t frames = 0;
			void arrangement_frame() override {
				++frames;
				inner->arrangement_frame();
			}
			[[nodiscard]] deluge::ui::scenes::bind::TrackScreen
			track_screen(deluge::project::TrackId track) const override {
				return inner->track_screen(track);
			}
			[[nodiscard]] bool vu_meter_on() const override { return inner->vu_meter_on(); }
			[[nodiscard]] bool row_audition_held() const override { return inner->row_audition_held(); }
		};
		deluge::ui::scenes::bind::Ports ports = deluge::gui::shell_host::host_ports();
		Counting counting;
		counting.inner = ports.automation_arrangement;
		ports.automation_arrangement = &counting;
		scene().set_ports(&ports);
		const uint32_t now = deluge::gui::ui::shellRuntime().nowMs();
		for (uint32_t ms = first_ms; ms <= last_ms; ++ms) {
			scene().tick_at(now + ms, 1);
		}
		scene().set_ports(&deluge::gui::shell_host::host_ports());
		return counting.frames;
	}

	void enter() override {
		rig_.configure();
		reset_arranger_scene();
		// The scene as a boot finds it: nothing selected, no entry waiting, its ports the host's.
		scene().reset();
		scene().set_ports(&deluge::gui::shell_host::host_ports());
		live_.enter();
		if (rig_.kind == SongKind::ARRANGEMENT) {
			// The arranger's CLIP with no UI mode: the song's lanes in the automation view.
			live_.feed(diff::Step::press(ButtonId::Clip, true), 0);
			live_.feed(diff::Step::press(ButtonId::Clip, false), 0);
		}
		popups().clear();
	}

	void feed(const diff::Step& s, uint32_t at_ms) override {
		if (s.kind == diff::Step::Kind::Button && (s.button == ButtonId::ModEnc0 || s.button == ButtonId::ModEnc1)) {
			// The device's matrix button: the current UI's button first (the root view hands the scene its press),
			// then `Buttons::buttonAction`'s tail hands the push to the current UI.
			const bool lower = s.button == ButtonId::ModEnc0;
			(void)::Buttons::buttonAction(
			    lower ? deluge::hid::button::MOD_ENCODER_0 : deluge::hid::button::MOD_ENCODER_1, s.down);
			live_.feed(diff::Step::turn(ne::kIdle, 0), at_ms); // settled as a step is
			return;
		}
		live_.feed(s, at_ms);
		stamp_record_press(s);
	}

	[[nodiscard]] diff::Frame frame(uint32_t at_ms) override {
		// The UI timers and the transport's ticks due by the frame run first; then the shell's popups are recorded and
		// taken down (the frozen frames draw none), and the screen drawn again at the frame, as the frozen frames hold
		// the view's screen drawn afresh for each frame: a value read at the play position is the frame's, not a
		// tick's before.
		const diff::Frame first = live_.frame(at_ms);
		take_shell_popups();
		deluge::base::notify::raise(deluge::base::notify::Dirty::Oled);
		diff::Frame out = live_.frame(at_ms);
		out.popups = first.popups + out.popups;
		if (shared_popups_ != nullptr) {
			out.popups = diff::popups_text(shared_popups_->events());
			shared_popups_->clear();
		}
		const bool root = automation_is(getRootUI());
		// A scene the shared shell holds over the view's (the menu, the rename) is the UI over it, as the guest is
		// on legacy's side.
		const bool shell_over = root && shell_holds_over_view();
		// While a pad animation runs (SESSION's collapse, an implode) the animation owns the pads, as legacy's
		// `renderMainPads` answers by drawing nothing then.
		if (isUIModeActive(UI_MODE_INSTRUMENT_CLIP_COLLAPSING) || isUIModeActive(UI_MODE_IMPLODE_ANIMATION)) {
			out.pads = {};
		}
		if (screens_over_ && shell_over) {
			// Legacy's frames under a UI over the view hold the view's own main pads, drawn by it alone.
			deluge::ui::test::GridRig g;
			g.begin_tick(deluge::gui::ui::shellRuntime().nowMs());
			scene().render_grid(g.frame);
			for (uint8_t y = 0; y < kDisplayHeight; ++y) {
				for (uint8_t x = 0; x < kDisplayWidth; ++x) {
					const RGB c = g.grid.at(x, y);
					out.pads[y][x] = {c.r, c.g, c.b};
				}
			}
		}
		if ((getCurrentUI() != getRootUI() || !root || shell_over) && !(screens_over_ && shell_over)) {
			// A UI over the view is the shared shell's guest on every side: the menu and browser specs compare it.
			out.oled = session::kUiOverView;
			out.pads = {};
		}
		ViewState v{.arrangement = automation_on_arranger_view(),
		            .root = ne::ui_letter(getRootUI()),
		            .current = shell_over ? ne::ui_letter(&shellHostUI) : ne::ui_letter(getCurrentUI()),
		            .interpolation = scene().interpolation(),
		            .pad_selection = scene().pad_selection_mode(),
		            .menu_view = automation_on_menu_view()};
		if (root) {
			v.mode = automation_in_note_editor() ? 'n' : automation_in_automation_editor() ? 'p' : 'o';
		}
		v.leds = shell_owned_leds(automation_is(getCurrentUI()) && !shell_over);
		const char type = !root ? '-' : automation_in_note_editor() ? 'V' : 'P';
		out.model = lane_digest(type) + " | " + ui_digest(v) + (root ? menu_root_text() : std::string{});
		return out;
	}

private:
	/// @brief The popups the shared shell put up over the view recorded and taken down.
	void take_shell_popups() {
		deluge::ui::shell::SceneStack& stack = deluge::gui::ui::shellRuntime().shell().stack();
		while (stack.depth() > 1 && stack.top().kind() == deluge::ui::shell::SceneKind::Popup) {
			popups().shown(static_cast<const deluge::ui::shell::PopupScene&>(stack.top()).text());
			stack.pop(deluge::ui::shell::SceneKind::Popup);
		}
	}

	/// @brief Whether the shared shell holds a scene over the view's own as the one input goes to.
	[[nodiscard]] static bool shell_holds_over_view() {
		return deluge::gui::ui::shellRuntime().shell().stack().has_input_scene_above_root();
	}

	/// @brief The owned LEDs on the shared shell: the indicators the root view writes, a blink legacy's blinker or,
	///        while the view is the current UI, the shell's (a UI over it, the guest, drives its own, drawn as legacy's
	///        indicators).
	[[nodiscard]] static std::string shell_owned_leds(bool view_current) {
		return owned_leds([view_current](ButtonId b) -> char {
			const auto xy = deluge::hid::button::toXY(session::legacy_button(b));
			const auto led = static_cast<indicator_leds::LED>(indicator_leds::fromXY(xy.x, xy.y));
			if (indicator_leds::getLedBlinkerIndex(led) != 255
			    || (view_current
			        && deluge::gui::ui::shellRuntime().shell().led_blinking(
			            static_cast<deluge::ui::widgets::core::LedId>(b)))) {
				return '*';
			}
			return indicator_leds::ledStates[static_cast<int32_t>(led)] ? '1' : 0;
		});
	}

	Rig& rig_;
	ne::LiveSide live_;
	deluge::ui::scenes::spec::PopupCapture* shared_popups_ = nullptr;
	bool screens_over_ = false;
};

/// @brief A side whose frames list the popups raised and no cancel: the frozen frames legacy recorded hold a cancel for
///        each popup it took down, up or not (it takes down whatever may be up as it opens a UI or changes a row),
///        where the shared shell takes its popups down itself and records none. The frames' screens leave popups out,
///        so a cancel shows nothing they compare.
class NoCancels final : public diff::Side {
public:
	explicit NoCancels(diff::Side& inner) : inner_(inner) {}

	void enter() override { inner_.enter(); }
	void feed(const diff::Step& s, uint32_t at_ms) override { inner_.feed(s, at_ms); }
	[[nodiscard]] diff::Frame frame(uint32_t at_ms) override {
		diff::Frame out = inner_.frame(at_ms);
		std::string kept;
		size_t at = 0;
		while (at < out.popups.size()) {
			const size_t end = out.popups.find('\n', at);
			const std::string_view line{out.popups.data() + at,
			                            (end == std::string::npos ? out.popups.size() : end) - at};
			at = end == std::string::npos ? out.popups.size() : end + 1;
			if (line != "cancel") {
				kept += line;
				kept += '\n';
			}
		}
		out.popups = std::move(kept);
		return out;
	}

private:
	diff::Side& inner_;
};

/// @brief The editor's param type as `lane_digest` names it: `V` in the note editor, `P` elsewhere.
[[nodiscard]] inline char editor_type() {
	return automation_in_note_editor() ? 'V' : 'P';
}

/// @brief A live run of steps into the automation view from its context's start (the song playing when asked, made
///        ready by a case's own setup), a frame after each, the popups every frame raised kept in order.
struct RootRun {
	Rig rig;
	ShimSide side{rig};
	uint32_t at_ms = diff::kFirstFrameMs;
	diff::Frame last;
	std::string popups;

	explicit RootRun(SongKind kind, bool playing = false, void (*prepare)() = nullptr) : rig(kind) {
		rig.playing = playing;
		rig.prepare = prepare;
		side.enter();
		take(side.frame(at_ms));
	}
	/// @brief Each of @p steps' steps fed (`Steps::s`), a frame after each.
	template <typename StepsT>
	void feed(const StepsT& steps) {
		for (const diff::Step& step : steps.s) {
			at_ms += 1;
			side.feed(step, at_ms);
			at_ms += step.wait_ms;
			take(side.frame(at_ms));
		}
	}
	/// @brief One step fed, then a frame.
	void step(const diff::Step& step) {
		at_ms += 1;
		side.feed(step, at_ms);
		at_ms += step.wait_ms;
		take(side.frame(at_ms));
	}
	/// @brief Time passing with no input, then a frame.
	void settle(uint32_t ms = 10) {
		at_ms += ms;
		take(side.frame(at_ms));
	}
	void forget_popups() { popups.clear(); }
	[[nodiscard]] static deluge::ui::scenes::automation::AutomationScene& scene() { return ShimSide::scene(); }

private:
	void take(const diff::Frame& frame) {
		last = frame;
		popups += frame.popups;
	}
};

} // namespace deluge::ui::test::automation
