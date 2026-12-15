#pragma once
/// @file
/// @brief The note-editing views' differential rig: a song of the case's kind with notes on three rows, the live side
///        that drives the instrument clip view and the automation view through their legacy hooks, and the digests
///        every side is compared on.
///
/// The digests read the song, the undo log and the views' public state, never a frame: each instrument clip's rows and
/// notes with every per-note and per-row parameter, the row count (so a row an editor makes shows), the undo depth and
/// the last step's type (`model_digest`); the press count, the held audition rows, the selected row, the UI mode and
/// which views are up (`ui_digest`); and the transition store's rows 0-9 (`store_digest`), which a transition case
/// records after each step. The frozen oracle carries all three as the frame's model, so a later task that moves the
/// press or audition state compares against what legacy showed.

#include "project/lane_write_scope.h"
#include "support/differential/differential.h"
#include "support/peak_seed.h"
#include "support/popup_capture.h"
#include "support/session_rig.h"
#include "support/song_fixture.h"

#include "base/notify/dirty_set.h"
#include "base/notify/notice_queue.h"
#include "gui/ui/note_edit_seam.h"
#include "gui/ui/notify_drain.h"
#include "gui/ui/pad_shortcut_blink.h"
#include "gui/ui/shell_guest_follow.h"
#include "gui/ui/shell_guest_note_session.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/note_clipboard.h"
#include "gui/ui/shell_host/scale_commands.h"
#include "gui/ui/shell_host/session_model.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/shell_host/song_clip_timeline.h"
#include "gui/ui/shell_host_ui.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/arranger_root.h"
#include "gui/views/arranger_view.h"
#include "gui/views/audio_clip_root.h"
#include "gui/views/automation_root.h"
#include "gui/views/instrument_clip_root.h"
#include "gui/views/keyboard_root.h"
#include "gui/views/session_root.h"
#include "gui/views/view.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "hid/encoder_input.h"
#include "hid/led/pad_leds.h"
#include "hid/matrix/matrix_driver.h"
#include "memory/heaps.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/instance_edits.h"
#include "model/edits/reversible_edit.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/sample/sample.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound_drum.h"
#include "project/iterance.h"
#include "project/note_probability.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/cluster/cluster.h"
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/menu/node_id.h"
#include "ui/scenes/menu/nodes/nodes.h"
#include "ui/scenes/registry.h"
#include "ui/scenes/services/global_controls.h"
#include "ui/scenes/services/midi_learn.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/scenes/session/session_scene.h"
#include "ui/shell/shell.h"
#include "ui/widgets/core/input.h"
#include "unit/ui/gfx/support/pbm.h"
#include "unit/ui/widgets/support/frames.h"
#include "util/menu_entry.h"
#include "util/sound_menu_open.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <format>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace deluge::ui::test::note_edit {

namespace diff = deluge::ui::test::differential;
namespace spec = deluge::ui::scenes::spec;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

/// @brief Which song a case plays on. Each has notes on three rows of its one instrument clip, and an audio clip after
///        it in the session for the transition cases. `KIT_AFFECT_ENTIRE` is the kit with its clip's affect-entire on;
///        `CV` drives a CV instrument.
enum class SongKind : uint8_t { SYNTH, KIT, KIT_AFFECT_ENTIRE, MIDI, CV };

/// @brief Where a case begins: in the instrument clip view, in the automation view's overview of the clip, in the
///        session (either layout), or in the arranger with the instrument clip (`ARRANGER`) or the audio clip
///        (`ARRANGER_AUDIO`) arranged at its start, its track on the bottom row.
enum class Start : uint8_t { CLIP, AUTOMATION, SESSION_ROWS, SESSION_GRID, ARRANGER, ARRANGER_AUDIO };

/// @brief The view a clip opens in, set on the clip before the case begins: its own, the keyboard or the automation
///        view.
enum class ClipOpensIn : uint8_t { INSTRUMENT_CLIP, KEYBOARD, AUTOMATION };

/// @brief Seed the two legacy globals a main pad's create-or-select press on the clip's root needs outside a booted
///        UI, place and select one note through it, and undo all of it on scope exit.
///
/// That press reassesses the auditions, which reaches `InstrumentClipMinder::makeCurrentClipActiveOnInstrument
/// IfPossible`, which dereferences `currentPlaybackMode`: a global only `deluge_boot()` sets. The guard seeds it with
/// the real `session`, and `display` with an `OLED` of its own, both restored on scope exit so no example leaks either
/// global into the next. Releasing the press in the destructor (the pad-up a user makes) leaves the session's presses
/// as the next example expects them.
struct RealNoteSelectionGuard {
	deluge::hid::display::OLED oled_display;
	PlaybackMode* saved_playback_mode = currentPlaybackMode;
	deluge::hid::Display* saved_display = display;
	bool pressed = false;

	RealNoteSelectionGuard() {
		currentPlaybackMode = &::session;
		deluge::hid::display::OLED::removePopup(); // no popup carried from an earlier example
		display = &oled_display;
	}

	/// @brief Add one note to a fresh note row at pad row 0 on a non-kit clip, and select it with a press of its pad on
	///        the clip's root, as a regular create-or-select press does.
	/// @param velocity The note's velocity.
	void select_note(int32_t velocity) {
		InstrumentClip* const clip = getCurrentInstrumentClip();
		const std::optional<deluge::project::NoteRowAddress> made = deluge::gui::shell_host::create_note_row(
		    {.clip = deluge::project::ClipId{clip->id()},
		     .pitch = static_cast<int16_t>(clip->getYNoteFromYDisplay(0, currentSong))});
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithNoteRow* row = made ? deluge::bridge::row_stack_at(memory, *currentSong, *made) : nullptr;
		if (row != nullptr) {
			(void)row->getNoteRow()->attemptNoteAdd(
			    /*pos=*/0, /*length=*/currentSong->persistentView.xZoom[NAVIGATION_CLIP], velocity,
			    /*probability=*/deluge::project::kProbabilityValueCount, deluge::project::Iterance{},
			    std::to_underlying(deluge::project::FillMode::OFF), row);
		}
		// Square 0, where the note above was placed
		(void)instrumentClipRootView().padAction(0, 0, velocity);
		pressed = true;
	}

	/// @brief The pressed note's pad let go.
	void release() {
		(void)instrumentClipRootView().padAction(0, 0, 0);
		pressed = false;
	}

	~RealNoteSelectionGuard() {
		if (pressed) {
			release();
		}
		currentPlaybackMode = saved_playback_mode;
		display = saved_display;
	}

	RealNoteSelectionGuard(const RealNoteSelectionGuard&) = delete;
	RealNoteSelectionGuard& operator=(const RealNoteSelectionGuard&) = delete;
};

