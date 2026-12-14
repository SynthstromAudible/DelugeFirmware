#pragma once
/// @file
/// @brief The instrument clip view's differential rig: the clip note rig's songs plus a kit of sixteen rows, the
///        clip view's own state in each frame's model, and the notes a case recorded.
///
/// A frame's model is the clip note rig's (`clip_note::LiveSide`: the song, the views' press and audition state, the
/// repaint digest, the LEDs), then the clip view's state (`view_digest`: scroll, scale mode, root and scale, each row's
/// colour offset and kit row), then the notes the case has added to the clip so far (`note_log`), exact to the tick.

#include "support/clip_note_rig.h"
#include "support/differential/differential.h"
#include "support/mocks/fake_surfaces.h"
#include "support/note_edit_rig.h"
#include "support/popup_capture.h"
#include "support/real_services.h"
#include "support/song_fixture.h"

#include "gui/ui/root_knobs.h"
#include "gui/ui/shell_guest_services.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_note_mode.h"
#include "gui/ui/shell_runtime.h"
#include "gui/views/instrument_clip_root.h"
#include "hid/led/pad_leds.h"
#include "model/edits/clip_address_for.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/registry.h"
#include "ui/shell/input_lowering.h"
#include "ui/shell/shell.h"

#include "model/clip/instrument_clip.h"
#include "model/instrument/kit.h"
#include "model/note/note_row.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "processing/sound/sound_drum.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace deluge::ui::test::instrument_clip {

namespace diff = deluge::ui::test::differential;
namespace ne = deluge::ui::test::note_edit;
namespace cn = deluge::ui::test::clip_note;
namespace spec = deluge::ui::scenes::spec;

/// @brief Which song a case plays on: the clip note rig's synth, kit, kit under AFFECT ENTIRE, MIDI and CV clips; its
///        scale-mode clip with an accidental row (`SCALE_ACCIDENTALS`); and a kit of sixteen rows, for scrolls and
///        drags past the screen (`KIT_SIXTEEN_ROWS`); the synth with the session in its grid layout (`SESSION_GRID`),
///        and the synth entered from the arranger, arranged at its start (`ARRANGED`), for SESSION's way out.
enum class SongKind : uint8_t {
	SYNTH,
	KIT,
	KIT_AFFECT_ENTIRE,
	MIDI,
	CV,
	SCALE_ACCIDENTALS,
	KIT_SIXTEEN_ROWS,
	SESSION_GRID,
	ARRANGED
};

/// @brief How many drums `KIT_SIXTEEN_ROWS` has.
inline constexpr int32_t kSixteenRows = 16;

/// @brief The clip note rig's kind @p k is made from.
[[nodiscard]] constexpr cn::SongKind clip_note_kind(SongKind k) {
	switch (k) {
	case SongKind::KIT:
	case SongKind::KIT_SIXTEEN_ROWS:
		return cn::SongKind::KIT;
	case SongKind::KIT_AFFECT_ENTIRE:
		return cn::SongKind::KIT_AFFECT_ENTIRE;
	case SongKind::MIDI:
		return cn::SongKind::MIDI;
	case SongKind::CV:
		return cn::SongKind::CV;
	case SongKind::SCALE_ACCIDENTALS:
		return cn::SongKind::SCALE_SYNTH;
	case SongKind::SYNTH:
	case SongKind::SESSION_GRID:
	case SongKind::ARRANGED:
		return cn::SongKind::SYNTH;
	}
	return cn::SongKind::SYNTH;
}

/// @brief The sixteen-row kit: the rig's three drums and thirteen more, each with a note at square @c (row % 4) so
///        the rows off screen hold notes too.
inline void prepare_kit_sixteen_rows() {
	auto* clip = static_cast<InstrumentClip*>(currentSong->getCurrentClip());
	spec::SongFixture f{.song = currentSong, .clip = clip, .instrument = static_cast<Instrument*>(clip->output)};
	Drum* const first_selected = static_cast<Kit*>(clip->output)->selected_drum();
	const int32_t square = static_cast<int32_t>(currentSong->persistentView.xZoom[NAVIGATION_CLIP]);
	for (int32_t i = std::ssize(clip->noteRows); i < kSixteenRows; ++i) {
		Drum* const drum = spec::add_drum<SoundDrum>(f);
		int32_t index = 0;
		NoteRow* const row = clip->getNoteRowForDrum(drum, &index);
		if (const auto at = row->notes.insertSorted((i % 4) * square); at.has_value()) {
			row->notes[*at].setLength(square);
			row->notes[*at].setVelocity(static_cast<uint8_t>(40 + i));
		}
	}
	static_cast<Kit*>(clip->output)->select_drum(first_selected);
	actionLogger.deleteAllLogs();
}

