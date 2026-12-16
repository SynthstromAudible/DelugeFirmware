#pragma once
/// @file
/// @brief The instrument clip view's differential rig: the clip note rig's songs plus a kit of sixteen rows, the
///        clip view's own state in each frame's model, and the notes a case recorded.
///
/// A frame's model is the clip note rig's (`clip_note::LiveSide`: the song, the views' press and audition state, the
/// repaint digest, the LEDs), then the clip view's state (`view_digest`: scroll, scale mode, root and scale, each row's
/// colour offset and kit row), then the notes the case has added to the clip so far (`note_log`), exact to the tick.

#include "base/notify/dirty_set.h"
#include "definitions_cxx.hpp"
#include "gui/ui/ui.h"
#include "model/action/action_logger.h"
#include "model/edits/edit.h"
#include "model/edits/instance_edits.h"
#include "model/edits/reversible_edit.h"
#include "project/topology/ids.h"
#include "support/clip_note_rig.h"
#include "support/differential/differential.h"
#include "support/mocks/fake_surfaces.h"
#include "support/note_edit_rig.h"
#include "support/popup_capture.h"
#include "support/real_services.h"
#include "support/session_rig.h"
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
#include <iterator>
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
	                              clip->inScaleMode ? 1 : 0, key.root, key.mode.bits());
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

/// @brief `compared_digest` with the scene's holds and collapse at @p now_ms read as the UI modes legacy enters for
///        them (`note_edit::clip_scene_ui_mode`).
[[nodiscard]] inline std::string scene_compared_digest(const std::vector<NoteKey>& start, uint32_t now_ms) {
	const uint32_t mode = currentUIMode;
	currentUIMode = ne::clip_scene_ui_mode(now_ms);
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

/// @brief `instrumentClipView`, the scene as the firmware hosts a root: the live views
///        (`clip_note::LiveSide`) with the clip opened on the scene's root view on the firmware's shell, each step
///        through legacy's hooks to the current UI, each frame the shell's, the model `compared_digest`.
class ShimSide final : public diff::Side {
public:
	ShimSide(ne::Rig& rig, RunPopups& popups) : inner_(rig), popups_(popups) {}
	~ShimSide() override {
		// The run's capture goes first: it was made over the captures the sides hold inside, which outlive it.
		popups_.capture.reset();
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
		// firmware's own.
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
		out.model = scene_compared_digest(start_, deluge::gui::ui::shellRuntime().nowMs());
		out.popups = popups_.take();
		return out;
	}

	/// @brief Keep the pads of a frame taken under a UI open over the clip, as the frozen frames keep them.
	void keep_pads_under_ui() { keep_pads_under_ui_ = true; }

private:
	cn::LiveSide inner_;
	RunPopups& popups_;
	std::vector<NoteKey> start_;
	bool keep_pads_under_ui_ = false;
};

} // namespace deluge::ui::test::instrument_clip