/// @brief The rows a song's notes are on (each kind's rows `kNoteRows[i]` on screen), and the squares each row's notes
///        start on. The first row's two side-by-side notes share a square once the view zooms out, and its note at
///        square 14 keeps that square from holding the row's last notes.
inline constexpr std::array<uint8_t, 3> kNoteRows{1, 3, 5};
inline constexpr std::array<std::array<int8_t, 3>, 3> kNoteSquares{{{2, 3, 14}, {5, 12, -1}, {9, -1, -1}}};
/// @brief The kit's rows: its three drums, from the bottom.
inline constexpr std::array<uint8_t, 3> kKitRows{0, 1, 2};

/// @brief How many steps the undo log holds.
[[nodiscard]] inline int32_t undo_steps() {
	int32_t n = 0;
	for (const Action* a = actionLogger.firstAction[BEFORE]; a != nullptr; a = a->nextAction) {
		n++;
	}
	return n;
}

/// @brief One letter for @p ui: `s` session, `a` arranger, `i` instrument clip, `t` automation, `k` keyboard, `u` audio
///        clip, `m` the guest (a menu or browser), `-` none, `?` anything else.
[[nodiscard]] inline char ui_letter(const UI* ui) {
	if (ui == nullptr) {
		return '-';
	}
	if (ui == &sessionView) {
		return 's';
	}
	if (ui == &arrangerView) {
		return 'a';
	}
	if (ui == &instrumentClipView) {
		return 'i';
	}
	if (automation_is(ui)) {
		return 't';
	}
	if (ui == &keyboardScreen) {
		return 'k';
	}
	if (ui == &audioClipView) {
		return 'u';
	}
	if (ui == &shellHostUI) {
		return 'm';
	}
	return '?';
}

/// @brief The current UI's letter (`ui_letter`), where a scene the shared shell holds over a root view (the settings
///        menu SHIFT + SELECT opens there) is the guest legacy opened for it.
[[nodiscard]] inline char current_ui_letter() {
	UI* const ui = getCurrentUI();
	if (ui != nullptr && ui == getRootUI()
	    && deluge::gui::ui::shellRuntime().shell().stack().has_input_scene_above_root()) {
		return 'm';
	}
	return ui_letter(ui);
}

/// @brief One instrument clip's rows, bottom to top as the clip holds them: each row's address, its row on screen,
///        its pitch (`p`) or drum (`d`, by its id in the song), probability, packed iterance, fill, sequence direction,
///        length if its own and mute; then each note's position, length, velocity, probability, packed iterance and
///        fill.
[[nodiscard]] inline std::string clip_digest(InstrumentClip& clip) {
	const bool kit = clip.output->type == OutputType::KIT;
	std::string out = std::format("rows={}", clip.noteRows.size());
	for (size_t i = 0; i < clip.noteRows.size(); ++i) {
		NoteRow& row = clip.noteRows[i];
		const int32_t y = kit ? static_cast<int32_t>(i) - clip.yScroll
		                      : clip.getYVisualFromYNote(row.y(), currentSong) - clip.yScroll;
		std::string what;
		if (kit) {
			const std::optional<uint32_t> drum = row.drum != nullptr ? row.drum->id() : std::nullopt;
			what = drum ? std::format("d{}", *drum) : std::string{"d-"};
		}
		else {
			what = std::format("p{}", row.y());
		}
		const std::optional<deluge::project::NoteRowId> id = row.row_id();
		out += std::format(" [{} y={} {} prob={} it={} fill={} dir={} len={} mute={}:",
		                   id ? std::format("r{}", std::to_underlying(*id)) : std::string{"r-"}, y, what,
		                   row.probabilityValue, row.iteranceValue.packed(), row.fillValue,
		                   static_cast<int32_t>(row.sequenceDirectionMode()), row.loopLengthIfIndependent(),
		                   row.muted() ? 1 : 0);
		for (size_t n = 0; n < row.notes.size(); ++n) {
			Note& note = row.notes[n];
			out += std::format(" {}/{}/{}/{}/{}/{}", note.pos, note.getLength(), note.getVelocity(),
			                   note.getProbability(), note.getIterance().packed(), note.getFill());
		}
		out += ']';
	}
	return out;
}

/// @brief The song as the note editors edit it: each session instrument clip's rows and notes (`clip_digest`), in
///        session order, then the undo depth and the type of the last undo step (`-` for none).
[[nodiscard]] inline std::string model_digest() {
	std::string out;
	const auto& clips = currentSong->live.clips.session_clips;
	for (int32_t i = 0; i < std::ssize(clips); ++i) {
		Clip* clip = clips[i];
		if (clip->type == ClipType::INSTRUMENT) {
			out += std::format("clip{} {} | ", i, clip_digest(*static_cast<InstrumentClip*>(clip)));
		}
	}
	const Action* last = actionLogger.firstAction[BEFORE];
	out += std::format("undo={} last={}", undo_steps(),
	                   last != nullptr ? std::format("{}", static_cast<int32_t>(last->type)) : std::string{"-"});
	return out;
}

/// @brief The note-editing state the views hold: the edit-pad press count, the held audition rows (a bit each, row 0
///        lowest), the selected row, a kit's selected drum (by id), the UI mode's bits, the root and current UI
///        (`ui_letter`), the automation view's editor while it is the root (`n` note, `p` param, `o` overview) and the
///        current clip by session index.
[[nodiscard]] inline std::string ui_digest() {
	const auto& session = deluge::gui::ui::shared_note_edit_session();
	const uint32_t held = static_cast<uint32_t>(session.auditioned_rows().to_ulong());
	char editor = '-';
	if (automation_is(getRootUI())) {
		editor = automation_in_note_editor() ? 'n' : automation_in_automation_editor() ? 'p' : 'o';
	}
	int32_t current = -1;
	const auto& clips = currentSong->live.clips.session_clips;
	for (int32_t i = 0; i < std::ssize(clips); ++i) {
		if (clips[i] == currentSong->getCurrentClip()) {
			current = i;
		}
	}
	std::string drum = "-";
	if (const Clip* clip = currentSong->getCurrentClip(); clip != nullptr && clip->output->type == OutputType::KIT) {
		const Drum* selected = static_cast<const Kit*>(clip->output)->selected_drum();
		if (selected != nullptr && selected->id()) {
			drum = std::format("{}", *selected->id());
		}
	}
	// Legacy's arranger held an instance in a UI mode of its own, which the frozen frames record.
	constexpr uint32_t kLegacyArrangerInstanceHold = 42;
	uint32_t mode = currentUIMode;
	if (getRootUI() == &arrangerView && arrangerHoldingInstance() && (mode & EXCLUSIVE_UI_MODES_MASK) == 0) {
		mode |= kLegacyArrangerInstanceHold;
	}
	return std::format("presses={} held={:02x} sel={} drum={} mode={:x} root={} ui={} auto={} clip={}", session.count(),
	                   held, deluge::gui::ui::note_edit::selected_y().value_or(0), drum, mode, ui_letter(getRootUI()),
	                   current_ui_letter(), editor, current);
}