/// @brief The session laid out as its grid.
inline void prepare_session_grid() {
	currentSong->persistentView.sessionLayout = SessionLayoutType::SessionLayoutTypeGrid;
}

/// @brief The clip arranged at the arrangement's start and entered from there, as the arranger's press into it leaves
///        the song.
inline void prepare_arranged() {
	auto* clip = static_cast<InstrumentClip*>(currentSong->getCurrentClip());
	const deluge::project::TrackId track{clip->output->id().value_or(0)};
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	deluge::edits::AddInstance add{
	    track, {.clip = deluge::project::ClipId{clip->id()}, .pos = 0, .length = clip->loopLength()}};
	(void)deluge::edits::apply(ctx, add, nullptr);
	actionLogger.deleteAllLogs();
	currentSong->persistentView.lastClipInstanceEnteredStartPos = 0;
}

/// @brief What @p k runs on the fresh song before a case begins, if anything.
[[nodiscard]] constexpr cn::Preparation preparation(SongKind k) {
	switch (k) {
	case SongKind::KIT_SIXTEEN_ROWS:
		return prepare_kit_sixteen_rows;
	case SongKind::SESSION_GRID:
		return prepare_session_grid;
	case SongKind::ARRANGED:
		return prepare_arranged;
	default:
		return cn::kind_preparation(clip_note_kind(k));
	}
}

/// @brief Set @p rig up for a run on @p k: its song, the clip view first, the quantize feature on (main's default).
inline void configure(ne::Rig& rig, SongKind k, bool playing) {
	rig.kind = cn::base_kind(clip_note_kind(k));
	rig.start = ne::Start::CLIP;
	rig.opens_in = ne::ClipOpensIn::INSTRUMENT_CLIP;
	rig.prepare = preparation(k);
	rig.playing = playing;
	rig.record_store = false;
	rig.tempo_button_arm = true;
	runtimeFeatureSettings.set(RuntimeFeatureSettingType::Quantize,
	                           static_cast<uint32_t>(RuntimeFeatureStateToggle::On));
}

/// @brief The clip view's own state: the current instrument clip's yScroll, scale mode, the song's root and scale, and
///        for each row its pitch (or kit row id) and colour offset, in row order.
[[nodiscard]] inline std::string view_digest() {
	Clip* const current = currentSong->getCurrentClip();
	if (current == nullptr || current->type != ClipType::INSTRUMENT) {
		return "view -";
	}
	auto* clip = static_cast<InstrumentClip*>(current);
	const auto& key = currentSong->project.scale.key;
	std::string out = std::format("view yscroll={} scale={} root={} mode={:#x} rows=", clip->yScroll,
	                              clip->inScaleMode ? 1 : 0, key.rootNote, key.modeNotes.toBits());
	for (NoteRow& row : clip->noteRows) {
		const std::string id =
		    row.drum != nullptr && row.drum->id() ? std::format("k{}", *row.drum->id()) : std::format("y{}", row.y());
		out += std::format("{}:{} ", id, row.getColourOffset(clip));
	}
	return out;
}

/// @brief One note of the current clip: its row (pitch or kit row id), position, length and velocity.
using NoteKey = std::tuple<int32_t, int32_t, int32_t, int32_t>;

/// @brief Every note of the current instrument clip, sorted.
[[nodiscard]] inline std::vector<NoteKey> clip_notes() {
	std::vector<NoteKey> out;
	Clip* const current = currentSong->getCurrentClip();
	if (current == nullptr || current->type != ClipType::INSTRUMENT) {
		return out;
	}
	for (NoteRow& row : static_cast<InstrumentClip*>(current)->noteRows) {
		const int32_t id =
		    row.drum != nullptr && row.drum->id() ? 10000 + static_cast<int32_t>(*row.drum->id()) : row.y();
		for (Note& note : row.notes) {
			out.emplace_back(id, note.pos, note.getLength(), note.getVelocity());
		}
	}
	std::ranges::sort(out);
	return out;
}

/// @brief The notes in @p now that @p start did not hold, one `row pos length velocity` a line (a kit row as
///        10000 plus its id).
[[nodiscard]] inline std::string note_log(const std::vector<NoteKey>& start, const std::vector<NoteKey>& now) {
	std::vector<NoteKey> added;
	std::ranges::set_difference(now, start, std::back_inserter(added));
	std::string out = "notes added:";
	for (const auto& [row, pos, length, velocity] : added) {
		out += std::format("\n{} {} {} {}", row, pos, length, velocity);
	}
	return out;
}

