#pragma once
/// @file
/// @brief The automation view's differential rig: a song for each of the view's contexts, the live side that drives
///        the legacy automation view through its hooks, and the digests every side is compared on.
///
/// The rig stands on the note-editing rig (`note_edit_rig.h`): its songs (an instrument clip with notes on three rows,
/// an audio clip after it in the session), its live side (legacy's hooks, held buttons, due timers, the root's render
/// hooks) and its undo and UI readers. This header adds the contexts the automation view has beyond that rig's
/// (a CV clip, the audio clip, the arrangement), entered as the device enters them, and the automation digests.
///
/// The digests read the song, the undo log and the view's public state, never a frame. `lane_digest` holds every
/// automated lane (its owner, collection and key, and each node's position, value and interpolation), the selected
/// param of every clip and of the song, the editor's param type, the undo depth and the last step's type.
/// `ui_digest` holds the mode, the context, the press count and held auditions in the note-edit session, the UI
/// mode's bits, the root and current UI, the interpolation and pad-selection toggles, and the lit LEDs.

#include "support/differential/differential.h"
#include "support/mocks/fake_surfaces.h"
#include "support/note_edit_rig.h"
#include "support/real_services.h"
#include "support/session_rig.h"

#include "board_config.h"
#include "gui/ui/shell_guest_note_session.h"
#include "gui/ui/shell_guest_services.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/note_clipboard.h"
#include "gui/ui/shell_host_ui.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_root.h"
#include "gui/views/automation_root.h"
#include "gui/views/automation_view.h"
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
#include "project/param_automation.h"
#include "ui/scenes/arranger/arranger_scene.h"
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/overlay/param_popup_scene.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/registry.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/shell/input_lowering.h"
#include "ui/shell/shell.h"
#include "ui/widgets/core/led_frame.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <memory>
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
			view.setActiveModControllableTimelineCounter(clip, false);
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
			if (lane.nodes.empty()) {
				return;
			}
			out += std::format(" [{} p{} k{} n={}:", owner, i, key, lane.nodes.size());
			for (const deluge::project::ParamNode& node : lane.nodes) {
				out += std::format(" {}/{}{}", node.pos, node.value, node.interpolated ? "~" : "");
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

/// @brief Legacy's owned LEDs: its indicator states and blinkers.
[[nodiscard]] inline std::string legacy_owned_leds() {
	return owned_leds([](ButtonId b) -> char {
		const auto xy = deluge::hid::button::toXY(session::legacy_button(b));
		const auto led = static_cast<indicator_leds::LED>(indicator_leds::fromXY(xy.x, xy.y));
		if (indicator_leds::getLedBlinkerIndex(led) != 255) {
			return '*';
		}
		return indicator_leds::ledStates[static_cast<int32_t>(led)] ? '1' : 0;
	});
}

/// @brief The view's state around the lanes: the mode, the context, the note-edit session's press count and held
///        audition rows (a bit each, row 0 lowest), the root and current UI, the interpolation and pad-selection
///        toggles and whether the view sits under the menu, then the LEDs: with @p legacy_extras legacy's UI mode bits
///        and every lit LED, else the owned LEDs alone (`ViewState::leds`), which the scene declares and the services
///        leave alone.
[[nodiscard]] inline std::string ui_digest(const ViewState& v, bool legacy_extras) {
	const auto& session = deluge::gui::ui::shared_note_edit_session();
	std::string out = std::format("mode={} ctx={} presses={} held={:02x}", v.mode, context_text(v.arrangement),
	                              session.count(), static_cast<uint32_t>(session.auditioned_rows().to_ulong()));
	if (legacy_extras) {
		out += std::format(" uimode={:x}", currentUIMode);
	}
	out += std::format(" root={} ui={} interp={} padsel={} menu={}", v.root, v.current, v.interpolation ? 1 : 0,
	                   v.pad_selection ? 1 : 0, v.menu_view ? 1 : 0);
	out += legacy_extras ? " leds=" + session::legacy_leds() : " leds=" + v.leds;
	return out;
}

/// @brief Which root the menu opened at and how deep it stands, when the menu is the UI over the view: the root's index
///        in `MenuScene::roots()` (`MenuContext::Root`), or `?` for a node outside them; empty with no menu on top.
[[nodiscard]] inline std::string menu_root_text() {
	auto& menu = deluge::ui::scenes::menu_scene();
	if (&deluge::gui::ui::shellRuntime().shell().stack().top() != &menu) {
		return {};
	}
	const deluge::ui::scenes::menu::Node* const root = menu.state().path[0];
	const std::span<const deluge::ui::scenes::menu::Node* const> roots = deluge::ui::scenes::menu::MenuScene::roots();
	const auto at = std::ranges::find(roots, root);
	const std::string index = at == roots.end() ? std::string{"?"} : std::to_string(std::distance(roots.begin(), at));
	return std::format(" menu_root={} depth={}", index, static_cast<int>(menu.state().depth));
}

/// @brief Legacy's view state.
[[nodiscard]] inline ViewState legacy_view_state() {
	ViewState v{.arrangement = automationView.onArrangerView,
	            .root = ne::ui_letter(getRootUI()),
	            .current = ne::ui_letter(getCurrentUI()),
	            .interpolation = automationView.interpolation,
	            .pad_selection = automationView.padSelectionOn,
	            .menu_view = automationView.onMenuView};
	if (getRootUI() == &automationView) {
		v.mode = automationView.inNoteEditor() ? 'n' : automationView.inAutomationEditor() ? 'p' : 'o';
	}
	v.leds = legacy_owned_leds();
	return v;
}

/// @brief RECORD's press time, as the button matrix stamps it for the step @p s fed at the clock now: the arranger's
///        500 ms under another root count from it. Both sides stamp it.
inline void stamp_record_press(const diff::Step& s) {
	if (s.kind == diff::Step::Kind::Button && s.button == ButtonId::Record && s.down) {
		Buttons::timeRecordButtonPressed = AudioEngine::audioSampleTimer;
	}
}

/// @brief The arranger's scene as each case starts on either side: no hold, no record-arming view and RECORD up.
///        Both sides run its frame under the automation view, so nothing of one case or side reaches the next.
inline void reset_arranger_scene() {
	deluge::ui::scenes::arranger::arranger_scene().reset();
	Buttons::timeRecordButtonPressed = AudioEngine::audioSampleTimer;
}

/// @brief Legacy's editor type, as `lane_digest` writes it.
[[nodiscard]] inline char legacy_type() {
	return automationView.automationParamType == AutomationParamType::NOTE_VELOCITY ? 'V' : 'P';
}

/// @brief The legacy automation view, live: the note-editing rig's live side opened on the case's context, its gold
///        knobs' pushes delivered to the current UI as the encoder routine delivers them, and each frame's model the
///        automation digests.
class LegacySide final : public diff::Side {
public:
	/// @param rig The context's song.
	/// @param legacy_extras Whether each frame's model carries legacy's UI mode and LEDs (`ui_digest`): off where the
	///        frames are compared with the scene's.
	/// @param blank_over_view Whether a UI over the view (the menu) is drawn as `SceneSide` draws it, the shared
	///        guest's own frames left to the menu's specs: on where the frames are compared with the scene's.
	explicit LegacySide(Rig& rig, bool legacy_extras = true, bool blank_over_view = false)
	    : rig_(rig), live_(rig.base), legacy_extras_(legacy_extras), blank_over_view_(blank_over_view) {}

	/// @brief The popups this side records.
	[[nodiscard]] deluge::ui::scenes::spec::PopupCapture& popups() { return live_.popups(); }

	void enter() override {
		// Legacy's view hosts the automation view on this side.
		automation_host_on(nullptr);
		rig_.configure();
		reset_arranger_scene();
		live_.enter();
		if (rig_.kind == SongKind::ARRANGEMENT) {
			// The arranger's CLIP with no UI mode: the song's lanes in the automation view.
			live_.feed(diff::Step::press(ButtonId::Clip, true), 0);
			live_.feed(diff::Step::press(ButtonId::Clip, false), 0);
		}
	}

	void feed(const diff::Step& s, uint32_t at_ms) override {
		if (s.kind == diff::Step::Kind::Button && (s.button == ButtonId::ModEnc0 || s.button == ButtonId::ModEnc1)) {
			// No matrix button: the encoder routine hands a gold knob's push to the current UI.
			getCurrentUI()->modEncoderButtonAction(s.button == ButtonId::ModEnc0 ? 0 : 1, s.down);
			return;
		}
		live_.feed(s, at_ms);
		stamp_record_press(s);
	}

	[[nodiscard]] diff::Frame frame(uint32_t at_ms) override {
		// A note pad held in the note editor (neither the overview nor a param's editor on screen): the view drew the
		// press's velocity, and the device shows it until the view draws again. The frame's own render draws the screen
		// afresh with the default velocity, so the screen as the view left it is read first and put back after. A popup
		// changes nothing: the view draws beneath it, and its removal draws nothing.
		const bool press_drawn = getCurrentUI() == &automationView && !automationView.onAutomationOverview()
		                         && !automationView.inAutomationEditor() && isUIModeActive(UI_MODE_NOTES_PRESSED);
		const std::span<uint8_t> screen = deluge::hid::display::OLED::main.bytes();
		std::vector<uint8_t> drawn;
		if (press_drawn) {
			drawn.assign(screen.begin(), screen.end());
		}
		diff::Frame out = live_.frame(at_ms);
		// A select turn's probability or iterance popup taken down half a second after the turn, as the view's graphics
		// routine takes it down each frame; the frame read again at the same time.
		if (getRootUI() == &automationView && automationView.cancelProbabilityPopupIfDue()) {
			std::string popups = std::move(out.popups);
			out = live_.frame(at_ms);
			out.popups = popups + out.popups;
		}
		if (getCurrentUI() == &automationView && automationView.onArrangerView) {
			// The view's graphics routine in the arranger's context, as the device runs it each frame (the scene's
			// side runs the same frame): RECORD and the record-arming view's timers reach the arranger, then the
			// frame is read again at the same time.
			arrangerFrameUnderAnotherRoot();
			const std::string popups = std::move(out.popups);
			out = live_.frame(at_ms);
			out.popups = popups + out.popups;
		}
		if (press_drawn) {
			std::ranges::copy(drawn, screen.begin());
			out.oled = page_major_to_pbm(drawn.data(), 128, 48);
		}
		draw_range_ends(out);
		draw_auditioned_track(out);
		if (blank_over_view_ && (getCurrentUI() != getRootUI() || getRootUI() != &automationView)) {
			// A UI over the view is the shared shell's guest on every side: the menu and browser specs compare it.
			// Another root, left to, is legacy's on every side until its own lane: its specs compare it.
			out.oled = session::kUiOverView;
			out.pads = {};
		}
		// Off the root the editor's type is the view's own memory, which the scene side does not draw from.
		const char type = blank_over_view_ && getRootUI() != &automationView ? '-' : legacy_type();
		out.model = lane_digest(type) + " | " + ui_digest(legacy_view_state(), legacy_extras_)
		            + (blank_over_view_ && getRootUI() == &automationView ? menu_root_text() : std::string{});
		return out;
	}

private:
	/// @brief A selected range's two ends on the screen, as the view draws them at each of the range's gestures and
	///        leaves them drawn while the range lasts. The frame's own render draws the screen afresh, which shows the
	///        knobs' single value; this redraws it as the device shows it, through the view's own drawing.
	static void draw_range_ends(diff::Frame& out) {
		if (getCurrentUI() != &automationView || !automationView.inAutomationEditor()
		    || !automationView.multiPadPressSelected) {
			return;
		}
		// The song's own lane on the arrangement's timeline, or the clip's lane on the clip's.
		const bool song = automationView.onArrangerView;
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* const stack = currentSong->setupModelStackWithCurrentClip(memory);
		ModelStackWithAutoParam* param = nullptr;
		if (song) {
			ModelStackWithThreeMainThings* const three = currentSong->setupModelStackWithSongAsTimelineCounter(memory);
			param = currentSong->selectedParam
			            ? currentSong->getModelStackWithParam(three, currentSong->selectedParam->target)
			            : nullptr;
		}
		else {
			param = automationView.getModelStackWithParamForClip(stack, getCurrentClip(), false);
		}
		if (param == nullptr || param->autoParam == nullptr) {
			return;
		}
		const int32_t length =
		    song ? static_cast<int32_t>(arrangerView.getMaxLength()) : automationView.getEffectiveLength(stack);
		const int32_t navigation = song ? NAVIGATION_ARRANGEMENT : NAVIGATION_CLIP;
		const int32_t scroll = currentSong->persistentView.xScroll[navigation];
		const uint32_t zoom = currentSong->persistentView.xZoom[navigation];
		const int32_t right = automationView.rightPadSelectedX;
		if (length <= 0 || automationView.getPosFromSquare(right, scroll, zoom) > length) {
			return;
		}
		constexpr int32_t kNodeWidth = 3;
		constexpr int32_t kOffset = 64;
		const int32_t left_pos = automationView.getPosFromSquare(automationView.leftPadSelectedX, scroll, zoom);
		const int32_t right_pos =
		    std::min(length, automationView.getPosFromSquare(right + 1, scroll, zoom)) - kNodeWidth;
		const int32_t left_knob = automationView.getAutomationParameterKnobPos(param, left_pos) + kOffset;
		const int32_t right_knob = automationView.getAutomationParameterKnobPos(param, right_pos) + kOffset;
		deluge::hid::display::OLED::clearMainImage();
		automationView.renderDisplay(left_knob, right_knob);
		out.oled = page_major_to_pbm(deluge::hid::display::OLED::main.bytes().data(), 128, 48);
	}

	/// @brief An arrangement row's audition held: the view draws its track's type and name at the press and leaves them
	///        drawn while the hold lasts. The frame's own render draws the current clip's output afresh; this redraws
	///        the screen as the device shows it, through the view's own drawing.
	static void draw_auditioned_track(diff::Frame& out) {
		if (getCurrentUI() != &automationView || !automationView.onArrangerView
		    || !isUIModeActive(UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION)) {
			return;
		}
		::Output* const output = arrangerHeldRowOutput();
		if (output == nullptr) {
			return;
		}
		deluge::hid::display::OLED::clearMainImage();
		view.displayOutputName(output, false);
		out.oled = page_major_to_pbm(deluge::hid::display::OLED::main.bytes().data(), 128, 48);
	}

	Rig& rig_;
	ne::LiveSide live_;
	bool legacy_extras_;
	bool blank_over_view_;
};

/// @brief The automation view hosted on the scene's root view (`automation_scene_root`), driven through legacy's
///        hooks as the device's input reaches it, exactly as `LegacySide` drives legacy's view: each frame's model the
///        same automation digests, read from the scene through the root's free functions, its LEDs off the shared
///        shell (a blink the shell's own or legacy's blinker).
///
/// One popup capture is in force at a time, the last made: a spec makes this side first and the legacy side after it,
/// and `share_popups` points this side's frames at the legacy side's capture, as `SceneSide`'s read it.
class ShimSide final : public diff::Side {
public:
	/// @param rig The context's song.
	explicit ShimSide(Rig& rig) : rig_(rig), live_(rig.base) {}
	~ShimSide() override {
		automation_host_on(nullptr);
		deluge::ui::scenes::automation::automation_scene().reset();
	}
	ShimSide(const ShimSide&) = delete;
	ShimSide& operator=(const ShimSide&) = delete;

	/// @brief The popups this side records.
	[[nodiscard]] deluge::ui::scenes::spec::PopupCapture& popups() {
		return shared_popups_ != nullptr ? *shared_popups_ : live_.popups();
	}
	/// @brief Read the popups from @p popups, the capture in force.
	void share_popups(deluge::ui::scenes::spec::PopupCapture& popups) { shared_popups_ = &popups; }

	void enter() override {
		// The scene's root view hosts the automation view on this side.
		automation_host_on(&automation_scene_root());
		rig_.configure();
		reset_arranger_scene();
		// The scene as the view is constructed: nothing selected, no entry waiting, its ports the host's.
		auto& scene = deluge::ui::scenes::automation::automation_scene();
		scene.reset();
		scene.set_ports(&deluge::gui::shell_host::host_ports());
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
		// taken down (legacy's side draws none), and the screen drawn again at the frame, as legacy's side renders its
		// view's screen afresh for each frame: a value read at the play position is the frame's, not a tick's before.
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
		if (getCurrentUI() != getRootUI() || !root || shell_over) {
			// A UI over the view is the shared shell's guest on every side: the menu and browser specs compare it.
			out.oled = session::kUiOverView;
			out.pads = {};
		}
		const auto& scene = deluge::ui::scenes::automation::automation_scene();
		ViewState v{.arrangement = automation_on_arranger_view(),
		            .root = ne::ui_letter(getRootUI()),
		            .current = shell_over ? ne::ui_letter(&shellHostUI) : ne::ui_letter(getCurrentUI()),
		            .interpolation = scene.interpolation(),
		            .pad_selection = scene.pad_selection_mode(),
		            .menu_view = automation_on_menu_view()};
		if (root) {
			v.mode = automation_in_note_editor() ? 'n' : automation_in_automation_editor() ? 'p' : 'o';
		}
		v.leds = shell_owned_leds(automation_is(getCurrentUI()) && !shell_over);
		const char type = !root ? '-' : automation_in_note_editor() ? 'V' : 'P';
		out.model = lane_digest(type) + " | " + ui_digest(v, false) + (root ? menu_root_text() : std::string{});
		return out;
	}

private:
	/// @brief The popups the shared shell put up over the view recorded, as legacy's side records its popups, and
	///        taken down.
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
	///        while the view is the current UI, the shell's (a UI over it, the guest, drives its own and legacy's
	///        side draws them as legacy's indicators).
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
};

/// @brief A side whose frames list the popups raised and no cancel. The shared shell takes its popups down itself and
///        records no cancel, where legacy records each, a popup up or not (it takes down whatever may be up as it opens
///        a UI or changes a row); the frames' screens leave popups out on both sides, so a cancel shows nothing they
///        compare.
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

/// @brief The host's `RootViews` and `AutomationLeaves`, each request passed on and noted: the scene side tells a root
///        the scene asked for from one legacy opened under it.
class AskedLeaves final : public deluge::ui::scenes::bind::RootViews,
                          public deluge::ui::scenes::bind::AutomationLeaves {
public:
	/// Whether a request that changes the root was made since the last `clear`.
	bool asked = false;
	void clear() { asked = false; }

	void to_session_or_arranger() override { ask().to_session_or_arranger(); }
	void to_automation(deluge::ui::scenes::bind::AutomationEntry entry) override { ask().to_automation(entry); }
	void to_instrument_clip() override { ask().to_instrument_clip(); }
	[[nodiscard]] bool menu_shortcut_pad(uint8_t x, uint8_t y, bool on) override {
		return views().menu_shortcut_pad(x, y, on);
	}
	void next_audio_output(int8_t direction) override { views().next_audio_output(direction); }
	void open_clip_menu() override { views().open_clip_menu(); }
	void clip_shortcut_overview(deluge::ui::scenes::bind::OverviewPads& pads) override {
		views().clip_shortcut_overview(pads);
	}
	void open_song_saver() override { views().open_song_saver(); }
	void open_song_loader() override { views().open_song_loader(); }
	void open_clear_song() override { views().open_clear_song(); }
	void to_clip_view(std::optional<deluge::project::ClipAddress> clip) override { ask().to_clip_view(clip); }
	void to_arranger() override { ask().to_arranger(); }
	void to_arranger_holding(deluge::project::ClipAddress clip, uint8_t x, uint8_t y,
	                         const deluge::ui::scenes::bind::ArrangementPlacement& placed) override {
		ask().to_arranger_holding(clip, x, y, placed);
	}
	void open_song_menu() override { views().open_song_menu(); }
	void to_performance() override { ask().to_performance(); }
	void to_session() override { ask().to_session(); }
	void to_session_holding(deluge::project::ClipAddress clip, uint8_t x, uint8_t y) override {
		ask().to_session_holding(clip, x, y);
	}
	void into_clip(deluge::project::ClipAddress clip, uint8_t x, uint8_t y, int32_t instance_start) override {
		ask().into_clip(clip, x, y, instance_start);
	}
	void open_track_name(deluge::project::TrackId track) override { views().open_track_name(track); }
	void open_audio_input(deluge::project::TrackId track) override { views().open_audio_input(track); }
	void open_stem_export_cancel() override { views().open_stem_export_cancel(); }

	void back_to_arranger() override {
		asked = true;
		deluge::gui::shell_host::automation_leaves().back_to_arranger();
	}
	void to_audio_clip() override {
		asked = true;
		deluge::gui::shell_host::automation_leaves().to_audio_clip();
	}
	void to_keyboard() override {
		asked = true;
		deluge::gui::shell_host::automation_leaves().to_keyboard();
	}

private:
	static deluge::ui::scenes::bind::RootViews& views() { return deluge::gui::shell_host::root_views(); }
	deluge::ui::scenes::bind::RootViews& ask() {
		asked = true;
		return views();
	}
};

/// @brief The host's `UiFacts` with the popups the scene side's own shell holds: on the device the scene runs on the
///        runtime shell, whose stack the host's answer reads; here it runs beside it, so a popup it or a service raised
///        is up in the side's popup shell until that shell's rule takes it down. Only that shell answers: legacy's
///        display belongs to the other side.
class SidePopupFacts final : public deluge::ui::scenes::bind::UiFacts {
public:
	void bind(const deluge::ui::scenes::bind::UiFacts* host, deluge::ui::shell::Shell* popups) {
		host_ = host;
		popups_ = popups;
	}
	[[nodiscard]] bool auditioning() const override { return host_ != nullptr && host_->auditioning(); }
	[[nodiscard]] bool popup_showing() const override {
		return popups_ != nullptr && std::ranges::any_of(popups_->stack().scenes(), [](const auto* scene) {
			       return scene->kind() == deluge::ui::shell::SceneKind::Popup
			              || scene->kind() == deluge::ui::shell::SceneKind::Notification;
		       });
	}
	[[nodiscard]] bool root_pad_held(uint8_t x, uint8_t y) const override {
		return host_ != nullptr && host_->root_pad_held(x, y);
	}
	[[nodiscard]] deluge::ui::scenes::bind::PerformanceEditing performance_editing_mode() const override {
		return host_ != nullptr ? host_->performance_editing_mode() : deluge::ui::scenes::bind::PerformanceEditing{};
	}
	[[nodiscard]] int32_t battery_millivolts() const override {
		return host_ != nullptr ? host_->battery_millivolts() : 0;
	}
	[[nodiscard]] std::string_view firmware_version() const override {
		return host_ != nullptr ? host_->firmware_version() : std::string_view{};
	}

private:
	const deluge::ui::scenes::bind::UiFacts* host_ = nullptr;
	deluge::ui::shell::Shell* popups_ = nullptr;
};

/// @brief `AutomationScene` as the root of a shell over fake surfaces, fed through a real input lowering on the case's
///        song, the events the scene leaves handed to the real services in the router's order (the mod knobs, the
///        global controls, MIDI learn), and its popups recorded by the legacy side's capture, the one in force.
///
/// Each case starts as legacy's side starts it: a fresh song of the context, the views and the note-edit session
/// fresh, legacy's held buttons and pads released, the knobs on the context's owner, then the scene opened on the
/// context as the root view opens it.
class SceneSide final : public diff::Side {
public:
	SceneSide(Rig& rig, deluge::ui::scenes::spec::PopupCapture& popups)
	    : rig_(rig), popups_(popups), fake_(deluge::ui::shell::kDelugeBoard, deluge::ui::scenes::deluge_profile()),
	      shell_(fake_, deluge::ui::scenes::deluge_profile(), reg_, deluge::ui::shell::Services{},
	             deluge::ui::shell::ShellConfig{.frame_ms = deluge::ui::shell::kGraphicsRoutineMs}) {
		ports_ = deluge::gui::shell_host::host_ports();
		ports_.root_views = &asked_;
		ports_.automation_leaves = &asked_;
		popup_facts_.bind(ports_.ui, &popup_shell_);
		ports_.ui = &popup_facts_;
		scene().set_ports(&ports_);
		// The guests this side opens over the view run on the runtime shell, whose screensaver would stand over them
		// once a case's time passed its idle time, as the live sides keep it off.
		deluge::gui::ui::shellRuntime().shell().set_screensaver_idle_ms(0);
	}
	~SceneSide() override {
		deluge::gui::ui::shellRuntime().shell().set_screensaver_idle_ms(idle_ms_);
		shell_.set_services({});
		while (shell_.stack().depth() > 0) {
			shell_.stack().pop(deluge::ui::shell::SceneKind::Null);
		}
		deluge::gui::ui::wireShellGuestServices();
		scene().reset();
	}
	SceneSide(const SceneSide&) = delete;
	SceneSide& operator=(const SceneSide&) = delete;

	/// @brief The velocity the scene's pad presses strike at from here on (64 unless set).
	void strike_at(uint8_t velocity) { strike_ = velocity; }

	static deluge::ui::scenes::automation::AutomationScene& scene() {
		return deluge::ui::scenes::automation::automation_scene();
	}

	void enter() override {
		// Legacy's view stands as the root on this side, the scene on its own shell.
		automation_host_on(nullptr);
		display->cancelPopup();
		for (uint8_t b = 1; b < static_cast<uint8_t>(ButtonId::Count); ++b) {
			session::legacy_hold(static_cast<ButtonId>(b), false);
		}
		for (auto& column : matrixDriver.padStates) {
			std::ranges::fill(column, false);
		}
		while (shell_.stack().depth() > 0) {
			shell_.stack().pop(deluge::ui::shell::SceneKind::Null);
		}
		lowering_ = std::make_unique<deluge::ui::shell::InputLowering>(deluge::ui::scenes::deluge_profile(),
		                                                               deluge::ui::shell::LoweringConfig{});
		base_samples_ = AudioEngine::audioSampleTimer + ne::kGapBetweenCasesMs * kSamplesPerMs;
		AudioEngine::audioSampleTimer = base_samples_;
		currentUIMode = UI_MODE_NONE;
		for (const TimerName t : ne::kRigTimers) {
			uiTimerManager.unsetTimer(t);
		}
		session::reset_legacy_leds();
		nullifyUIs();
		deluge::gui::ui::shellRuntime().shell().discard_pending_input();
		deluge::gui::ui::shellRuntime().shell().stack().reset();
		deluge::gui::ui::wireShellGuestServices();
		deluge::ui::scenes::menu_scene().reset_process_state();
		deluge::gui::ui::clearMenuKitGlobalFx();
		// The views and the session as legacy's side starts each case: the host's arms reach the legacy views.
		deluge::gui::ui::shared_note_edit_session().reset();
		std::destroy_at(&instrumentClipView);
		std::construct_at(&instrumentClipView);
		std::destroy_at(&automationView);
		std::construct_at(&automationView);
		// No mod region, as at boot: a press the case before ended holding leaves none behind.
		view.setModRegion();
		rig_.reseed(rig_.kind);
		if (rig_.playing) {
			Rig::play();
		}
		// The scene stands where the root view stands, so what legacy gates on the root (the undo log's "on a view")
		// sees the view's slot.
		setRootUILowLevel(&automationView);
		const bool arrangement = rig_.kind == SongKind::ARRANGEMENT;
		// The host's arms that ask the root whether it shows the arrangement read the view the scene stands for.
		automationView.onArrangerView = arrangement;
		Clip* const current = currentSong->getCurrentClip();
		// The knobs on the context's owner, as the view's opening points them.
		if (arrangement) {
			currentSong->persistentView.affectEntire = true;
			view.setActiveModControllableTimelineCounter(currentSong);
			// Entered from the arranger, whose opening marks the song as left from the arrangement (the performance
			// view's leave goes back there).
			currentSong->persistentView.lastClipInstanceEnteredStartPos = 0;
		}
		else {
			view.setActiveModControllableTimelineCounter(current);
		}
		services_.emplace();
		services_->song = currentSong;
		services_->mod_target = arrangement ? static_cast<TimelineCounter*>(currentSong) : current;
		services_->installer()(shell_);
		scene().set_learn(&*services_->learn);
		deluge::base::notify::Notice n;
		while (deluge::base::notify::notices().pop(n)) {}
		popup_shell_.stack().remove(deluge::ui::shell::SceneKind::Popup);
		popup_shell_.stack().remove(deluge::ui::shell::SceneKind::Notification);
		epoch_ms_ += ne::kGapBetweenCasesMs;
		reset_arranger_scene();
		// The clipboards, empty as at boot, as legacy's side empties them: a case pastes only what it copied.
		deluge::gui::shell_host::forget_note_clipboard();
		scene().set_ports(&ports_);
		scene().reset();
		const std::optional<deluge::project::ClipAddress> clip =
		    current != nullptr ? std::optional{deluge::project::ClipAddress{.clip_id = current->id()}} : std::nullopt;
		scene().open(
		    deluge::ui::scenes::bind::AutomationEntry{
		        .from = arrangement ? deluge::ui::scenes::bind::AutomationEntry::From::ARRANGEMENT
		                            : deluge::ui::scenes::bind::AutomationEntry::From::CLIP},
		    clip, &currentSong->project);
		shell_.init(deluge::ui::shell::SceneId{deluge::ui::scenes::automation::kAutomationSceneKind, 0});
		shell_.tick(epoch_ms_);
		popups_.clear();
		scene_live_ = true;
		unasked_exit_ = false;
	}

	/// @brief How many times the scene ran the arrangement's frame over the shell's ticks every millisecond from
	///        @p first_ms to @p last_ms of the case, the host's frame counted on its way through.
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
		};
		Counting counting;
		counting.inner = ports_.automation_arrangement;
		ports_.automation_arrangement = &counting;
		for (uint32_t ms = first_ms; ms <= last_ms; ++ms) {
			shell_.tick(epoch_ms_ + ms);
		}
		ports_.automation_arrangement = counting.inner;
		return counting.frames;
	}

	void feed(const diff::Step& s, uint32_t case_ms) override {
		const uint32_t at_ms = epoch_ms_ + case_ms;
		AudioEngine::audioSampleTimer = base_samples_ + case_ms * kSamplesPerMs;
		stamp_record_press(s);
		// A guest's open installs the host's ports on every root scene; this side's scene keeps the rig's.
		scene().set_ports(&ports_);
		legacy_timers();
		if (over_view()) {
			feed_over_view(s, at_ms);
			follow_root();
			return;
		}
		asked_.clear();
		lowering_->begin_tick(at_ms);
		using deluge::ui::shell::UiEvent;
		switch (s.kind) {
		case diff::Step::Kind::Button: {
			session::legacy_hold(s.button, s.down);
			if (s.button == ButtonId::None) {
				break;
			}
			if (s.button == ButtonId::Play) {
				// The transport's own button, as the live side runs it.
				if (s.down) {
					if (playbackHandler.playbackState != 0) {
						playbackHandler.endPlayback();
					}
					else {
						Rig::play();
					}
				}
				break;
			}
			const auto [x, y] = session::matrix_xy(s.button);
			lowering_->on_board_event(
			    DelugeInputEvent{DELUGE_EVENT_BUTTON, x, y, static_cast<int16_t>(s.down ? 255 : 0)}, at_ms);
			UiEvent e{UiEvent::Kind::AllReleased};
			while (lowering_->next(e)) {
				route(e, at_ms);
			}
			break;
		}
		case diff::Step::Kind::Pad:
			matrixDriver.padStates[s.x][s.y] = s.down;
			lowering_->note_live_pad(s.x, s.y, s.down ? strike_ : 0);
			route(UiEvent{.kind = UiEvent::Kind::Pad,
			              .x = s.x,
			              .y = s.y,
			              .velocity = static_cast<uint8_t>(s.down ? strike_ : 0),
			              .on = s.down},
			      at_ms);
			break;
		case diff::Step::Kind::Encoder:
			if (s.encoder != ne::kIdle) {
				route(UiEvent{.kind = UiEvent::Kind::Encoder, .encoder = s.encoder, .delta = s.detents}, at_ms);
			}
			break;
		}
		lowering_->end_tick(at_ms);
		if (asked_.asked) {
			// The LEDs the scene lit stay lit on the board as the next root opens, as on the device.
			show_scene_leds_on_board();
		}
		deluge::gui::shell_host::dispatchRootViewOpens();
		settle_guest();
		// A step the scene took that left the view must be one the scene asked for: a root legacy opened under it
		// would otherwise pass every later step as legacy against legacy. An undo or redo (BACK) is the exception:
		// the undo log opens the view its step was made in itself.
		const bool undo = s.kind == diff::Step::Kind::Button && s.button == ButtonId::Back;
		if (getRootUI() != &automationView && !asked_.asked && !undo) {
			unasked_exit_ = true;
		}
		follow_root();
	}

	[[nodiscard]] diff::Frame frame(uint32_t case_ms) override {
		const uint32_t at_ms = epoch_ms_ + case_ms;
		AudioEngine::audioSampleTimer = base_samples_ + case_ms * kSamplesPerMs;
		// The notices raised since the last frame go to the side's popup shell, whose rule then takes down the popups
		// that are due.
		popup_shell_.notices().drain(deluge::base::notify::notices(), at_ms);
		popup_shell_.notices().tick(at_ms, 0);
		legacy_timers();
		if (over_view()) {
			settle_guest();
		}
		follow_root();
		// Another root standing, the scene is not on the device's screen: it neither ticks nor draws.
		const bool scene_shown = getRootUI() == &automationView;
		if (scene_shown) {
			shell_.boot();
			shell_.tick(at_ms);
		}
		// A knob's value popup is taken down before the frame is read: legacy draws it on its own popup layer, which
		// neither its frame nor its popup capture holds.
		bool took = false;
		while (shell_.stack().depth() > 1
		       && shell_.stack().top().kind() == deluge::ui::scenes::overlay::kParamPopupSceneKind) {
			shell_.stack().pop(deluge::ui::scenes::overlay::kParamPopupSceneKind);
			took = true;
		}
		if (took && scene_shown) {
			shell_.boot();
			shell_.tick(at_ms);
		}
		diff::Frame out;
		out.oled = fake_.pbm(0);
		const deluge::ui::gfx::grid::PadGrid& g = fake_.grid().grid();
		for (size_t y = 0; y < diff::Mask::kRows; ++y) {
			for (size_t x = 0; x < diff::Mask::kColumns; ++x) {
				const auto c = g.at(static_cast<uint8_t>(x), static_cast<uint8_t>(y));
				out.pads[y][x] = {c.r, c.g, c.b};
			}
		}
		// While a pad animation runs (SESSION's collapse, an implode) the animation owns the pads, as legacy's
		// `renderMainPads` answers by drawing nothing then.
		if (isUIModeActive(UI_MODE_INSTRUMENT_CLIP_COLLAPSING) || isUIModeActive(UI_MODE_IMPLODE_ANIMATION)) {
			out.pads = {};
		}
		// A UI the host opened over the view's slot, or the scene's own shell holding one over it.
		const bool over = getCurrentUI() != getRootUI() || getRootUI() != &automationView;
		if (over) {
			// A UI over the view is the shared shell's guest on every side: the menu and browser specs compare it.
			out.oled = session::kUiOverView;
			out.pads = {};
		}
		const auto& s = scene();
		const bool root = getRootUI() == &automationView;
		// Off the root, '-'; off it with no request from the scene, '!', which no frame left out matches.
		const char mode = !root && unasked_exit_                                    ? '!'
		                  : !root                                                   ? '-'
		                  : s.mode() == deluge::ui::scenes::automation::Mode::Note  ? 'n'
		                  : s.mode() == deluge::ui::scenes::automation::Mode::Param ? 'p'
		                                                                            : 'o';
		// Off the root, the context the view opens in next.
		const bool arrangement =
		    root ? s.automation_context().kind == deluge::ui::scenes::automation::ContextKind::Arrangement
		         : s.next_from() == deluge::ui::scenes::bind::AutomationEntry::From::ARRANGEMENT;
		const ViewState v{.mode = mode,
		                  .arrangement = arrangement,
		                  .root = ne::ui_letter(getRootUI()),
		                  .current = ne::ui_letter(getCurrentUI()),
		                  .interpolation = s.interpolation(),
		                  .pad_selection = s.pad_selection_mode(),
		                  .menu_view = s.menu_view(),
		                  .leds = over ? legacy_owned_leds() : scene_owned_leds()};
		// The menu's root and depth over the view, the scene's own menu; over another root the menu is that root's.
		out.model = lane_digest(scene_type()) + " | " + ui_digest(v, false) + (root ? menu_root_text() : std::string{})
		            + (unasked_exit_ ? " | the view left with no request from the scene" : "");
		out.popups = diff::popups_text(popups_.events());
		popups_.clear();
		return out;
	}