/// @brief The transition store's rows 0-9 (the eight a clip's frame fills and the off-screen row on either side), one a
///        line from row 0, each pad `rrggbb`, the sidebar included.
[[nodiscard]] inline std::string store_digest() {
	std::string out;
	for (int32_t y = 0; y < kDisplayHeight + 2; ++y) {
		for (int32_t x = 0; x < kDisplayWidth + kSideBarWidth; ++x) {
			const RGB& c = PadLEDs::imageStore[y][x];
			out += std::format("{}{:02x}{:02x}{:02x}", x == 0 ? "" : " ", c.r, c.g, c.b);
		}
		out += '\n';
	}
	return out;
}

/// @brief The audio clips' sample: thirty-two clusters of 16-bit mono with a widening peak per cluster, made once,
///        adopted as `AudioFileManager` adopts a loaded sample and never freed (`song_fixture.h`'s rule).
inline Sample* fixture_sample() {
	static Sample* const sample = [] {
		constexpr size_t kClusterSize = 32768;
		constexpr int32_t kBytesPerFrame = 2;
		constexpr uint64_t kLength = static_cast<uint64_t>(kClusterSize) * 32 / kBytesPerFrame;
		Cluster::set_size(kClusterSize);
		void* memory = deluge::memory::alloc_external(sizeof(Sample), 16);
		auto* s = new (memory) Sample();
		audioFileManager.adoptAudioFileObject(s);
		s->addReason();
		s->byteDepth = 2;
		s->numChannels = 1;
		s->sampleRate = 44100;
		s->audioDataStartPosBytes = 0;
		s->audioDataLengthBytes = kLength * kBytesPerFrame;
		s->lengthInSamples = kLength;
		peak_seed::seed_peaks(*s, [](int32_t i) {
			const auto peak = static_cast<int8_t>(16 + 3 * i);
			return std::pair<int8_t, int8_t>{static_cast<int8_t>(-peak), peak};
		});
		return s;
	}();
	return sample;
}

namespace detail {

/// @brief One note on @p row at square @p x, a square long at the clip's zoom, at @p velocity.
inline void add_note(ModelStackWithNoteRow* row, int32_t x, int32_t velocity) {
	const uint32_t zoom = currentSong->persistentView.xZoom[NAVIGATION_CLIP];
	(void)row->getNoteRow()->attemptNoteAdd(static_cast<int32_t>(x * zoom), static_cast<int32_t>(zoom), velocity,
	                                        deluge::project::kProbabilityValueCount, deluge::project::Iterance{},
	                                        std::to_underlying(deluge::project::FillMode::OFF), row);
}

/// @brief The melodic clip's row for the pitch pad row @p y_display shows at the view's scroll, made on the model
///        if the clip has none: the fixture's clip need not be the one the view edits.
inline ModelStackWithNoteRow* melodic_row_on_screen(ModelStackWithTimelineCounter* stack, InstrumentClip& clip,
                                                    int32_t y_display) {
	// The pad row's place at the current clip's scroll, as the clip's screen reads it
	const int32_t pitch = clip.getYNoteFromYVisual(y_display + getCurrentInstrumentClip()->yScroll, stack->song);
	NoteRow* row = clip.getNoteRowForYNote(pitch);
	if (row == nullptr) {
		row = clip.create_note_row_for_pitch(pitch);
	}
	return stack->addNoteRow(row != nullptr ? row->y() : 0, row);
}

/// @brief The notes `kNoteSquares` names on the clip's three rows: the kit's drums' rows, or the melodic clip's rows
///        `kNoteRows` on screen, which this makes. Each row's velocity differs, so a digest tells them apart.
inline void add_notes(spec::SongFixture& f, bool kit) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
	for (size_t r = 0; r < kNoteRows.size(); ++r) {
		ModelStackWithNoteRow* row =
		    kit ? f.clip->getNoteRowOnScreen(kKitRows[r], stack) : melodic_row_on_screen(stack, *f.clip, kNoteRows[r]);
		if (row == nullptr || row->getNoteRowAllowNull() == nullptr) {
			continue;
		}
		for (const int8_t x : kNoteSquares[r]) {
			if (x >= 0) {
				add_note(row, x, static_cast<int32_t>(60 + 20 * r));
			}
		}
	}
}

} // namespace detail

/// @brief A song of the case's kind, current, its instrument clip current, the transport stopped and the undo log
///        empty. `reseed()` puts a fresh one in its place, so every case starts from the same model; what a case sets
///        besides its kind (where it starts, which view its clip opens in, whether it plays) is read by the live side.
struct Rig {
	spec::SongFixture f{};
	/// The song's audio clip, after the instrument clip in the session.
	AudioClip* audio = nullptr;
	Song* const saved_song = currentSong;
	PlaybackMode* const saved_playback_mode = currentPlaybackMode;
	SongKind kind;
	Start start = Start::CLIP;
	ClipOpensIn opens_in = ClipOpensIn::INSTRUMENT_CLIP;
	bool playing = false;
	/// Whether each frame's model carries the transition store's rows (`store_digest`).
	bool record_store = false;
	/// Whether a TEMPO press the view leaves runs the tempo button's own arm, as `Buttons::buttonAction` does on the
	/// device. Off where frozen frames recorded without it are compared.
	bool tempo_button_arm = false;
	/// The play cursor setting (`PadLEDs::flashCursor`) a case runs under while the clip scene is the root, when it
	/// sets one: frames recorded without a tick column are compared with the cursor off. Unset leaves the setting as
	/// the process has it, as do the other roots.
	std::optional<uint8_t> flash_cursor{};
	/// Run on the fresh song before the case begins, when a case sets it.
	void (*prepare)() = nullptr;

	explicit Rig(SongKind k) : kind(k) {
		currentPlaybackMode = &::session;
		// The application's node numbering: the note editors' shortcuts and entries refuse a node numbered 0.
		(void)deluge::ui::scenes::menu::assign_node_ids(deluge::ui::scenes::menu::nodes::kAllRoots);
		reseed();
	}
	Rig(const Rig&) = delete;
	Rig& operator=(const Rig&) = delete;
	~Rig() {
		if (playbackHandler.playbackState != 0) {
			playbackHandler.endPlayback();
		}
		view.releaseActiveModControllable();
		nullifyUIs();
		actionLogger.deleteAllLogs();
		spec::make_current(saved_song);
		currentPlaybackMode = saved_playback_mode;
		retire(f.song);
	}