/// @brief The model both sides of a compared case are read on, from the live song: the note-editing state
///        (`note_edit::ui_digest`), the clip view's state, the undo log's depth and the notes the case added. The
///        repaint digest and the LEDs are legacy's own mechanisms and stay out.
[[nodiscard]] inline std::string compared_digest(const std::vector<NoteKey>& start) {
	return ne::ui_digest() + " | " + view_digest() + std::format(" undo={}", ne::undo_steps()) + "\n"
	       + note_log(start, clip_notes());
}

/// @brief `compared_digest` with the global controls' SAVE and LOAD holds, @p learn's learn, the scene's SESSION
///        hold and its row collapse at @p now_ms read as the UI modes legacy enters for them: the scene leaves the
///        holds and the learn to the services and draws the collapse itself, setting no legacy mode.
[[nodiscard]] inline std::string scene_compared_digest(const std::vector<NoteKey>& start,
                                                       const deluge::ui::scenes::services::GlobalControls& controls,
                                                       const deluge::ui::scenes::services::MidiLearn& learn,
                                                       uint32_t now_ms) {
	const auto& scene = deluge::ui::scenes::instrument_clip::instrument_clip_scene();
	const uint32_t mode = currentUIMode;
	if (mode == UI_MODE_NONE && controls.holding_save()) {
		currentUIMode = UI_MODE_HOLDING_SAVE_BUTTON;
	}
	else if (mode == UI_MODE_NONE && controls.holding_load()) {
		currentUIMode = UI_MODE_HOLDING_LOAD_BUTTON;
	}
	else if (mode == UI_MODE_NONE && learn.active()) {
		currentUIMode = UI_MODE_MIDI_LEARN;
	}
	else if (mode == UI_MODE_NONE && scene.session_held()) {
		currentUIMode = UI_MODE_HOLDING_SONG_BUTTON;
	}
	else if (mode == UI_MODE_NONE && scene.collapsing(now_ms)) {
		currentUIMode = UI_MODE_NOTEROWS_EXPANDING_OR_COLLAPSING;
	}
	std::string out = compared_digest(start);
	currentUIMode = mode;
	return out;
}

/// @brief The popups of a compared case's run, one capture both sides read: each side's `enter` makes it afresh, so
///        it is the capture in force (the newest) for that side's whole run, whatever captures the sides hold inside.
struct RunPopups {
	std::optional<spec::PopupCapture> capture;
	void begin() {
		capture.reset();
		capture.emplace();
	}
	/// @brief The popups since the last take, as a frame holds them.
	[[nodiscard]] std::string take() {
		if (!capture) {
			return {};
		}
		std::string out = diff::popups_text(capture->events());
		capture->clear();
		return out;
	}
};

/// @brief The live legacy instrument clip view (`clip_note::LiveSide`), each frame's model carrying the clip view's
///        state and the notes the case added; with @p compared, the model is `compared_digest` alone and the popups
///        the run's shared capture's, as a case run against the scene reads them.
/// @brief A frame taken while a UI is open over the clip (a browser, a menu), or another root is (the keyboard, the
///        automation view): its screen is that UI's on both sides, which its own specs compare, as the session
///        rig's are.
inline void blank_ui_over_view(diff::Frame& out, bool scene_over) {
	if (scene_over || getCurrentUI() != getRootUI() || !instrumentClipIs(getRootUI())
	    || deluge::gui::ui::shellRuntime().shell().stack().has_input_scene_above_root()) {
		out.oled = session::kUiOverView;
		out.pads = {};
	}
	// A pad animation (SESSION's collapse, an implode) owns the pads, as legacy's renderMainPads then draws nothing
	if (isUIModeActive(UI_MODE_INSTRUMENT_CLIP_COLLAPSING) || isUIModeActive(UI_MODE_IMPLODE_ANIMATION)) {
		out.pads = {};
	}
}

class LegacySide final : public diff::Side {
public:
	explicit LegacySide(ne::Rig& rig, RunPopups* compared = nullptr) : inner_(rig), compared_(compared) {}

	void enter() override {
		// Legacy's view hosts the clip, whichever side ran before, and takes the menu's note-mode calls.
		instrumentClipHostOn(nullptr);
		deluge::gui::ui::setNoteModeLegacyCalls(nullptr);
		inner_.enter();
		start_ = clip_notes();
		if (compared_ != nullptr) {
			compared_->begin();
		}
	}

	void feed(const diff::Step& s, uint32_t at_ms) override { inner_.feed(s, at_ms); }