private:
	static constexpr uint32_t kSamplesPerMs = 44;

	/// The velocity a pad press strikes at.
	uint8_t strike_ = 64;

	/// @brief Whether a UI the host opened stands over the view's slot (the menu the scene's SELECT opened): the
	///        shared shell's guest, which takes the input on every side.
	[[nodiscard]] static bool over_view() { return getCurrentUI() != getRootUI() || getRootUI() != &automationView; }

	/// @brief A step into the UI over the view, as legacy's side feeds its current UI, then the guest's tick and the
	///        roots it asked for. The scene's lowering still follows the held buttons and pads, its events dropped.
	void feed_over_view(const diff::Step& s, uint32_t at_ms) {
		UI* const ui = getCurrentUI();
		lowering_->begin_tick(at_ms);
		switch (s.kind) {
		case diff::Step::Kind::Button: {
			session::legacy_hold(s.button, s.down);
			if (s.button == ButtonId::None || s.button == ButtonId::Play) {
				break;
			}
			const auto [x, y] = session::matrix_xy(s.button);
			lowering_->on_board_event(
			    DelugeInputEvent{DELUGE_EVENT_BUTTON, x, y, static_cast<int16_t>(s.down ? 255 : 0)}, at_ms);
			(void)ui->buttonAction(session::legacy_button(s.button), s.down);
			break;
		}
		case diff::Step::Kind::Pad:
			matrixDriver.padStates[s.x][s.y] = s.down;
			lowering_->note_live_pad(s.x, s.y, s.down ? 64 : 0);
			(void)ui->padAction(s.x, s.y, s.down ? 64 : 0);
			break;
		case diff::Step::Kind::Encoder:
			switch (s.encoder) {
			case EncoderRole::Select:
				ui->selectEncoderAction(s.detents);
				break;
			case EncoderRole::Horizontal:
				(void)ui->horizontalEncoderAction(s.detents);
				break;
			case EncoderRole::Vertical:
				(void)ui->verticalEncoderAction(s.detents);
				break;
			case EncoderRole::GoldLower:
				ui->modEncoderAction(0, s.detents);
				break;
			case EncoderRole::GoldUpper:
				ui->modEncoderAction(1, s.detents);
				break;
			default:
				break;
			}
			break;
		}
		deluge::ui::shell::UiEvent dropped{deluge::ui::shell::UiEvent::Kind::AllReleased};
		while (lowering_->next(dropped)) {}
		lowering_->end_tick(at_ms);
		settle_guest();
	}

	/// @brief Legacy's due timers, while another root stands or a pad animation runs: the animation's frames and the
	///        root switch at its end are legacy's on every side, as the live side runs them.
	static void legacy_timers() {
		if (getRootUI() != &automationView || uiTimerManager.isTimerSet(TimerName::MATRIX_DRIVER)) {
			ne::run_timers_until(AudioEngine::audioSampleTimer);
		}
	}

	/// @brief The owned LEDs the scene declares, set on legacy's indicators: the board the next root opens on.
	static void show_scene_leds_on_board() {
		deluge::ui::widgets::core::LedFrame declared;
		declared.begin(0);
		scene().leds(declared);
		for (const ButtonId b : kOwnedLeds) {
			const auto xy = deluge::hid::button::toXY(session::legacy_button(b));
			const auto led = static_cast<indicator_leds::LED>(indicator_leds::fromXY(xy.x, xy.y));
			using Kind = deluge::ui::widgets::core::LedState::Kind;
			const auto entry = std::ranges::find_if(declared.entries(), [&](const auto& e) {
				return e.first == static_cast<deluge::ui::widgets::core::LedId>(b);
			});
			const bool lit = entry != declared.entries().end() && entry->second.kind != Kind::Off;
			indicator_leds::setLedState(led, lit);
		}
	}

	/// @brief The editor type `lane_digest` writes: the scene's mode, `-` while another root stands.
	[[nodiscard]] static char scene_type() {
		if (getRootUI() != &automationView) {
			return '-';
		}
		return scene().mode() == deluge::ui::scenes::automation::Mode::Note ? 'V' : 'P';
	}

	/// @brief The scene opened again when the view comes back as the root, as the root view opens it on the entry the
	///        host carried (or its own context, resumed).
	void follow_root() {
		const bool live = getRootUI() == &automationView;
		if (live && !scene_live_) {
			const Clip* const current = currentSong->getCurrentClip();
			scene().open(current != nullptr ? std::optional{deluge::project::ClipAddress{.clip_id = current->id()}}
			                                : std::nullopt,
			             &currentSong->project);
		}
		scene_live_ = live;
	}

	/// @brief The guest's tick (its input waits for it) and the roots it asked for, as legacy's side settles.
	static void settle_guest() {
		for (int32_t i = 0; i < 4; ++i) {
			UI* const ui = getCurrentUI();
			if (ne::shell_drawn(ui)) {
				(void)ui->timerCallback();
			}
			deluge::gui::shell_host::dispatchRootViewOpens();
			if (getCurrentUI() == ui) {
				break;
			}
		}
	}

	/// @brief The owned LEDs the shell left lit on the fake board, a blink the scene declares marked as one.
	[[nodiscard]] std::string scene_owned_leds() const {
		const std::string state = fake_.state();
		const auto& by_button = deluge::ui::scenes::deluge_profile().led_by_button;
		// The LEDs the scene declares blinking, which the surface shows lit or dark by the blink's phase.
		deluge::ui::widgets::core::LedFrame declared;
		declared.begin(0);
		scene().leds(declared);
		const auto blinking = [&](ButtonId b) {
			using Kind = deluge::ui::widgets::core::LedState::Kind;
			return std::ranges::any_of(declared.entries(), [&](const auto& entry) {
				return entry.first == static_cast<deluge::ui::widgets::core::LedId>(b)
				       && (entry.second.kind == Kind::Blink || entry.second.kind == Kind::Shared);
			});
		};
		return owned_leds([&](ButtonId b) -> char {
			if (blinking(b)) {
				return '*';
			}
			const auto i = static_cast<size_t>(b);
			if (i >= by_button.size() || by_button[i] < 0) {
				return 0;
			}
			return state.find(std::format("led {} on\n", by_button[i])) != std::string::npos ? '1' : 0;
		});
	}

	[[nodiscard]] deluge::ui::shell::UiContext ui_context(uint32_t at_ms) const {
		return deluge::ui::shell::UiContext{
		    lowering_->held(),    lowering_->held_pads(), lowering_->shift(), lowering_->sticky(), at_ms,
		    lowering_->profile(), lowering_.get()};
	}

	/// @brief The popups @p r raises put up in the side's popup shell by the rule the shell applies to the router's.
	void hold_popups(const deluge::ui::shell::Result& r, uint32_t at_ms) {
		for (const deluge::ui::shell::Action& a : r.actions) {
			if (a.kind != deluge::ui::shell::Action::Kind::Popup || a.popup_string == 0) {
				continue;
			}
			const bool popup_up = std::ranges::any_of(popup_shell_.stack().scenes(), [](const auto* scene) {
				return scene->kind() == deluge::ui::shell::SceneKind::Popup;
			});
			if (!a.popup_if_free || !popup_up) {
				deluge::ui::shell::TextScratch scratch;
				const std::string_view text =
				    deluge::ui::scenes::deluge_profile().text_or_digits(a.popup_string, scratch);
				popup_shell_.notices().show_popup(text, a.popup_type, at_ms);
			}
		}
	}

	/// @brief The scene, then each service in the router's order until one handles @p e.
	void route(const deluge::ui::shell::UiEvent& e, uint32_t at_ms) {
		const deluge::ui::shell::UiContext ctx = ui_context(at_ms);
		const deluge::ui::shell::Result r = scene().handle(e, ctx);
		popups_.take(r);
		hold_popups(r, at_ms);
		if (r.handled) {
			return;
		}
		for (deluge::ui::shell::Service* service : {static_cast<deluge::ui::shell::Service*>(&*services_->knobs),
		                                            static_cast<deluge::ui::shell::Service*>(&*services_->controls),
		                                            static_cast<deluge::ui::shell::Service*>(&*services_->learn)}) {
			const deluge::ui::shell::Result sr = service->handle(e, ctx);
			popups_.take(sr);
			hold_popups(sr, at_ms);
			if (sr.handled) {
				return;
			}
		}
	}

	Rig& rig_;
	deluge::ui::scenes::spec::PopupCapture& popups_;
	AskedLeaves asked_;
	deluge::ui::scenes::bind::Ports ports_{};
	/// Whether the scene stands as the root view: it opens again when the view comes back.
	bool scene_live_ = false;
	/// Whether a step the scene took left the view with no request from it.
	bool unasked_exit_ = false;
	deluge::ui::shell::SceneRegistry reg_ = deluge::ui::scenes::scene_registry();
	::uitest::FakeSurfaceSet fake_;
	deluge::ui::shell::Shell shell_;
	/// The popups the scene and the services raise, held and taken down by the shell's own rule; never drawn.
	::uitest::FakeSurfaceSet popup_fake_{deluge::ui::shell::kDelugeBoard, deluge::ui::scenes::deluge_profile()};
	deluge::ui::shell::Shell popup_shell_{
	    popup_fake_, deluge::ui::scenes::deluge_profile(), reg_, deluge::ui::shell::Services{},
	    deluge::ui::shell::ShellConfig{.frame_ms = deluge::ui::shell::kGraphicsRoutineMs}};
	SidePopupFacts popup_facts_;
	std::unique_ptr<deluge::ui::shell::InputLowering> lowering_;
	std::optional<deluge::ui::scenes::spec::RealServices> services_;
	uint32_t epoch_ms_ = 0;
	uint32_t base_samples_ = 0;
	/// The runtime shell's screensaver idle time as this side found it.
	uint32_t idle_ms_ = deluge::gui::ui::shellRuntime().shell().screensaver_idle_ms();
};

} // namespace deluge::ui::test::automation