	/// @brief A fresh song of `kind` in place of the last: its instrument clip current with notes on three rows (a kit
	///        of three drums), an audio clip after it, each track its hue, the session in the rows layout showing both
	///        clips, the transport stopped and the undo log empty.
	void reseed() {
		const deluge::project::LaneWriteScope seed1{
		    deluge::project::LaneWrite::Fresh}; // the spec's seed: nothing holds its records yet
		if (playbackHandler.playbackState != 0) {
			playbackHandler.endPlayback();
		}
		actionLogger.deleteAllLogs();
		deluge::gui::session_model::restart_track_hues();
		Song* const previous = f.song;
		const bool kit = kind == SongKind::KIT || kind == SongKind::KIT_AFFECT_ENTIRE;
		f = kind == SongKind::MIDI ? spec::make_midi_song()
		    : kind == SongKind::CV ? spec::make_cv_song()
		    : kit                  ? spec::make_kit_song()
		                           : spec::make_synth_song();
		if (kit) {
			for (int32_t i = 0; i < 3; ++i) {
				(void)spec::add_drum<SoundDrum>(f);
			}
			f.clip->affectEntire = kind == SongKind::KIT_AFFECT_ENTIRE;
			f.clip->yScroll = 0; // the drums' rows from the bottom of the screen
		}
		Song* song = f.song;
		audio = session::detail::add_audio_clip(song, 0);
		attach_sample(*audio);
		spec::make_current(song);
		song->setCurrentClip(f.clip);
		for (Clip* clip : song->live.clips.session_clips) {
			if (clip->output->getActiveClip() == nullptr) {
				alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
				(void)clip->output->setActiveClip(setupModelStackWithTimelineCounter(memory, song, clip),
				                                  PgmChangeSend::NEVER);
			}
		}
		int16_t hue = 1;
		for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
			output->setColour(hue);
			hue = static_cast<int16_t>(hue + 23);
		}
		song->persistentView.sessionLayout = SessionLayoutType::SessionLayoutTypeRows;
		song->persistentView.songViewYScroll = std::ssize(song->live.clips.session_clips) - kDisplayHeight;
		song->persistentView.songGridScrollX = 0;
		song->persistentView.songGridScrollY = 0;
		deluge::model::clip_writes::adopt_all(*song);
		deluge::bridge::refresh_topology(*song);
		detail::add_notes(f, kit);
		actionLogger.deleteAllLogs();
		::session.cancelAllArming();
		::session.cancelAllLaunchScheduling();
		nullifyUIs();
		view.setActiveModControllableTimelineCounter(f.clip, false);
		retire(previous);
	}

	/// @brief @p clip arranged at the arrangement's start, on its track, a loop long; the arranger zoomed as the
	///        instrument clip is (the instance a square a column, its head at column 0) and scrolled to show the track
	///        on the bottom row.
	void arrange_clip(Clip& clip) const {
		Output* const output = clip.output;
		const deluge::project::TrackId track{output->id().value_or(0)};
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::AddInstance add{
		    track, {.clip = deluge::project::ClipId{clip.id()}, .pos = 0, .length = clip.loopLength()}};
		(void)deluge::edits::apply(ctx, add, nullptr);
		actionLogger.deleteAllLogs();
		auto& persistent = f.song->persistentView;
		persistent.xZoom[NAVIGATION_ARRANGEMENT] = persistent.xZoom[NAVIGATION_CLIP];
		persistent.xScroll[NAVIGATION_ARRANGEMENT] = 0;
		int32_t row = 0;
		for (Output* o = f.song->live.media.first_output; o != nullptr && o != output; o = o->next) {
			++row;
		}
		persistent.arrangementYScroll = row;
	}

	/// @brief The fixture sample on @p clip, the whole file forwards, as `AudioClip::setupPlaybackBounds` leaves a
	///        loaded one: its open draws the waveform's expand into the transition store.
	static void attach_sample(AudioClip& clip) {
		Sample* const sample = fixture_sample();
		clip.sampleHolder.audioFile = sample;
		sample->addReason(); // the lease `SampleHolder::setAudioFile` takes
		clip.sampleHolder.startPos = 0;
		clip.sampleHolder.endPos = static_cast<int64_t>(sample->lengthInSamples);
		// What `SampleHolder::setAudioFile` computes: the identity rate, for a sample at the system's.
		clip.sampleHolder.neutralPhaseIncrement = kMaxSampleValue;
		clip.sampleControls.reversed = false;
	}

	/// @brief @p old, a song this rig made and has replaced, freed as the app frees a replaced song.
	void retire(Song* old) const {
		if (old != nullptr && old != saved_song && old != currentSong) {
			AudioEngine::retire(old);
			AudioEngine::awaitRetired();
		}
	}

	/// @brief Start the song on the internal clock, as PLAY does, with no count-in.
	static void play() { playbackHandler.setupPlaybackUsingInternalClock(0, false); }
};

/// @brief The idle step: an encoder no board has (`EncoderRole::Count`), which every side of these cases ignores (the
///        live side feeds it to no view; a scene side must lower it to nothing). A case reads a frame after time has
///        passed with it.
inline constexpr EncoderRole kIdle = EncoderRole::Count;

/// @brief The song-swap step: a button no board has (`ButtonId::None`), pressed; the live side takes the song down
///        and opens the case's first view on a fresh song of its kind.
inline constexpr ButtonId kSongSwap = ButtonId::None;

/// @brief Seconds pass between visits on the device, so whatever an earlier case armed has expired by the next.
inline constexpr uint32_t kGapBetweenCasesMs = 10'000;