	[[nodiscard]] diff::Frame frame(uint32_t at_ms) override {
		if (compared_ != nullptr && getRootUI() != nullptr) {
			// The main loop runs the root's graphics routine before it renders (its tick squares); the clock is
			// brought to the frame's time first.
			inner_.feed(diff::Step::turn(ne::kIdle, 0), at_ms);
			getRootUI()->graphicsRoutine();
		}
		diff::Frame out = inner_.frame(at_ms);
		const auto pads = out.pads;
		blank_ui_over_view(out, false);
		if (keep_pads_under_ui_) {
			out.pads = pads;
		}
		if (compared_ != nullptr) {
			out.model = compared_digest(start_);
			out.popups = compared_->take();
		}
		else {
			out.model += " | " + view_digest() + "\n" + note_log(start_, clip_notes());
		}
		return out;
	}

	/// @brief Keep the pads of a frame taken under a UI open over the clip (the note editors' grid), which a case run
	///        against the scene leaves out.
	void keep_pads_under_ui() { keep_pads_under_ui_ = true; }

private:
	cn::LiveSide inner_;
	RunPopups* compared_;
	std::vector<NoteKey> start_;
	bool keep_pads_under_ui_ = false;
};

/// @brief `InstrumentClipScene` on a shell of its own over fake surfaces, on the host's ports: the case's song set up
///        and its clock run as legacy's side runs them (`clip_note::LiveSide`, whose own frames are dropped), each
///        step routed to the scene, each frame read off the fake surfaces with the model `compared_digest`.
class SceneSide final : public diff::Side {
public:
	SceneSide(ne::Rig& rig, RunPopups& popups)
	    : inner_(rig), popups_(popups), fake_(deluge::ui::shell::kDelugeBoard, deluge::ui::scenes::deluge_profile()),
	      shell_(fake_, deluge::ui::scenes::deluge_profile(), reg_, deluge::ui::shell::Services{},
	             deluge::ui::shell::ShellConfig{.frame_ms = deluge::ui::shell::kGraphicsRoutineMs}) {
		ports_ = deluge::gui::shell_host::host_ports();
		scene().set_ports(&ports_);
	}
	~SceneSide() override {
		deluge::gui::ui::setNoteModeLegacyCalls(nullptr);
		note_mode_side_ = nullptr;
		// The run's capture goes first: it was made over the captures the sides hold inside, which outlive it.
		popups_.capture.reset();
		shell_.set_services({});
		while (shell_.stack().depth() > 0) {
			shell_.stack().pop(deluge::ui::shell::SceneKind::Null);
		}
		deluge::gui::ui::wireShellGuestServices();
		scene().reset();
	}
	SceneSide(const SceneSide&) = delete;
	SceneSide& operator=(const SceneSide&) = delete;

	void enter() override {
		// The menu's note-mode calls reach this side's scene, as the firmware's root view hands them to its scene
		note_mode_side_ = this;
		deluge::gui::ui::setNoteModeLegacyCalls(&kSceneNoteModeCalls);
		inner_.enter();
		start_ = clip_notes();
		while (shell_.stack().depth() > 0) {
			shell_.stack().pop(deluge::ui::shell::SceneKind::Null);
		}
		lowering_ = std::make_unique<deluge::ui::shell::InputLowering>(deluge::ui::scenes::deluge_profile(),
		                                                               deluge::ui::shell::LoweringConfig{});
		services_.emplace();
		learn_was_active_ = false;
		services_->song = currentSong;
		// The knobs pointed at the clip, as the firmware's guest seeds them: a mod button then shows its page
		services_->mod_target = currentSong->getCurrentClip();
		services_->installer()(shell_);
		deluge::base::notify::Notice n;
		while (deluge::base::notify::notices().pop(n)) {}
		epoch_ms_ += deluge::ui::test::session::kGapBetweenCasesMs;
		scene().set_learn(&*services_->learn);
		scene().set_controls(&*services_->controls);
		scene().reset();
		Clip* const clip = currentSong->getCurrentClip();
		scene().open(clip != nullptr ? deluge::edits::clipAddressFor(*clip) : std::nullopt, &currentSong->project);
		shell_.init(deluge::ui::shell::SceneId{deluge::ui::scenes::instrument_clip::kInstrumentClipSceneKind, 0});
		shell_.tick(epoch_ms_);
		popups_.begin();
	}

	void feed(const diff::Step& s, uint32_t case_ms) override {
		step_ms_ = epoch_ms_ + case_ms;
		// The undo walk is the rig's, not an input: it undoes and redoes the song's steps as the legacy side's does
		if (s.kind == diff::Step::Kind::Encoder && s.encoder == ne::kIdle && s.detents != 0) {
			inner_.feed(s, case_ms);
			return;
		}
		// A legacy UI the host opened over the clip (a pattern browser), or a root the scene left for (the keyboard),
		// is the current UI: it takes the step
		if (!scene_in_front()) {
			// The shell's lowering still sees the button, as the device's sees every one: the scene's held set
			// stays true, though the event is the UI's in front
			if (s.kind == diff::Step::Kind::Button && lowering_ != nullptr) {
				const uint32_t at_ms = epoch_ms_ + case_ms;
				lowering_->begin_tick(at_ms);
				const auto [x, y] = deluge::ui::test::session::matrix_xy(s.button);
				lowering_->on_board_event(
				    DelugeInputEvent{DELUGE_EVENT_BUTTON, x, y, static_cast<int16_t>(s.down ? 255 : 0)}, at_ms);
				deluge::ui::shell::UiEvent e{deluge::ui::shell::UiEvent::Kind::AllReleased};
				while (lowering_->next(e)) {}
				lowering_->end_tick(at_ms);
			}
			inner_.feed(s, case_ms);
			return;
		}
		// The clock as legacy's side runs it; the step itself is the scene's.
		inner_.feed(diff::Step::turn(ne::kIdle, 0), case_ms);
		const uint32_t at_ms = epoch_ms_ + case_ms;
		lowering_->begin_tick(at_ms);
		using deluge::ui::shell::UiEvent;
		switch (s.kind) {
		case diff::Step::Kind::Button: {
			// The hardware state the host's legacy code reads, set before the shell runs as on the device.
			deluge::ui::test::session::legacy_hold(s.button, s.down);
			const auto [x, y] = deluge::ui::test::session::matrix_xy(s.button);
			lowering_->on_board_event(
			    DelugeInputEvent{DELUGE_EVENT_BUTTON, x, y, static_cast<int16_t>(s.down ? 255 : 0)}, at_ms);
			UiEvent e{UiEvent::Kind::AllReleased};
			while (lowering_->next(e)) {
				route(e, at_ms);
			}
			break;
		}
		case diff::Step::Kind::Pad:
			// The live path: the pad reaches the scene at the press, the matrix's state set first as on the device.
			matrixDriver.padStates[s.x][s.y] = s.down;
			lowering_->note_live_pad(s.x, s.y, s.down ? 64 : 0);
			route(UiEvent{.kind = UiEvent::Kind::Pad,
			              .x = s.x,
			              .y = s.y,
			              .velocity = static_cast<uint8_t>(s.down ? 64 : 0),
			              .on = s.down},
			      at_ms);
			break;
		case diff::Step::Kind::Encoder:
			if (s.encoder != ne::kIdle) {
				route(UiEvent{.kind = UiEvent::Kind::Encoder, .encoder = s.encoder, .delta = s.detents}, at_ms);
			}
			break;
		}
		// The scene's learn in legacy's mode and view, as the shell's learn is mirrored there: the host's legacy code
		// reads both (the shortcut pads swallow a press in learn; the sidebar shows a held learn pad)
		deluge::gui::ui::mirrorLearnUiMode(services_->learn->active(), learn_was_active_);
		lowering_->end_tick(at_ms);
		// The scene's notices go to legacy's display, as the shell root view leaves them (`notify_drain`): a popup
		// they show replaces the one up, which the tempo encoder reads
		showQueuedNotices();
		// A root the step asked for opens now, as legacy's button arm opens it
		deluge::gui::shell_host::dispatchRootViewOpens();
		// A scroll or zoom slide ends at once: the legacy side's frames are drawn settled
		scene().finish_slides();
	}