/// @brief One frame of an explode or implode, as `PadLEDs::timerRoutine` runs one: the animation, or at its end the
///        clip's view (the keyboard at once, any other after a fade) or the view the implode is for.
inline void explode_frame() {
	Clip* const clip = getCurrentClip();
	const int32_t progress = PadLEDs::getTransitionProgress();
	const bool pads = clip->type == ClipType::INSTRUMENT || clip->onAutomationClipView;
	if (progress < 65536) {
		const int32_t explodedness =
		    (PadLEDs::explodeAnimationDirection == 1 ? 0 : 65536) + progress * PadLEDs::explodeAnimationDirection;
		if (pads) {
			PadLEDs::renderExplodeAnimation(explodedness);
		}
		else {
			PadLEDs::renderAudioClipExplodeAnimation(explodedness);
		}
		return;
	}
	if (PadLEDs::explodeAnimationDirection == 1 && clip->type == ClipType::INSTRUMENT
	    && static_cast<InstrumentClip*>(clip)->onKeyboardScreen) {
		currentUIMode = UI_MODE_NONE;
		changeRootUI(&keyboardScreen);
		return;
	}
	const int32_t explodedness = PadLEDs::explodeAnimationDirection == 1 ? 65536 : 0;
	if (pads) {
		PadLEDs::renderExplodeAnimation(explodedness, false);
	}
	else {
		PadLEDs::renderAudioClipExplodeAnimation(explodedness, false);
	}
	std::memcpy(PadLEDs::imageStore, PadLEDs::image, (kDisplayWidth + kSideBarWidth) * kDisplayHeight * sizeof(RGB));
	currentUIMode = UI_MODE_ANIMATION_FADE;
	bool zoomed = false;
	if (PadLEDs::explodeAnimationDirection == 1) {
		if (clip->onAutomationClipView) {
			changeRootUI(&automation_root_view());
			zoomed = deluge::gui::shell_host::clip_arrival_zoom(true);
			if (zoomed) {
				uiNeedsRendering(&automation_root_view(), 0, 0xFFFFFFFF);
			}
		}
		else if (clip->type == ClipType::INSTRUMENT) {
			changeRootUI(&instrumentClipRootView());
			zoomed = deluge::gui::shell_host::clip_arrival_zoom(true);
			if (zoomed) {
				uiNeedsRendering(&instrumentClipRootView(), 0, 0xFFFFFFFF);
			}
		}
		else {
			changeRootUI(&audioClipView);
			currentUIMode = UI_MODE_NONE; // no sidebar to fade in
			renderingNeededRegardlessOfUI();
			return;
		}
	}
	else {
		UI* next = &arrangerView;
		if (PadLEDs::explodeAnimationTargetUI != nullptr) {
			next = PadLEDs::explodeAnimationTargetUI;
			PadLEDs::explodeAnimationTargetUI = nullptr;
		}
		changeRootUI(next);
		if (next == &arrangerView && deluge::gui::shared_arrangement_follow().following()) {
			currentUIMode = UI_MODE_NONE; // an auto-scroll just began: no time to fade
			renderingNeededRegardlessOfUI();
			return;
		}
		if (next == &sessionView) {
			sessionFinishedTransitioningHere();
		}
	}
	// A zoom re-rendered the sidebar: the fade waits a refresh, so the sidebar is not drawn empty.
	if (zoomed) {
		uiTimerManager.setTimer(TimerName::MATRIX_DRIVER, UI_MS_PER_REFRESH);
		return;
	}
	PadLEDs::recordTransitionBegin(130);
	PadLEDs::renderFade(0);
}

/// @brief One of `PadLEDs::timerRoutine`'s animation frames, without its wait for room in the pad output queue, which
///        nothing drains in-process: an expand or collapse, an explode or implode, or the fade after one.
inline void step_animation() {
	if (isUIModeActive(UI_MODE_AUDIO_CLIP_EXPANDING) || isUIModeActive(UI_MODE_AUDIO_CLIP_COLLAPSING)) {
		PadLEDs::renderAudioClipExpandOrCollapse();
	}
	else if (isUIModeActive(UI_MODE_INSTRUMENT_CLIP_COLLAPSING) || isUIModeActive(UI_MODE_INSTRUMENT_CLIP_EXPANDING)) {
		PadLEDs::renderClipExpandOrCollapse();
	}
	else if (isUIModeActive(UI_MODE_NOTEROWS_EXPANDING_OR_COLLAPSING)) {
		PadLEDs::renderNoteRowExpandOrCollapse();
	}
	else if (isUIModeActive(UI_MODE_EXPLODE_ANIMATION) || isUIModeActive(UI_MODE_IMPLODE_ANIMATION)) {
		explode_frame();
	}
	else if (isUIModeActive(UI_MODE_ANIMATION_FADE)) {
		const int32_t progress = PadLEDs::getTransitionProgress();
		if (progress >= 65536) {
			currentUIMode = UI_MODE_NONE;
			renderingNeededRegardlessOfUI();
		}
		else {
			PadLEDs::renderFade(progress);
		}
	}
}

/// @brief The legacy UI timers the note-editing views and the transitions arm, each run as `UITimerManager::routine`
///        runs it once due (the animation frames as `step_animation` runs them): the guest's and the views' own tick,
///        the shortcut blinks, the root note's flash, a mod
///        knob's pending popup, the automation display and
///        `PadLEDs`' animation frames.
inline void run_timer(TimerName name) {
	switch (name) {
	case TimerName::UI_SPECIFIC:
		(void)getCurrentUI()->timerCallback();
		break;
	case TimerName::DEFAULT_ROOT_NOTE:
		// The keyboard never arms it; the automation view's context is the instrument clip's.
		if (getCurrentUI() != &keyboardScreen && getCurrentUI()->getUIContextType() == UIType::INSTRUMENT_CLIP) {
			deluge::gui::shell_host::scale_commands::toggle_root_flash();
		}
		break;
	case TimerName::MOD_ENCODER_POPUP_FLUSH:
		view.flushPendingModEncoderValuePopup();
		break;
	case TimerName::DISPLAY_AUTOMATION:
		if ((automation_is(getCurrentUI()) || automation_is(getRootUI())) && automation_in_automation_editor()) {
			automation_redraw_screen();
			deluge::gui::ui::readSoundMenuValueAgain();
		}
		else {
			view.displayAutomation();
		}
		break;
	case TimerName::SHORTCUT_BLINK:
		padShortcutBlink.blink();
		break;
	case TimerName::MATRIX_DRIVER:
		step_animation();
		break;
	case TimerName::MIDI_LEARN_FLASH:
		view.midiLearnFlash();
		break;
	default:
		break;
	}
}

/// @brief The timers `run_timer` runs.
inline constexpr std::array kRigTimers{TimerName::UI_SPECIFIC,        TimerName::DEFAULT_ROOT_NOTE,
                                       TimerName::SHORTCUT_BLINK,     TimerName::MOD_ENCODER_POPUP_FLUSH,
                                       TimerName::DISPLAY_AUTOMATION, TimerName::MATRIX_DRIVER,
                                       TimerName::MIDI_LEARN_FLASH};

/// @brief Every rig timer due by @p now run in the order they fall due, each at its own time, as the device's timer
///        routine would have run them across the wait: a blink runs once per period, an animation frame by frame.
inline void run_timers_until(uint32_t now) {
	view.handleParamAutomationNotice(); // as the routine starts: the render's automation changes arm their timers
	// Bounded: a timer a handler arms at once falls due again the next sample.
	for (int32_t fired = 0; fired < 4096; ++fired) {
		std::optional<TimerName> earliest;
		int32_t earliest_lead = 0;
		for (const TimerName name : kRigTimers) {
			const Timer& timer = uiTimerManager.getTimer(name);
			const auto lead = static_cast<int32_t>(timer.triggerTime - now);
			if (timer.active && lead < 0 && (!earliest || lead < earliest_lead)) {
				earliest = name;
				earliest_lead = lead;
			}
		}
		if (!earliest) {
			break;
		}
		Timer& timer = uiTimerManager.getTimer(*earliest);
		timer.active = false;
		AudioEngine::audioSampleTimer = timer.triggerTime + 1;
		run_timer(*earliest);
	}
	AudioEngine::audioSampleTimer = now;
}