	[[nodiscard]] diff::Frame frame(uint32_t at_ms) override {
		(void)inner_.frame(at_ms);
		shell_.boot();
		shell_.tick(epoch_ms_ + at_ms);
		// A slide a model change asked for (an undo's navigation) ends at once too, the pads drawn settled
		if (scene().sliding()) {
			scene().finish_slides();
			deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
			shell_.tick(epoch_ms_ + at_ms);
		}
		if (getRootUI() != &instrumentClipRootView()) {
			// The scene left for another root: its frame is that root's, blanked on both sides
			diff::Frame away = inner_.frame(at_ms);
			blank_ui_over_view(away, false);
			away.model = scene_digest(at_ms);
			away.popups = popups_.take();
			return away;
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
		const auto pads = out.pads;
		blank_ui_over_view(out, shell_.stack().has_input_scene_above_root());
		if (keep_pads_under_ui_) {
			out.pads = pads;
			// The UI open over the clip greys the pads it names on their way to the hardware, as legacy's frames read
			// them; that UI is on the shared shell, not this side's
			if (getCurrentUI() != getRootUI()) {
				for (size_t y = 0; y < diff::Mask::kRows; ++y) {
					for (size_t x = 0; x < diff::Mask::kColumns; ++x) {
						diff::Frame::Rgb& c = out.pads[y][x];
						const RGB grey = PadLEDs::prepareColour(static_cast<int32_t>(x), static_cast<int32_t>(y),
						                                        RGB{.r = c.r, .g = c.g, .b = c.b});
						c = {grey.r, grey.g, grey.b};
					}
				}
			}
		}
		out.model = scene_digest(at_ms);
		out.popups = popups_.take();
		return out;
	}

	/// @brief Keep the pads of a frame taken under a UI open over the clip (the note editors' grid), as
	///        `LegacySide::keep_pads_under_ui` keeps legacy's.
	void keep_pads_under_ui() { keep_pads_under_ui_ = true; }

	/// @brief `scene_compared_digest` over this side's services, at the case's time @p at_ms.
	[[nodiscard]] std::string scene_digest(uint32_t at_ms) {
		return scene_compared_digest(start_, *services_->controls, *services_->learn, epoch_ms_ + at_ms);
	}

private:
	bool keep_pads_under_ui_ = false;
	/// @return Whether the scene takes the input: the instrument clip view is the root, with nothing over it (no legacy
	///         UI, no guest the shared shell holds over it, such as a menu a shortcut opened) and no pad animation
	///         (SESSION's collapse) running from it, during which legacy takes no arm.
	[[nodiscard]] static bool scene_in_front() {
		return getRootUI() == &instrumentClipRootView() && getCurrentUI() == getRootUI()
		       && !deluge::gui::ui::shellRuntime().shell().stack().has_input_scene_above_root()
		       && !isUIModeActive(UI_MODE_INSTRUMENT_CLIP_COLLAPSING) && !isUIModeActive(UI_MODE_IMPLODE_ANIMATION)
		       && !isUIModeActive(UI_MODE_EXPLODE_ANIMATION);
	}
	bool learn_was_active_ = false; ///< the scene's learn as legacy's mode last mirrored it
	[[nodiscard]] static deluge::ui::scenes::instrument_clip::InstrumentClipScene& scene() {
		return deluge::ui::scenes::instrument_clip::instrument_clip_scene();
	}
	/// @brief The scene, then each service in the router's order until one handles @p e.
	/// @brief A scene @p r pushes (the settings menu SHIFT + SELECT opens) goes on the shared shell, over the legacy
	///        root, as the host's controls push it: the host's guest then takes the input under it, as on legacy's
	///        side.
	static void push_shared(const deluge::ui::shell::Result& r) {
		for (const deluge::ui::shell::Action& action : r.actions) {
			if (action.kind == deluge::ui::shell::Action::Kind::Push) {
				(void)deluge::gui::ui::shellRuntime().shell().stack().push(action.id);
			}
		}
	}

	/// The side the menu's note-mode calls reach while it runs a case.
	static inline SceneSide* note_mode_side_ = nullptr;
	/// @brief @p e handed to the scene alone, from the menu over it (`Shell::route_to_root`'s path): a button or pad
	///        recorded held first. @return Whether the scene took it.
	bool route_to_scene(const deluge::ui::shell::UiEvent& e) {
		using deluge::ui::shell::UiEvent;
		if (e.kind == UiEvent::Kind::Button) {
			lowering_->note_routed_button(e.button, e.on, step_ms_);
		}
		else if (e.kind == UiEvent::Kind::Pad) {
			lowering_->note_live_pad(e.x, e.y, e.velocity);
		}
		const deluge::ui::shell::UiContext ctx{
		    lowering_->held(), lowering_->held_pads(), lowering_->shift(), lowering_->sticky(),
		    step_ms_,          lowering_->profile(),   lowering_.get()};
		scene().set_learn(&*services_->learn);
		scene().set_controls(&*services_->controls);
		const deluge::ui::shell::Result r = scene().handle(e, ctx);
		popups_.capture->take(r);
		push_shared(r);
		deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
		deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
		return r.handled;
	}
	/// @return The profile's button for @p b.
	[[nodiscard]] deluge::ui::shell::ButtonId button_id(deluge::hid::Button b) const {
		const Cartesian xy = deluge::hid::button::toXY(b);
		const deluge::ui::shell::BoardProfile& p = lowering_->profile();
		const auto i = static_cast<size_t>(xy.y) * p.button_cols + static_cast<size_t>(xy.x);
		return i < p.button_by_matrix.size() ? p.button_by_matrix[i] : deluge::ui::shell::ButtonId::None;
	}
	static deluge::ui::shell::UiEvent turn_event(deluge::ui::widgets::core::EncoderRole role, int32_t offset) {
		return {.kind = deluge::ui::shell::UiEvent::Kind::Encoder,
		        .encoder = role,
		        .delta = static_cast<int8_t>(std::clamp<int32_t>(offset, -127, 127))};
	}
	static deluge::ui::shell::UiEvent pad_event(int32_t x, int32_t y, int32_t velocity) {
		return {.kind = deluge::ui::shell::UiEvent::Kind::Pad,
		        .x = static_cast<uint8_t>(x),
		        .y = static_cast<uint8_t>(y),
		        .velocity = static_cast<uint8_t>(std::clamp<int32_t>(velocity, 0, 127)),
		        .on = velocity != 0};
	}
	static ActionResult note_mode_button(deluge::hid::Button b, bool on) {
		SceneSide& side = *note_mode_side_;
		return side.route_to_scene(
		           {.kind = deluge::ui::shell::UiEvent::Kind::Button, .on = on, .button = side.button_id(b)})
		           ? ActionResult::DEALT_WITH
		           : ActionResult::NOT_DEALT_WITH;
	}
	static ActionResult note_mode_turn(deluge::ui::widgets::core::EncoderRole role, int32_t offset) {
		(void)note_mode_side_->route_to_scene(turn_event(role, offset));
		return ActionResult::DEALT_WITH;
	}
	static void note_mode_pad(int32_t x, int32_t y, int32_t velocity) {
		(void)note_mode_side_->route_to_scene(pad_event(x, y, velocity));
	}
	static bool note_mode_row_pad(int32_t x, int32_t y, int32_t velocity) {
		note_mode_pad(x, y, velocity);
		return true;
	}
	/// The menu's note-mode calls while this side runs: its scene's, through `route_to_scene`, as the firmware's
	/// `instrumentClip*` root functions hand them to a hosted scene.
	static constexpr deluge::gui::ui::NoteModeLegacyCalls kSceneNoteModeCalls{
	    .noteEditorButton = note_mode_button,
	    .noteRowEditorButton = note_mode_button,
	    .noteEditorHorizontal =
	        [](int32_t offset) { return note_mode_turn(deluge::ui::widgets::core::EncoderRole::Horizontal, offset); },
	    .noteRowEditorHorizontal =
	        [](int32_t offset) { return note_mode_turn(deluge::ui::widgets::core::EncoderRole::Horizontal, offset); },
	    .noteEditorVertical =
	        [](int32_t offset) { return note_mode_turn(deluge::ui::widgets::core::EncoderRole::Vertical, offset); },
	    .noteRowEditorVertical =
	        [](int32_t offset) { return note_mode_turn(deluge::ui::widgets::core::EncoderRole::Vertical, offset); },
	    .noteEditorEditPad = note_mode_pad,
	    .noteRowEditorPad = note_mode_row_pad,
	    .exitNoteEditor =
	        [] {
		        scene().note_editor_closed();
		        deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
	        },
	    .exitNoteRowEditor =
	        [] {
		        scene().note_row_editor_closed();
		        deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
	        },
	};
	uint32_t step_ms_ = 0; ///< the step being fed, on this side's shell's clock

	void route(const deluge::ui::shell::UiEvent& e, uint32_t at_ms) {
		const deluge::ui::shell::UiContext ctx{
		    lowering_->held(),    lowering_->held_pads(), lowering_->shift(), lowering_->sticky(), at_ms,
		    lowering_->profile(), lowering_.get()};
		// The firmware's wiring (`wireShellGuestServices`, which a UI's close runs) seats the firmware's services on
		// the scene; on this side's shell it reads this side's.
		scene().set_learn(&*services_->learn);
		scene().set_controls(&*services_->controls);
		const deluge::ui::shell::Result r = scene().handle(e, ctx);
		popups_.capture->take(r);
		push_shared(r);
		if (r.handled) {
			return;
		}
		// A gold turn the scene leaves is the root's knobs', as a hosted root view's base `UI::modEncoderAction` hands
		// it
		if (e.kind == deluge::ui::shell::UiEvent::Kind::Encoder
		    && (e.encoder == deluge::ui::widgets::core::EncoderRole::GoldLower
		        || e.encoder == deluge::ui::widgets::core::EncoderRole::GoldUpper)) {
			deluge::gui::ui::root_knobs::turn(e.encoder == deluge::ui::widgets::core::EncoderRole::GoldUpper ? 1 : 0,
			                                  e.delta);
			return;
		}
		for (deluge::ui::shell::Service* service : {static_cast<deluge::ui::shell::Service*>(&*services_->knobs),
		                                            static_cast<deluge::ui::shell::Service*>(&*services_->controls),
		                                            static_cast<deluge::ui::shell::Service*>(&*services_->learn)}) {
			const deluge::ui::shell::Result sr = service->handle(e, ctx);
			popups_.capture->take(sr);
			push_shared(sr);
			if (sr.handled) {
				return;
			}
		}
		// A tempo turn no scene takes is the tempo's, as `ShellHostUI::tempoEncoderAction` leaves it to `tempoTurned`
		if (e.kind == deluge::ui::shell::UiEvent::Kind::Encoder
		    && e.encoder == deluge::ui::widgets::core::EncoderRole::Tempo) {
			playbackHandler.tempoEncoderAction(e.delta, Buttons::isButtonPressed(deluge::hid::button::TEMPO_ENC),
			                                   Buttons::isShiftButtonPressed());
		}
	}

	cn::LiveSide inner_;
	std::vector<NoteKey> start_;
	RunPopups& popups_;
	deluge::ui::scenes::bind::Ports ports_{};
	deluge::ui::shell::SceneRegistry reg_ = deluge::ui::scenes::scene_registry();
	::uitest::FakeSurfaceSet fake_;
	deluge::ui::shell::Shell shell_;
	std::unique_ptr<deluge::ui::shell::InputLowering> lowering_;
	std::optional<spec::RealServices> services_;
	uint32_t epoch_ms_ = 0;
};

/// @brief `instrumentClipRootForTest()`, the scene as the firmware hosts a root: the live views
///        (`clip_note::LiveSide`) with the clip opened on the scene's root view on the firmware's shell, each step
///        through legacy's hooks to the current UI, each frame the shell's, the model `compared_digest`.
class ShimSide final : public diff::Side {
public:
	ShimSide(ne::Rig& rig, RunPopups& popups) : inner_(rig), popups_(popups) {}
	~ShimSide() override {
		// The run's capture goes first: it was made over the captures the sides hold inside, which outlive it.
		popups_.capture.reset();
		instrumentClipHostOn(nullptr);
		nullifyUIs();
		deluge::gui::ui::shellRuntime().shell().stack().reset();
		deluge::gui::ui::shellRuntime().setRootHost(nullptr);
		// The scene as the firmware leaves it.
		deluge::gui::ui::wireShellGuestServices();
		deluge::ui::scenes::instrument_clip::instrument_clip_scene().reset();
	}
	ShimSide(const ShimSide&) = delete;
	ShimSide& operator=(const ShimSide&) = delete;

	void enter() override {
		// The case opens the clip on the scene's root view, which takes the menu's note-mode calls through the
		// firmware's own; the side run before it opened legacy's.
		instrumentClipHostOn(&instrumentClipRootForTest());
		deluge::gui::ui::setNoteModeLegacyCalls(nullptr);
		deluge::ui::scenes::instrument_clip::instrument_clip_scene().reset();
		inner_.enter();
		start_ = clip_notes();
		popups_.begin();
	}

	void feed(const diff::Step& s, uint32_t at_ms) override { inner_.feed(s, at_ms); }

	[[nodiscard]] diff::Frame frame(uint32_t at_ms) override {
		if (getRootUI() != nullptr) {
			// The main loop runs the root's graphics routine before it renders, the clock brought to the frame first.
			inner_.feed(diff::Step::turn(ne::kIdle, 0), at_ms);
			getRootUI()->graphicsRoutine();
		}
		// A row collapse draws a step on the shell's refresh; legacy's side draws one at every frame read, so the step
		// due at this read is drawn
		if (deluge::ui::scenes::instrument_clip::instrument_clip_scene().collapsing(
		        deluge::gui::ui::shellRuntime().nowMs())) {
			deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
		}
		diff::Frame out = inner_.frame(at_ms);
		// The shell took the steps on the frame's tick; a scroll or zoom slide they started (an undo's navigation among
		// them) ends at once, the frame read again settled, as the legacy side's frames are drawn
		if (auto& scene = deluge::ui::scenes::instrument_clip::instrument_clip_scene(); scene.sliding()) {
			scene.finish_slides();
			deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
			out = inner_.frame(at_ms);
		}
		const auto pads = out.pads;
		blank_ui_over_view(out, false);
		if (keep_pads_under_ui_) {
			out.pads = pads;
		}
		// The firmware's services, as the shell installed them (`wireShellGuestServices`).
		const deluge::ui::shell::Services& services = deluge::gui::ui::shellRuntime().shell().services();
		out.model = scene_compared_digest(
		    start_, *static_cast<const deluge::ui::scenes::services::GlobalControls*>(services.global_controls),
		    *static_cast<const deluge::ui::scenes::services::MidiLearn*>(services.midi_learn),
		    deluge::gui::ui::shellRuntime().nowMs());
		out.popups = popups_.take();
		return out;
	}

	/// @brief Keep the pads of a frame taken under a UI open over the clip, as `LegacySide::keep_pads_under_ui` keeps
	///        legacy's.
	void keep_pads_under_ui() { keep_pads_under_ui_ = true; }

private:
	cn::LiveSide inner_;
	RunPopups& popups_;
	std::vector<NoteKey> start_;
	bool keep_pads_under_ui_ = false;
};

} // namespace deluge::ui::test::instrument_clip