/// @brief Whether @p ui draws through the shell (a hosted root scene or the guest) rather than its own render hooks.
[[nodiscard]] inline bool shell_drawn(const UI* ui) {
	return ui == &shellHostUI || ui == &sessionView || ui == &keyboardScreen || ui == &audioClipView
	       || ui == &arrangerView || automation_is(ui) || ui == &instrumentClipView;
}

/// @brief The UI mode legacy holds while the clip scene is the root: the global controls' SAVE and LOAD holds, the
///        learn, the scene's SESSION hold and its row collapse at @p now_ms read as the modes legacy enters for them
///        (the scene leaves the holds and the learn to the services and draws the collapse itself, setting no legacy
///        mode), `currentUIMode` otherwise.
[[nodiscard]] inline uint32_t clip_scene_ui_mode(uint32_t now_ms) {
	const uint32_t mode = currentUIMode;
	if (mode != UI_MODE_NONE) {
		return mode;
	}
	const deluge::ui::shell::Services& services = deluge::gui::ui::shellRuntime().shell().services();
	const auto& controls = *static_cast<const deluge::ui::scenes::services::GlobalControls*>(services.global_controls);
	const auto& learn = *static_cast<const deluge::ui::scenes::services::MidiLearn*>(services.midi_learn);
	const auto& scene = deluge::ui::scenes::instrument_clip::instrument_clip_scene();
	if (controls.holding_save()) {
		return UI_MODE_HOLDING_SAVE_BUTTON;
	}
	if (controls.holding_load()) {
		return UI_MODE_HOLDING_LOAD_BUTTON;
	}
	if (learn.active()) {
		return UI_MODE_MIDI_LEARN;
	}
	if (scene.session_held()) {
		return UI_MODE_HOLDING_SONG_BUTTON;
	}
	if (scene.collapsing(now_ms)) {
		return UI_MODE_NOTEROWS_EXPANDING_OR_COLLAPSING;
	}
	return mode;
}

/// @brief The live legacy views, driven through their own hooks as the device's input reaches them (each step to the
///        current UI, legacy's held-button state set first, the tempo encoder's quantize as the encoder routine
///        decides it), ticked through the guest's and hosted roots' timer callbacks and legacy's due UI timers, and
///        read back through the current UI's render hooks: the root's pads and sidebar under `PadLEDs`' greyout, and
///        the current UI's OLED (the shell's, for the guest or a hosted root).
class LiveSide final : public diff::Side {
public:
	explicit LiveSide(Rig& rig) : rig_(rig), idle_ms_(deluge::gui::ui::shellRuntime().shell().screensaver_idle_ms()) {
		deluge::gui::ui::shellRuntime().shell().set_screensaver_idle_ms(0);
	}
	~LiveSide() override {
		deluge::gui::ui::shellRuntime().shell().set_screensaver_idle_ms(idle_ms_);
		::PadLEDs::flashCursor = saved_flash_cursor_;
		nullifyUIs();
		deluge::gui::ui::shellRuntime().shell().stack().reset();
		deluge::gui::ui::shellRuntime().setRootHost(nullptr);
		uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);
		deluge::gui::ui::wireShellGuestServices();
		deluge::ui::scenes::session::session_scene().reset();
		AudioEngine::audioSampleTimer = saved_samples_;
	}
	LiveSide(const LiveSide&) = delete;
	LiveSide& operator=(const LiveSide&) = delete;

	/// @brief The popups this side records.
	[[nodiscard]] spec::PopupCapture& popups() { return popups_; }
	/// @brief The velocity this side's pad presses strike at from here on (64 unless set).
	void strike_at(uint8_t velocity) { strike_ = velocity; }

	void enter() override {
		// Nothing held on the runtime's lowering: a case that ends holding a button (LEARN) leaves the next case none,
		// its synthetic releases dropped with the rest of the pending input.
		deluge::ui::shell::InputLowering& lowering = deluge::gui::ui::shellRuntime().shell().lowering();
		lowering.clear_all_held(deluge::gui::ui::shellRuntime().nowMs());
		lowering.clear_shift_sticky();
		deluge::gui::ui::shellRuntime().shell().discard_pending_input();
		display->cancelPopup();
		for (uint8_t b = 1; b < static_cast<uint8_t>(ButtonId::Count); ++b) {
			session::legacy_hold(static_cast<ButtonId>(b), false);
		}
		for (auto& column : matrixDriver.padStates) {
			std::ranges::fill(column, false);
		}
		session::reset_legacy_leds();
		for (const TimerName t : kRigTimers) {
			uiTimerManager.unsetTimer(t);
		}
		// No learn left from the case before: its press session, flash and LEDs end as LEARN's release ends them
		view.thingPressedForMidiLearn = MidiLearn::NONE;
		view.shouldSaveSettingsAfterMidiLearn = false;
		view.endMIDILearn();
		currentUIMode = UI_MODE_NONE;
		::PadLEDs::greyoutCols = 0;
		::PadLEDs::greyoutRows = 0;
		std::ranges::fill(::PadLEDs::slowFlashSquares, 255);
		std::memset(PadLEDs::imageStore, 0, sizeof(PadLEDs::imageStore));
		nullifyUIs();
		deluge::gui::ui::shellRuntime().shell().stack().reset();
		// The menu as a boot leaves it: no submenu's row remembered from the case before, and the sticky kit-global
		// effects latch (a press on a kit with affect-entire on sets it) down.
		deluge::ui::scenes::menu_scene().reset_process_state();
		deluge::gui::ui::clearMenuKitGlobalFx();
		base_samples_ = AudioEngine::audioSampleTimer + kGapBetweenCasesMs * kSamplesPerMs;
		AudioEngine::audioSampleTimer = base_samples_;
		// The views' latches (the note-edit session's presses, auditions, selected row, blink and remembered targets,
		// the automation scene's editor and toggles): a fresh session, and the clip and automation scenes as a boot
		// finds them, on the host's ports.
		deluge::gui::ui::shared_note_edit_session().reset();
		deluge::ui::scenes::instrument_clip::instrument_clip_scene().reset();
		deluge::ui::scenes::automation::automation_scene().reset();
		deluge::ui::scenes::automation::automation_scene().set_ports(&deluge::gui::shell_host::host_ports());
		// No mod region, as at boot: a press the case before ended holding leaves none behind.
		view.setModRegion();
		// The clipboards, empty as at boot: a case pastes only what it copied.
		deluge::gui::shell_host::forget_note_clipboard();
		rig_.reseed();
		InstrumentClip* const clip = rig_.f.clip;
		clip->onKeyboardScreen = rig_.opens_in == ClipOpensIn::KEYBOARD;
		if (clip->onKeyboardScreen && clip->output->type == OutputType::KIT) {
			// The layout the keyboard leaves on a kit clip it has shown: a kit plays only the drums layout.
			clip->keyboardState.layout = deluge::project::KeyboardLayout::Drums;
		}
		clip->onAutomationClipView = rig_.opens_in == ClipOpensIn::AUTOMATION || rig_.start == Start::AUTOMATION;
		if (rig_.start == Start::ARRANGER) {
			rig_.arrange_clip(*clip);
		}
		if (rig_.start == Start::ARRANGER_AUDIO) {
			rig_.arrange_clip(*rig_.audio);
		}
		if (rig_.prepare != nullptr) {
			rig_.prepare();
		}
		if (rig_.playing) {
			Rig::play();
		}
		deluge::gui::ui::wireShellGuestServices();
		deluge::base::notify::Notice n;
		while (deluge::base::notify::notices().pop(n)) {}
		open_start();
		popups_.clear();
	}

	void feed(const diff::Step& s, uint32_t at_ms) override {
		advance(at_ms);
		UI* const ui = getCurrentUI();
		switch (s.kind) {
		case diff::Step::Kind::Button:
			if (s.button == ButtonId::None) {
				// No board has it (`kSongSwap`): the song is taken down for a fresh one, as a load or a clear does.
				if (s.down) {
					swap_song();
				}
				break;
			}
			session::legacy_hold(s.button, s.down);
			// Under MIDI learn PLAY is a learn target, the view's learn arm's
			if (s.button == ButtonId::Play && currentUIMode != UI_MODE_MIDI_LEARN) {
				// The transport's own button, as the session rig's sides run it.
				if (s.down) {
					if (playbackHandler.playbackState != 0) {
						// The handler's own press: X held restarts the playhead rather than stopping
						playbackHandler.playButtonPressed(0);
					}
					else {
						Rig::play();
					}
				}
				break;
			}
			if (ui->buttonAction(session::legacy_button(s.button), s.down) != ActionResult::DEALT_WITH
			    && rig_.tempo_button_arm && s.button == ButtonId::TempoEnc && s.down) {
				// The tempo button's own arm, which `Buttons::buttonAction` runs when the view leaves the press
				if (Buttons::isShiftButtonPressed()) {
					playbackHandler.commandClearTempoAutomation();
				}
				else if (Buttons::isButtonPressed(deluge::hid::button::TAP_TEMPO)) {
					playbackHandler.commandDisplaySwingInterval();
				}
				else if (getCurrentUI() != &sessionView && !arrangerIs(getCurrentUI())) {
					playbackHandler.commandDisplayTempo();
				}
			}
			break;
		case diff::Step::Kind::Pad:
			matrixDriver.padStates[s.x][s.y] = s.down;
			(void)ui->padAction(s.x, s.y, s.down ? strike_ : 0);
			break;
		case diff::Step::Kind::Encoder:
			turn(*ui, s.encoder, s.detents);
			break;
		}
		settle();
	}

	[[nodiscard]] diff::Frame frame(uint32_t at_ms) override {
		advance(at_ms);
		follow_cursor_setting();
		run_timers_until(AudioEngine::audioSampleTimer);
		settle();
		finish_clip_slides();
		diff::Frame out;
		UI* const ui = getCurrentUI();
		RootUI* const root = getRootUI();
		if (ui == &arrangerView) {
			// The whole-screen render the frozen frames are read through, which the arranger's root hears of, then
			// its shell's frame drawn.
			ui->renderOLED(deluge::hid::display::OLED::main);
			(void)ui->timerCallback();
		}
		deluge::hid::display::OLED::clearMainImage();
		if (shell_drawn(ui)) {
			deluge::gui::ui::shellRuntime().copyOled(deluge::hid::display::OLED::main);
		}
		else {
			ui->renderOLED(deluge::hid::display::OLED::main);
		}
		out.oled = page_major_to_pbm(deluge::hid::display::OLED::main.bytes().data(), 128, 48);
		std::memset(PadLEDs::image, 0, sizeof(PadLEDs::image));
		// The rows sliding to their scale-mode places: the step the matrix driver's timer draws on the device, which
		// ends the mode once they have arrived
		if (currentUIMode == UI_MODE_NOTEROWS_EXPANDING_OR_COLLAPSING) {
			PadLEDs::renderNoteRowExpandOrCollapse();
		}
		if (root == &instrumentClipView
		    && deluge::gui::ui::shellRuntime().shell().stack().has_input_scene_above_root()) {
			// A scene over the clip view (the menu) draws its own pads on the shell; the frozen frames hold the clip
			// view's, which it draws alone.
			deluge::ui::test::GridRig g;
			g.begin_tick(deluge::gui::ui::shellRuntime().nowMs());
			deluge::ui::scenes::instrument_clip::instrument_clip_scene().render_grid(g.frame);
			for (uint8_t y = 0; y < kDisplayHeight; ++y) {
				for (uint8_t x = 0; x < kDisplayWidth + kSideBarWidth; ++x) {
					PadLEDs::image[y][x] = g.grid.at(x, y);
				}
			}
		}
		else if (root != nullptr && currentUIMode != UI_MODE_NOTEROWS_EXPANDING_OR_COLLAPSING) {
			uint8_t occupancy[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
			(void)root->renderMainPads(0xFFFFFFFFu, PadLEDs::image, occupancy, true);
			(void)root->renderSidebar(0xFFFFFFFFu, PadLEDs::image, occupancy);
		}
		PadLEDs::skipGreyoutFade();
		for (size_t y = 0; y < diff::Mask::kRows; ++y) {
			for (size_t x = 0; x < diff::Mask::kColumns; ++x) {
				const RGB c =
				    PadLEDs::prepareColour(static_cast<int32_t>(x), static_cast<int32_t>(y), PadLEDs::image[y][x]);
				out.pads[y][x] = {c.r, c.g, c.b};
			}
		}
		{
			// The clip scene's holds as the UI modes legacy enters for them
			const uint32_t mode = currentUIMode;
			if (root == &instrumentClipView) {
				currentUIMode = clip_scene_ui_mode(deluge::gui::ui::shellRuntime().nowMs());
			}
			out.model = model_digest() + " | " + ui_digest();
			currentUIMode = mode;
		}
		if (rig_.record_store) {
			out.model += "\n" + store_digest();
		}
		out.popups = diff::popups_text(popups_.events());
		popups_.clear();
		return out;
	}

private:
	static constexpr uint32_t kSamplesPerMs = 44;

	void advance(uint32_t at_ms) const { AudioEngine::audioSampleTimer = base_samples_ + at_ms * kSamplesPerMs; }

	/// @brief The song taken down as a song load takes it down (`ShellHostUI::uisTakenDown`), a fresh one of the
	///        case's kind made current, and the case's first view opened on it.
	void swap_song() {
		shellHostUI.uisTakenDown();
		rig_.reseed();
		deluge::gui::ui::wireShellGuestServices();
		open_start();
	}

	/// @brief The case's first view, opened as the app opens a root.
	void open_start() {
		auto& song = *currentSong;
		switch (rig_.start) {
		case Start::CLIP:
			changeRootUI(&instrumentClipRootView());
			break;
		case Start::AUTOMATION:
			automation_context_from(deluge::ui::scenes::bind::AutomationEntry::From::CLIP);
			changeRootUI(&automation_root_view());
			break;
		case Start::SESSION_ROWS:
		case Start::SESSION_GRID: {
			song.persistentView.sessionLayout = rig_.start == Start::SESSION_GRID
			                                        ? SessionLayoutType::SessionLayoutTypeGrid
			                                        : SessionLayoutType::SessionLayoutTypeRows;
			auto& scene = deluge::ui::scenes::session::session_scene();
			scene.exit_midi_learn();
			std::destroy_at(&scene);
			std::construct_at(&scene);
			deluge::gui::ui::wireShellGuestServices();
			scene.reset();
			changeRootUI(&sessionView);
			(void)sessionView.timerCallback();
			break;
		}
		case Start::ARRANGER:
		case Start::ARRANGER_AUDIO:
			changeRootUI(&arrangerView);
			break;
		}
	}

	/// @brief An encoder turn, routed as legacy's encoder routine routes it.
	static void turn(UI& ui, EncoderRole role, int8_t detents) {
		switch (role) {
		case EncoderRole::Select:
			ui.selectEncoderAction(detents);
			break;
		case EncoderRole::Horizontal:
			(void)ui.horizontalEncoderAction(detents);
			break;
		case EncoderRole::Vertical:
			(void)ui.verticalEncoderAction(detents);
			break;
		case EncoderRole::GoldLower:
			ui.modEncoderAction(0, detents);
			break;
		case EncoderRole::GoldUpper:
			ui.modEncoderAction(1, detents);
			break;
		case EncoderRole::Tempo:
			deluge::hid::encoders::tempoTurned(ui, detents, Buttons::isButtonPressed(deluge::hid::button::TEMPO_ENC),
			                                   Buttons::isShiftButtonPressed());
			break;
		default: // `kIdle`: no input
			break;
		}
	}

	/// @brief The play cursor setting the rig's case asks for while the clip scene is the root (its tick squares are
	///        drawn on the pads the frames read), the process's own under every other root.
	void follow_cursor_setting() const {
		const uint8_t wanted =
		    rig_.flash_cursor && getRootUI() == &instrumentClipView ? *rig_.flash_cursor : saved_flash_cursor_;
		if (::PadLEDs::flashCursor != wanted) {
			::PadLEDs::flashCursor = wanted;
			// The tick squares the scene drew under the setting before come off, or go on, with the next draw
			deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
		}
	}

	/// @brief A scroll or zoom slide the clip scene began on the frame's tick ended at once and the pads drawn again,
	///        as the frozen frames hold the settled view.
	static void finish_clip_slides() {
		auto& scene = deluge::ui::scenes::instrument_clip::instrument_clip_scene();
		if (!scene.sliding()) {
			return;
		}
		scene.finish_slides();
		deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
		UI* const ui = getCurrentUI();
		if (shell_drawn(ui)) {
			(void)ui->timerCallback();
		}
	}

	/// @brief What runs after input on the device before the next frame: the guest's or a hosted root's tick (their
	///        input waits for it), the root opens a press asked for, and the scroll and zoom slides ended (`PadLEDs`
	///        ends them within a frame or two; nothing here runs those frames, and legacy refuses input meanwhile).
	void settle() {
		for (int32_t i = 0; i < 4; ++i) {
			follow_cursor_setting();
			UI* const ui = getCurrentUI();
			if (shell_drawn(ui)) {
				(void)ui->timerCallback();
			}
			deluge::gui::shell_host::dispatchRootViewOpens();
			if (getCurrentUI() == ui) {
				break;
			}
		}
		for (const uint32_t slide : {UI_MODE_HORIZONTAL_ZOOM, UI_MODE_HORIZONTAL_SCROLL}) {
			if (isUIModeActive(slide)) {
				exitUIMode(slide);
			}
		}
		// The automation view's slide ends too: the frames compare settled views.
		deluge::ui::scenes::automation::automation_scene().finish_slides();
		// The device's main loop pops the notice queue on every pass (`drain_notifications`) unless the guest, whose
		// shell shows them, is current. The capture saw each notice as it was pushed, and legacy's display draws none
		// into the frame, so the ones that pass would take go: a later guest must not show them. A cancel still takes
		// down the popup the display holds, as the device's pass does: a later swing turn reads whether one is up.
		// The instrument clip scene hosted as the root leaves its notices to legacy's display, whose popup the next
		// gesture reads (a velocity turn's first detent changes the notes only with one up): they are shown.
		if (getCurrentUI() == &instrumentClipView) {
			showQueuedNotices();
		}
		else if (getCurrentUI() != &shellHostUI) {
			deluge::base::notify::Notice n;
			while (deluge::base::notify::notices().pop(n)) {
				if (n.kind == deluge::base::notify::Notice::Kind::CancelPopup) {
					cancelNoticePopup();
				}
			}
		}
	}

	Rig& rig_;
	spec::PopupCapture popups_;
	/// The velocity a pad press strikes at.
	uint8_t strike_ = 64;
	uint32_t idle_ms_;
	uint32_t saved_samples_ = AudioEngine::audioSampleTimer;
	uint8_t saved_flash_cursor_ = ::PadLEDs::flashCursor;
	uint32_t base_samples_ = 0;
};

/// @brief One case run twice from the same start, so a port's write is compared with the legacy view's own gesture
///        on a copy of the song: each `begin` gives a fresh song of the kind and fresh views, then the setup steps.
struct TwinRun {
	Rig rig;
	LiveSide live{rig};
	uint32_t at_ms = 0;

	explicit TwinRun(SongKind kind) : rig(kind) {}

	/// @brief A fresh start: the kind's song, the views as a boot makes them, the instrument clip view the root, then
	///        @p steps.
	void begin(std::span<const diff::Step> steps = {}) {
		live.enter();
		at_ms = 0;
		feed(steps);
	}
	void begin(std::initializer_list<diff::Step> steps) { begin(std::span{steps.begin(), steps.size()}); }
	/// @brief @p steps fed to the live views, each 20 ms after the one before plus its own wait.
	void feed(std::span<const diff::Step> steps) {
		for (const diff::Step& step : steps) {
			at_ms += 20;
			live.feed(step, at_ms);
			at_ms += step.wait_ms;
		}
	}
	void feed(std::initializer_list<diff::Step> steps) { feed(std::span{steps.begin(), steps.size()}); }
	/// @brief The popups seen since the last call, as the user sees them.
	[[nodiscard]] std::vector<std::string> popups() {
		std::vector<std::string> seen;
		for (const spec::PopupEvent& event : live.popups().events()) {
			seen.push_back(event.seen());
		}
		live.popups().clear();
		return seen;
	}
};

} // namespace deluge::ui::test::note_edit
