#pragma once
/// @file
/// @brief The arranger's differential rig: a song of the case's kind with an arrangement on it, the live legacy side
///        that drives `ArrangerView` through the device's own input paths, and the digests every side is compared on.
///
/// The model digest reads the song, the arranger's interaction memory the playback reads, and the undo log, never a
/// frame: each track's kind, name, arrangement mute, solo, arming and arrangement-record wish, and its instances with
/// their clips; the arrangement-only clips; the arrangement's scroll, zoom and row scroll; the follow mode; the
/// transport. A frame's model adds the view (which root, which UI, the animation under way), the tick squares the
/// view last sent beside the frame, and the LEDs. The frozen oracle carries all of it, so a later task that moves the
/// arranger's state compares against what legacy showed.

#include "support/differential/differential.h"
#include "support/note_edit_rig.h"
#include "support/popup_capture.h"
#include "support/session_rig.h"
#include "support/session_song.h"
#include "support/song_fixture.h"

#include "base/notify/notice_queue.h"
#include "gui/context_menu/audio_input_selector.h"
#include "gui/ui/load/instrument_load.h"
#include "gui/ui/notify_drain.h"
#include "gui/ui/shell_guest_services.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/session_model.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/shell_host_ui.h"
#include "gui/ui/shell_root_view.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/arranger_root.h"
#include "gui/views/arranger_view.h"
#include "gui/views/view.h"
#include "hid/buttons.h"
#include "hid/display/oled.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "hid/matrix/matrix_driver.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/instance_edits.h"
#include "model/model_stack.h"
#include "model/output.h"
#include "model/song/song.h"
#include "model/topology/render_instances.h"
#include "modulation/automation/record_events.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "playback/render_requests.h"
#include "processing/audio_output.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound_drum.h"
#include "ui/scenes/arranger/arranger_scene.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/menu/node_id.h"
#include "ui/scenes/menu/nodes/nodes.h"
#include "ui/scenes/session/session_scene.h"
#include "ui/widgets/core/input.h"
#include "unit/ui/gfx/support/pbm.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

/// @brief The input a new audio track takes, which the last input chosen sets (`model/song/song.cpp`, no header).
extern AudioInputChannel defaultAudioOutputInputChannel;

/// @brief The graphics routine's OLED step: the UIs' screens drawn into the panel when one asked (`gui/ui/ui.cpp`, no
///        header).
void doAnyPendingOLEDRendering();

/// @name `PadLEDs`' tick squares as the view last sent them (file-local in `hid/led/pad_leds.cpp`, no header).
/// @{
namespace PadLEDs {
extern uint8_t slowFlashColours[kDisplayHeight];
} // namespace PadLEDs
/// @}

namespace deluge::ui::test::arranger {

namespace diff = deluge::ui::test::differential;
namespace spec = deluge::ui::scenes::spec;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

/// @brief Which song a case plays on.
enum class SongKind : uint8_t {
	/// The boot song: one synth clip, no ::arrangement.
	BOOT,
	/// Tracks 0 synth, 1 kit, 2 MIDI, 3 CV, 4 and 5 audio, each with a session clip in section 0 (the synth a second
	/// in section 1); the synth's section-0 clip arranged at bar 0 for two loops, an arrangement-only clip at bar 8
	/// and an instance with no clip at bar 12; a kit and an audio-4 instance at bar 0. Zoomed to a bar a square and
	/// scrolled home, so column n is bar n and row n is track n.
	ARRANGED,
};

/// @brief The track whose name and kind a case's song gives each row (`ARRANGED`).
inline constexpr std::array<const char*, 6> kTrackNames{"SYNT001", "KIT000", "", "", "AUDIO 1", "AUDIO 2"};

/// @brief The song's bar, in ticks: a square at the arranged song's zoom.
[[nodiscard]] inline int32_t bar() {
	return static_cast<int32_t>(currentSong->getBarLength());
}

/// @brief Stop the spec: the rig was asked for a song it cannot make or does not hold, which no case can go on from.
[[noreturn]] inline void fixture_failure(const std::string& what) {
	std::fprintf(stderr, "arranger rig: %s\n", what.c_str());
	std::abort();
}

/// @brief The track at @p index in the song's order (row @p index at the arranged song's scroll).
[[nodiscard]] inline deluge::project::TrackId track(int32_t index) {
	const Output* const output = currentSong->getOutputFromIndex(index);
	if (output == nullptr || !output->id()) {
		fixture_failure(std::format("the song has no track {}", index));
	}
	return deluge::project::TrackId{*output->id()};
}

/// @brief The instances of the track at @p index, as the arranger reads them.
[[nodiscard]] inline std::vector<deluge::model::InstanceView> instances(int32_t index) {
	std::vector<deluge::model::InstanceView> out;
	if (const Output* const output = currentSong->getOutputFromIndex(index)) {
		for (const deluge::model::InstanceView v : deluge::model::instances_of(*currentSong, *output)) {
			out.push_back(v);
		}
	}
	return out;
}

/// @brief The session clip at @p index.
[[nodiscard]] inline deluge::project::ClipId session_clip(int32_t index) {
	return deluge::project::ClipId{currentSong->live.clips.session_clips[index]->id()};
}

/// @brief How many steps the undo log holds.
[[nodiscard]] inline int32_t undo_depth() {
	return session::undo_steps();
}

/// @brief A preset read off the card (a new track's, or a type change's) run to its end, as the app loop runs it.
inline void settle_loads() {
	session::settle_loads();
}

/// @brief One letter for a track's kind.
[[nodiscard]] inline char kind_letter(const Output& output) {
	switch (output.type) {
	case OutputType::SYNTH:
		return 's';
	case OutputType::KIT:
		return 'k';
	case OutputType::MIDI_OUT:
		return 'm';
	case OutputType::CV:
		return 'c';
	case OutputType::AUDIO:
		return 'a';
	default:
		return '?';
	}
}

/// @brief One letter for the clip an instance plays: `s` a session clip, `a` an arrangement-only clip, `-` none.
[[nodiscard]] inline char clip_kind_letter(const Clip* clip) {
	if (clip == nullptr) {
		return '-';
	}
	return clip->isArrangementOnlyClip() ? 'a' : 's';
}

/// @brief The instance last touched as legacy's arranger keeps it, in the digest's form: the track's index, the
///        position, the section, and the position a switch to the arrangement starts at.
[[nodiscard]] inline std::string legacy_last_digest() {
	return std::format("last={}/{}/{} apos={}", arrangerView.lastInteractedOutputIndex, arrangerView.lastInteractedPos,
	                   arrangerView.lastInteractedSection, arrangerView.lastInteractedArrangementPos);
}

/// @brief The scene's last touched instance in the digest's form: none read as legacy's -1, and as the first track.
[[nodiscard]] inline std::string scene_last_digest(const deluge::ui::scenes::arranger::LastInteraction& last) {
	return std::format("last={}/{}/{} apos={}", last.track_index.value_or(0), last.pos.value_or(-1), last.section,
	                   last.arrangement_pos.value_or(-1));
}

/// @brief The arrangement as the arranger edits it, and what the playback reads of the arranger's memory.
///
/// Per track in the song's order: its id, kind, name, arrangement mute (`M`), solo (`S`), arming (`A`) and wish to
/// record the arrangement (`W`), an audio track's input, then each instance's id, position, length, clip id and clip
/// kind. Then the arrangement-only clips (id, track, length, section), the arrangement's x scroll, zoom and row scroll,
/// the follow mode, the instance last touched (@p touched: legacy's `lastInteracted*` or the scene's, as track index,
/// position, section, and the position a switch to the arrangement starts at), the transport (state, the arrangement
/// playing, recording), the undo depth and the last undo step's type.
[[nodiscard]] inline std::string model_digest(std::string_view touched = legacy_last_digest()) {
	Song& song = *currentSong;
	std::string out = "tracks";
	int32_t index = 0;
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next, ++index) {
		out += std::format(" [{} t{} {} '{}' {}{}{}{}:", index, output->id().value_or(0), kind_letter(*output),
		                   output->name.c_str(), output->mutedInArrangementMode ? 'M' : '-',
		                   output->soloingInArrangementMode ? 'S' : '-', output->armedForRecording ? 'A' : '-',
		                   output->wantsToBeginArrangementRecording() ? 'W' : '-');
		if (output->type == OutputType::AUDIO) {
			out += std::format(" in={}", static_cast<int32_t>(static_cast<const AudioOutput*>(output)->inputChannel));
		}
		for (const deluge::model::InstanceView v : deluge::model::instances_of(song, *output)) {
			out += std::format(" i{}@{}+{}", std::to_underlying(v.id), v.pos, v.length);
			out += v.clip != nullptr ? std::format("c{}{}", v.clip->id(), clip_kind_letter(v.clip)) : std::string{"c-"};
		}
		out += ']';
	}
	out += " | aonly";
	for (const Clip* clip : song.live.clips.arrangement_only_clips) {
		out += std::format(" c{}/t{}/{}/{}", clip->id(), clip->output != nullptr ? clip->output->id().value_or(0) : 0,
		                   clip->loopLength(), clip->section());
	}
	const auto& persistent = song.persistentView;
	out += std::format(" | x={} zoom={} y={} follow={}", persistent.xScroll[NAVIGATION_ARRANGEMENT],
	                   persistent.xZoom[NAVIGATION_ARRANGEMENT], persistent.arrangementYScroll,
	                   persistent.arrangerAutoScrollModeActive ? 1 : 0);
	out += std::format(" | {}", touched);
	out += std::format(" | play={}{} rec={}", playbackHandler.playbackState,
	                   playbackHandler.playbackState != 0 && currentPlaybackMode == &::arrangement ? "a" : "",
	                   static_cast<int32_t>(playbackHandler.recording));
	const Action* last = actionLogger.firstAction[BEFORE];
	out += std::format(" | undo={} last={}", undo_depth(),
	                   last != nullptr ? std::format("{}", static_cast<int32_t>(last->type)) : std::string{"-"});
	return out;
}

/// @brief The view: the root and current UI (`ui_letter`, `p` the performance view, `a` the arranger or @p arranger,
///        the scene's root view), the animation under way (legacy's transition mode, `-` for none) and the current
///        clip's id. With @p arranger given, legacy's view reads `L`: a way back that lands on it, not on the scene's
///        root view, differs from legacy's frames.
[[nodiscard]] inline std::string view_digest(const UI* arranger = nullptr) {
	const auto letter = [&](const UI* ui) {
		if (arranger != nullptr && ui == &arrangerView) {
			return 'L';
		}
		return ui == &performanceView ? 'p' : ui != nullptr && ui == arranger ? 'a' : note_edit::ui_letter(ui);
	};
	std::string anim = "-";
	for (const uint32_t mode : {UI_MODE_EXPLODE_ANIMATION, UI_MODE_IMPLODE_ANIMATION, UI_MODE_AUDIO_CLIP_EXPANDING,
	                            UI_MODE_AUDIO_CLIP_COLLAPSING, UI_MODE_ANIMATION_FADE}) {
		if (isUIModeActive(mode)) {
			anim = std::format("{:x}", mode);
		}
	}
	const Clip* const clip = currentSong->getCurrentClip();
	return std::format("root={} ui={} anim={} clip={}", letter(getRootUI()), letter(getCurrentUI()), anim,
	                   clip != nullptr ? std::format("c{}", clip->id()) : std::string{"-"});
}

/// @brief The tick squares the view last sent beside the frame: per row from the bottom, the square (255 none) and its
///        colour (0 normal, 1 muted, 2 recording).
[[nodiscard]] inline std::string ticks_digest() {
	std::string out = "ticks=";
	for (int32_t y = 0; y < kDisplayHeight; ++y) {
		out += std::format("{}{}/{}", y == 0 ? "" : " ", PadLEDs::slowFlashSquares[y], PadLEDs::slowFlashColours[y]);
	}
	return out;
}

namespace detail {

/// @brief @p clip arranged on its track at @p pos for @p length, filed with no undo step.
/// @return The instance's id.
inline deluge::project::InstanceId arrange(Song& song, Output& output, Clip* clip, int32_t pos, int32_t length) {
	if (!output.id()) {
		fixture_failure(std::format("the track for the instance at {} has no id", pos));
	}
	const deluge::project::TrackId track{*output.id()};
	deluge::edits::Context ctx{song, song.project};
	deluge::edits::AddInstance add{
	    track,
	    {.clip = clip != nullptr ? std::optional{deluge::project::ClipId{clip->id()}} : std::nullopt,
	     .pos = pos,
	     .length = length}};
	const Error error = deluge::edits::apply(ctx, add, nullptr);
	if (error != Error::NONE || !add.added()) {
		fixture_failure(std::format("the instance at {} on track {} was refused", pos, std::to_underlying(track)));
	}
	return *add.added();
}

/// @brief @p outputs as the song's track order, first to last, each with its hue.
inline void order_tracks(Song& song, std::span<Output* const> outputs) {
	for (size_t i = 0; i < outputs.size(); ++i) {
		outputs[i]->next = i + 1 < outputs.size() ? outputs[i + 1] : nullptr;
		outputs[i]->setColour(static_cast<int16_t>(1 + 23 * i));
	}
	song.live.media.first_output = outputs.front();
}

/// @brief The arranged song (`SongKind::ARRANGED`) built into @p f, current, its arrangement filed with no undo step.
inline void build_arranged(spec::SongFixture& f) {
	f = spec::make_synth_song();
	Song* const song = f.song;
	auto* const synth = static_cast<SoundInstrument*>(f.instrument);
	synth->name = kTrackNames[0];
	Clip* const synth_b = session::detail::add_clip_on_same_output(song, f.clip, 1);
	InstrumentClip* const kit = session::detail::add_instrument_clip(song, OutputType::KIT, 0);
	spec::SongFixture kit_fixture{.song = song, .clip = kit, .instrument = static_cast<Instrument*>(kit->output)};
	(void)spec::add_drum<SoundDrum>(kit_fixture);
	kit->output->name = kTrackNames[1];
	InstrumentClip* const midi = session::detail::add_instrument_clip(song, OutputType::MIDI_OUT, 0);
	InstrumentClip* const cv = session::detail::add_instrument_clip(song, OutputType::CV, 0);
	AudioClip* const audio_1 = session::detail::add_audio_clip(song, 0);
	AudioClip* const audio_2 = session::detail::add_audio_clip(song, 0);
	audio_1->output->name = kTrackNames[4];
	audio_2->output->name = kTrackNames[5];
	const std::array<Output*, 6> order{synth, kit->output, midi->output, cv->output, audio_1->output, audio_2->output};
	order_tracks(*song, order);
	spec::make_current(song);
	song->setCurrentClip(f.clip);
	for (Clip* clip : song->live.clips.session_clips) {
		if (clip->output->getActiveClip() == nullptr) {
			alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
			(void)clip->output->setActiveClip(setupModelStackWithTimelineCounter(memory, song, clip),
			                                  PgmChangeSend::NEVER);
		}
	}
	song->persistentView.sessionLayout = SessionLayoutType::SessionLayoutTypeRows;
	song->persistentView.songViewYScroll = std::ssize(song->live.clips.session_clips) - kDisplayHeight;
	deluge::model::clip_writes::adopt_all(*song);
	deluge::bridge::refresh_topology(*song);
	// The synth's two clips hold notes: a type change refuses a track whose clips are not empty.
	note_edit::detail::add_notes(f, false);
	spec::SongFixture synth_b_fixture{.song = song, .clip = static_cast<InstrumentClip*>(synth_b), .instrument = synth};
	note_edit::detail::add_notes(synth_b_fixture, false);
	const int32_t one_bar = static_cast<int32_t>(song->getBarLength());
	(void)arrange(*song, *synth, f.clip, 0, 2 * f.clip->loopLength());
	const deluge::project::InstanceId white = arrange(*song, *synth, f.clip, 8 * one_bar, f.clip->loopLength());
	Action* step = nullptr;
	if (::arrangement.doUniqueCloneOnClipInstance(*synth, white, -1, true, &step) != Error::NONE) {
		fixture_failure("bar 8's instance was not made arrangement-only");
	}
	(void)arrange(*song, *synth, nullptr, 12 * one_bar, one_bar);
	(void)arrange(*song, *kit->output, kit, 0, kit->loopLength());
	(void)arrange(*song, *audio_1->output, audio_1, 0, audio_1->loopLength());
	song->setCurrentClip(f.clip);
}

/// @brief The arrangement shown from its start at a bar a square, its rows from the first track, not followed, and the
///        song not entered from the arranger.
inline void home_arrangement(Song& song) {
	song.persistentView.xScroll[NAVIGATION_ARRANGEMENT] = 0;
	song.persistentView.xZoom[NAVIGATION_ARRANGEMENT] = static_cast<int32_t>(song.getBarLength());
	song.persistentView.arrangementYScroll = 0;
	song.persistentView.arrangerAutoScrollModeActive = false;
	song.persistentView.lastClipInstanceEnteredStartPos = -1;
}
} // namespace detail

/// @brief A song of the case's kind, current, the transport stopped and the undo log empty. `reseed()` puts a fresh
///        one in its place, so every case starts from the same model.
struct Rig {
	spec::SongFixture f{};
	Song* const saved_song = currentSong;
	PlaybackMode* const saved_playback_mode = currentPlaybackMode;

	explicit Rig(SongKind kind = SongKind::ARRANGED) {
		currentPlaybackMode = &::session;
		// The application's node numbering: a menu the arranger opens refuses a node numbered 0.
		(void)deluge::ui::scenes::menu::assign_node_ids(deluge::ui::scenes::menu::nodes::kAllRoots);
		reseed(kind);
	}
	Rig(const Rig&) = delete;
	Rig& operator=(const Rig&) = delete;
	~Rig() {
		stop();
		view.releaseActiveModControllable();
		nullifyUIs();
		actionLogger.deleteAllLogs();
		spec::make_current(saved_song);
		currentPlaybackMode = saved_playback_mode;
		retire(f.song);
	}

	/// @brief A fresh song of @p kind in place of the last, the transport stopped and the undo log empty.
	void reseed(SongKind kind) {
		stop();
		playbackHandler.recording = RecordingMode::OFF;
		actionLogger.deleteAllLogs();
		deluge::gui::session_model::restart_track_hues();
		Song* const previous = f.song;
		// A new audio track's input as a boot with no audio track picks it (left), not the one the last case chose nor
		// one read off the song being replaced, which is still the current song while this one is built.
		defaultAudioOutputInputChannel = AudioInputChannel::LEFT;
		if (kind == SongKind::BOOT) {
			session::build_song(f, session::SongKind::Boot);
		}
		else {
			detail::build_arranged(f);
		}
		detail::home_arrangement(*f.song);
		actionLogger.deleteAllLogs();
		::session.cancelAllArming();
		::session.cancelAllLaunchScheduling();
		::session.lastSectionArmed = 255;
		::session.numRepeatsTilLaunch = 0;
		nullifyUIs();
		view.setActiveModControllableTimelineCounter(f.song, false);
		retire(previous);
	}

	/// @brief Start the song on the internal clock, as PLAY does, with no count-in: from the arrangement's start when
	///        the arranger is the root.
	static void play() { playbackHandler.setupPlaybackUsingInternalClock(0, false); }
	/// @brief Stop the transport, if it runs.
	static void stop() {
		if (playbackHandler.playbackState != 0) {
			playbackHandler.endPlayback();
		}
	}
	/// @brief The transport's ticks due by @p now actioned in time order, each at its own time, as the audio routine
	///        actions them while it renders: the play position moves, instances start and stop, and the arrangement's
	///        end stops it.
	static void run_ticks_until(uint32_t now) {
		for (int32_t n = 0; n < 100'000 && playbackHandler.isEitherClockActive() && !playbackHandler.ticksHeld(); ++n) {
			uint32_t next = now + 1;
			bool swung = false;
			if (playbackHandler.isInternalClockActive()) {
				next = static_cast<uint32_t>(playbackHandler.timeNextTimerTickBig >> 32);
			}
			if (playbackHandler.swungTickScheduled
			    && static_cast<int32_t>(playbackHandler.scheduledSwungTickTime - next) < 0) {
				next = playbackHandler.scheduledSwungTickTime;
				swung = true;
			}
			if (static_cast<int32_t>(next - now) > 0) {
				break;
			}
			AudioEngine::audioSampleTimer = next;
			if (swung) {
				playbackHandler.actionSwungTick();
				playbackHandler.scheduleSwungTick();
			}
			else {
				playbackHandler.actionTimerTick();
			}
		}
		AudioEngine::audioSampleTimer = now;
	}

private:
	/// @brief @p old, a song this rig made and has replaced, freed as the app frees a replaced song.
	void retire(Song* old) const {
		if (old != nullptr && old != saved_song && old != currentSong) {
			AudioEngine::retire(old);
			AudioEngine::awaitRetired();
		}
	}
};

/// @brief Seconds pass between visits on the device, so whatever an earlier case armed has expired by the next.
inline constexpr uint32_t kGapBetweenCasesMs = 10'000;

/// @brief The legacy UI timers the arranger and the views it opens arm, beyond the note-editing views' own
///        (`note_edit::kRigTimers`): learn's flash and the LED blinks.
inline constexpr std::array kArrangerTimers{TimerName::MIDI_LEARN_FLASH, TimerName::LED_BLINK,
                                            TimerName::LED_BLINK_TYPE_1};

/// @brief Every timer the rig runs due by @p now, in the order they fall due, each at its own time, as the device's
///        timer routine would have run them across the wait.
inline void run_timers_until(uint32_t now) {
	view.handleParamAutomationNotice();
	for (int32_t fired = 0; fired < 4096; ++fired) {
		std::optional<TimerName> earliest;
		int32_t earliest_lead = 0;
		const auto consider = [&](TimerName name) {
			const Timer& timer = uiTimerManager.getTimer(name);
			const auto lead = static_cast<int32_t>(timer.triggerTime - now);
			if (timer.active && lead < 0 && (!earliest || lead < earliest_lead)) {
				earliest = name;
				earliest_lead = lead;
			}
		};
		std::ranges::for_each(note_edit::kRigTimers, consider);
		std::ranges::for_each(kArrangerTimers, consider);
		if (!earliest) {
			break;
		}
		Timer& timer = uiTimerManager.getTimer(*earliest);
		timer.active = false;
		Rig::run_ticks_until(timer.triggerTime + 1);
		switch (*earliest) {
		case TimerName::MIDI_LEARN_FLASH:
			view.midiLearnFlash();
			break;
		case TimerName::LED_BLINK:
		case TimerName::LED_BLINK_TYPE_1:
			indicator_leds::ledBlinkTimeout(std::to_underlying(*earliest) - std::to_underlying(TimerName::LED_BLINK));
			break;
		default:
			note_edit::run_timer(*earliest);
			break;
		}
	}
	Rig::run_ticks_until(now);
}

inline deluge::gui::ui::ShellRootView<deluge::ui::scenes::arranger::ArrangerScene>& scene_root();

/// @brief The arranger's root view, driven as the device's input reaches it (buttons through `Buttons::buttonAction`,
///        pads through `MatrixDriver::padAction`, encoders to the current UI as legacy's encoder routine routes them),
///        ticked through its UI timers and its graphics routine, and read back through the root's render hooks: its
///        pads and sidebar under `PadLEDs`' greyout, and the current UI's OLED (the shell's, for the guest or a hosted
///        root). The root is legacy's `ArrangerView` (`LegacySide`) or the scene's root view (`SceneSide`).
///
/// A button runs `Buttons::buttonAction`'s global section before the view (the held state, sticky shift, the cross
/// screen release's use, BACK's long-press timer, and PLAY, RECORD and SHIFT when the view leaves them), so the scene's
/// root view takes its buttons through that same section, as on the device.
class RootSide : public diff::Side {
public:
	/// @brief Which root the side drives.
	enum class Root : uint8_t { LEGACY, SCENE };

	RootSide(Rig& rig, Root root)
	    : rig_(rig), root_(root), idle_ms_(deluge::gui::ui::shellRuntime().shell().screensaver_idle_ms()),
	      flash_cursor_(PadLEDs::flashCursor) {
		deluge::gui::ui::shellRuntime().shell().set_screensaver_idle_ms(0);
	}
	~RootSide() override {
		Rig::stop();
		deluge::gui::ui::shellRuntime().shell().set_screensaver_idle_ms(idle_ms_);
		nullifyUIs();
		deluge::gui::ui::shellRuntime().shell().stack().reset();
		deluge::gui::ui::shellRuntime().setRootHost(nullptr);
		uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);
		deluge::gui::ui::wireShellGuestServices();
		deluge::ui::scenes::session::session_scene().reset();
		deluge::ui::scenes::arranger::arranger_scene().reset();
		arrangerHostOn(nullptr);
		AudioEngine::audioSampleTimer = saved_samples_;
		PadLEDs::flashCursor = flash_cursor_;
	}
	RootSide(const RootSide&) = delete;
	RootSide& operator=(const RootSide&) = delete;

	/// @brief The song the next case plays on, and whether it plays from the start.
	SongKind song = SongKind::ARRANGED;
	bool playing = false;
	/// @brief Whether each frame's model carries the transition store's rows (`note_edit::store_digest`).
	bool record_store = false;
	/// @brief Whether the loads a case asks for land across its waits (a type change, a new track, a preset step).
	bool settle = false;
	/// @brief Run on the fresh song before the case begins, when a case sets it.
	void (*prepare)() = nullptr;
	/// @brief Whether a step that leaves the arranger (a clip entered, another root opened, a UI opened over it) is
	///        followed at once by the arranger opened again as the root (`back_to_arranger`): a walk stays on the view
	///        it walks.
	bool stay_in_arranger = false;

	/// @brief The popups this side records.
	[[nodiscard]] spec::PopupCapture& popups() { return popups_; }

	void enter() override {
		deluge::gui::ui::shellRuntime().shell().discard_pending_input();
		display->cancelPopup();
		for (uint8_t b = 1; b < static_cast<uint8_t>(ButtonId::Count); ++b) {
			session::legacy_hold(static_cast<ButtonId>(b), false);
		}
		::Buttons::considerCrossScreenReleaseForCrossScreenMode = false;
		for (auto& column : matrixDriver.padStates) {
			std::ranges::fill(column, false);
		}
		session::reset_legacy_leds();
		for (const TimerName t : note_edit::kRigTimers) {
			uiTimerManager.unsetTimer(t);
		}
		for (const TimerName t : kArrangerTimers) {
			uiTimerManager.unsetTimer(t);
		}
		currentUIMode = UI_MODE_NONE;
		view.midiLearnFlashOn = false;
		view.knobFocus().vu_meter = false; // a case that shows the VU meter leaves the next none
		::PadLEDs::greyoutCols = 0;
		::PadLEDs::greyoutRows = 0;
		std::ranges::fill(::PadLEDs::slowFlashSquares, 255);
		std::ranges::fill(::PadLEDs::slowFlashColours, 0);
		PadLEDs::flashCursor = FLASH_CURSOR_SLOW;
		std::memset(PadLEDs::imageStore, 0, sizeof(PadLEDs::imageStore));
		nullifyUIs();
		deluge::gui::ui::shellRuntime().shell().stack().reset();
		deluge::ui::scenes::menu_scene().reset_process_state();
		base_samples_ = AudioEngine::audioSampleTimer + kGapBetweenCasesMs * kSamplesPerMs;
		AudioEngine::audioSampleTimer = base_samples_;
		// The arranger's latches (its held pad, its press memory, its auto-scroll): a fresh view, as static
		// initialisation constructs it, and a fresh audio input selector, which learn opens and which keeps its scroll
		// from one opening to the next.
		std::destroy_at(&arrangerView);
		std::construct_at(&arrangerView);
		if (root_ == Root::SCENE) {
			// A fresh scene, as legacy's side constructs a fresh view: what outlives a gesture but not the view (the
			// instance last touched) starts over with each case. Its ports and services are wired below.
			auto& scene = deluge::ui::scenes::arranger::arranger_scene();
			std::destroy_at(&scene);
			std::construct_at(&scene);
		}
		// The view legacy's code roots the arranger as: this side's.
		arrangerHostOn(root_ == Root::SCENE ? &scene_root() : nullptr);
		std::destroy_at(&deluge::gui::context_menu::audioInputSelector);
		std::construct_at(&deluge::gui::context_menu::audioInputSelector);
		rig_.reseed(song);
		drain(); // the last case's playback seen to end, with no root to tell
		// The transport's stop above lit its LEDs from the last case's record mode.
		session::reset_legacy_leds();
		// A load the last case left in flight is dropped on the fresh song, so none lands in this one.
		settle_loads();
		if (prepare != nullptr) {
			prepare();
		}
		deluge::gui::ui::wireShellGuestServices();
		changeRootUI(&root());
		if (playing) {
			Rig::play();
		}
		drain();
		// A first graphics routine and the drain after it: the tempo shown is the song's, so the routine's watch for a
		// tempo change starts every case from this song's, not from the last case's.
		root().graphicsRoutine();
		drain();
		popups_.clear();
		last_ms_ = diff::kFirstFrameMs;
	}

	void feed(const diff::Step& s, uint32_t at_ms) override {
		advance(at_ms);
		// The input is a job, and the app loop's two steps before every job run before it: what the render asked for
		// applied, then what it recorded taken into the model the input reads (a take's instances, its recorded values
		// and the RECORD step they belong to). The loop's steps after a job (the lanes published, the topology
		// refreshed, the undo log settled) are not run here.
		deluge::playback::applyRenderRequests();
		deluge::modulation::commitBeforeJob(*currentSong);
		const bool from_automation_arranger = getRootUI() == &automationView && automationView.onArrangerView;
		switch (s.kind) {
		case diff::Step::Kind::Button:
			(void)::Buttons::buttonAction(session::legacy_button(s.button), s.down);
			break;
		case diff::Step::Kind::Pad:
			(void)matrixDriver.padAction(s.x, s.y, s.down ? 64 : 0);
			break;
		case diff::Step::Kind::Encoder:
			turn(*getCurrentUI(), s.encoder, s.detents);
			break;
		}
		settle_ui();
		drain();
		// The automation view (another lane's) roots the arranger by legacy's name, which is the scene's root view
		// once the arranger is its scene: on the scene's side, its way back lands there.
		if (root_ == Root::SCENE && from_automation_arranger && getRootUI() == &arrangerView) {
			changeRootUI(&root());
			drain();
		}
		if (stay_in_arranger) {
			back_to_arranger(root());
		}
	}

	[[nodiscard]] diff::Frame frame(uint32_t at_ms) override {
		// The UI timers and the transport's ticks due across the wait, in the order they fall due.
		run_timers_until(base_samples_ + at_ms * kSamplesPerMs);
		if (settle && at_ms - last_ms_ >= session::LoadSettler::kWaitMs) {
			settle_loads();
		}
		last_ms_ = at_ms;
		settle_ui();
		drain();
		if (getRootUI() == &root()) {
			root().graphicsRoutine();
			if (root_ == Root::SCENE && getCurrentUI() == &root()) {
				// A slide ends at once, as `settle_ui` ends legacy's: legacy's frames are drawn settled.
				deluge::ui::scenes::arranger::arranger_scene().finish_slides();
				// The graphics routine's whole-screen render, which the view's root hears of.
				::doAnyPendingOLEDRendering();
				(void)root().timerCallback(); // the shell's frame drawn now, as its tick draws it
			}
		}
		diff::Frame out;
		UI* const ui = getCurrentUI();
		RootUI* const root = getRootUI();
		if (shell_drawn(ui) || ui == &performanceView) {
			deluge::hid::display::OLED::clearMainImage();
			deluge::gui::ui::shellRuntime().copyOled(deluge::hid::display::OLED::main);
		}
		else {
			// The panel as the device shows it: a view draws some screens straight into it (a held instance's or
			// track's name), and asks for the rest, which the graphics routine draws.
			::doAnyPendingOLEDRendering();
		}
		out.oled = page_major_to_pbm(deluge::hid::display::OLED::main.bytes().data(), 128, 48);
		std::memset(PadLEDs::image, 0, sizeof(PadLEDs::image));
		if (root != nullptr) {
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
		if (root_ == Root::SCENE) {
			const auto& scene = deluge::ui::scenes::arranger::arranger_scene();
			// The LEDs the scene declares blink on the shell, which turns the indicator on and off while it ticks:
			// while the scene's view is the current UI.
			session::g_digest_shell_blinks = getCurrentUI() == &this->root();
			out.model = std::format("{} | {} | {} | leds={}", model_digest(scene_last_digest(scene.last_interaction())),
			                        view_digest(&this->root()), ticks_digest(), session::legacy_leds());
			session::g_digest_shell_blinks = false;
		}
		else {
			out.model = std::format("{} | {} | {} | leds={}", model_digest(), view_digest(), ticks_digest(),
			                        session::legacy_leds());
		}
		if (record_store) {
			out.model += "\n" + note_edit::store_digest();
		}
		out.popups = diff::popups_text(popups_.events());
		popups_.clear();
		return out;
	}

	/// @brief The app loop's drain, as it runs after input and before each frame: the playback start and stop hooks it
	///        dispatches to the root, the redraws the model's changes ask for, the count-in, and the notices shown on
	///        legacy's display (the popup capture records each once).
	static void drain() { drain_notifications(); }

	/// @brief The arranger (@p arranger) opened again as the root when a step has left it: every UI over it taken down,
	///        an animation under way dropped, and the arranger opened as the app opens a root.
	static void back_to_arranger(RootUI& arranger) {
		const bool animating = isUIModeActive(UI_MODE_EXPLODE_ANIMATION) || isUIModeActive(UI_MODE_IMPLODE_ANIMATION)
		                       || isUIModeActive(UI_MODE_ANIMATION_FADE) || isUIModeActive(UI_MODE_AUDIO_CLIP_EXPANDING)
		                       || isUIModeActive(UI_MODE_AUDIO_CLIP_COLLAPSING);
		if (getRootUI() == &arranger && getCurrentUI() == &arranger && !animating) {
			return;
		}
		deluge::gui::ui::shellRuntime().shell().stack().reset();
		nullifyUIs();
		currentUIMode = UI_MODE_NONE;
		uiTimerManager.unsetTimer(TimerName::MATRIX_DRIVER);
		PadLEDs::explodeAnimationTargetUI = nullptr;
		deluge::gui::ui::wireShellGuestServices();
		changeRootUI(&arranger);
	}

private:
	/// @brief The root this side drives.
	[[nodiscard]] RootUI& root() const;
	/// @brief Whether @p ui draws through the shell: the guest, a hosted root, the scene's own.
	[[nodiscard]] static bool shell_drawn(const UI* ui);

	static constexpr uint32_t kSamplesPerMs = 44;

	/// @brief The clock at @p at_ms, the transport's ticks due by then actioned.
	void advance(uint32_t at_ms) const { Rig::run_ticks_until(base_samples_ + at_ms * kSamplesPerMs); }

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
			// The tempo encoder goes to the transport, not the view, in the arranger.
			playbackHandler.tempoEncoderAction(detents, ::Buttons::isButtonPressed(deluge::hid::button::TEMPO_ENC),
			                                   ::Buttons::isShiftButtonPressed());
			break;
		default:
			break;
		}
	}

	/// @brief What runs after input on the device before the next frame: the guest's or a hosted root's tick, the root
	///        opens a press asked for, and the scroll and zoom slides ended (`PadLEDs` ends them within a frame or two;
	///        nothing here runs those frames, and legacy refuses input meanwhile): a scroll as its end runs it, through
	///        the root's `scrollFinished`.
	static void settle_ui() {
		for (int32_t i = 0; i < 4; ++i) {
			UI* const ui = getCurrentUI();
			if (shell_drawn(ui) || ui == &performanceView) {
				(void)ui->timerCallback();
			}
			deluge::gui::shell_host::dispatchRootViewOpens();
			if (getCurrentUI() == ui) {
				break;
			}
		}
		if (isUIModeActive(UI_MODE_HORIZONTAL_ZOOM)) {
			exitUIMode(UI_MODE_HORIZONTAL_ZOOM);
		}
		if (isUIModeActive(UI_MODE_HORIZONTAL_SCROLL)) {
			if (TimelineView* const timeline = getRootUI() != nullptr ? getRootUI()->toTimelineView() : nullptr) {
				timeline->scrollFinished();
			}
			else {
				exitUIMode(UI_MODE_HORIZONTAL_SCROLL);
			}
		}
	}

	Rig& rig_;
	Root root_;
	spec::PopupCapture popups_;
	uint32_t idle_ms_;
	uint8_t flash_cursor_;
	uint32_t saved_samples_ = AudioEngine::audioSampleTimer;
	uint32_t base_samples_ = 0;
	uint32_t last_ms_ = 0;
};

/// @brief The live legacy arranger, `ArrangerView`.
class LegacySide final : public RootSide {
public:
	explicit LegacySide(Rig& rig) : RootSide(rig, Root::LEGACY) {}
};

/// @brief `ArrangerScene` on a root view of its own over the firmware's one shell (the arranger's view, hosted, as the
///        device will root it): fed through the device's input paths as legacy is, so the global button section runs
///        before it, and the status column goes live at the press.
class SceneSide final : public RootSide {
public:
	explicit SceneSide(Rig& rig) : RootSide(rig, Root::SCENE) {}
};

/// @brief What the scene's root view does to the shared legacy `View` as its focus comes back: the automation view's
///        arranger context over, the knobs on the song unless an instance is held, the LEDs a clip view lit put out,
///        and the song played from the arrangement.
inline void scene_root_focus() {
	automationView.onArrangerView = false; // the automation view's arranger context is over
	view.focusRegained();
	if (!deluge::ui::scenes::arranger::arranger_scene().held_instance()) {
		view.setActiveModControllableTimelineCounter(currentSong);
	}
	indicator_leds::setLedState(IndicatorLED::BACK, false);
	indicator_leds::setLedState(IndicatorLED::SCALE_MODE, false);
	indicator_leds::setLedState(IndicatorLED::KEYBOARD, false);
	currentSong->persistentView.lastClipInstanceEnteredStartPos = 0;
	arrangerPadsIntoFadeStore(); // an implode's fade ends on the scene's pads
}

/// @brief The scene's root view's graphics routine: the compressor's LEDs, the VU meter, the screen drawn again once
///        the tempo it shows has moved by more than half a beat a minute, and the scene's tick squares sent beside the
///        frame. The tempo rule is `main`'s session screen's (`SessionView::displayPotentialTempoChange`): none under
///        an instance held alone (X held over it does not count) or a permanent popup, and the tempo it compares with
///        is the one a whole-screen render of the song's screen last drew (`renderViewDisplay`), or the last one this
///        routine drew since.
inline void scene_root_graphics() {
	static float shown_tempo = 0;
	auto& scene = deluge::ui::scenes::arranger::arranger_scene();
	// That render drew the song's tempo as it stands; the scene's screen, which the render does not redraw, draws it so
	// too.
	if (scene.take_song_screen_rendered()) {
		const float tempo = playbackHandler.calculateBPM(playbackHandler.getTimePerInternalTickFloat());
		if (tempo != shown_tempo) {
			deluge::base::notify::raise(deluge::base::notify::Dirty::Oled);
			deluge::gui::ui::ShellRuntime::armTickSoon();
		}
		shown_tempo = tempo;
	}
	deluge::gui::shell_host::updateCompressorLeds();
	view.potentiallyRenderAndSendVUMeter();
	if (PadLEDs::flashCursor != FLASH_CURSOR_OFF) {
		const auto ticks = scene.frame_ticks();
		std::array<uint8_t, kDisplayHeight> squares{};
		std::array<uint8_t, kDisplayHeight> colours{};
		for (size_t y = 0; y < squares.size(); ++y) {
			squares[y] = ticks[y].col;
			colours[y] = std::to_underlying(ticks[y].colour);
		}
		PadLEDs::setTickSquares(squares.data(), colours.data());
	}
	// Not under an instance held alone, whose tempo shows in a popup, nor under a permanent popup.
	if (scene.holding_instance_alone() || getCurrentUI() != getRootUI()
	    || deluge::hid::display::OLED::isPermanentPopupPresent()) {
		return;
	}
	if (const float tempo = playbackHandler.calculateBPMForDisplay(); std::abs(tempo - shown_tempo) > 0.5f) {
		shown_tempo = tempo;
		deluge::base::notify::raise(deluge::base::notify::Dirty::Oled);
		deluge::gui::ui::ShellRuntime::armTickSoon();
	}
}

/// @brief The scene's root view: `ArrangerScene` hosted on the firmware's shell with the arranger's traits.
inline deluge::gui::ui::ShellRootView<deluge::ui::scenes::arranger::ArrangerScene>& scene_root() {
	static deluge::gui::ui::ShellRootView<deluge::ui::scenes::arranger::ArrangerScene> root{
	    &deluge::ui::scenes::arranger::arranger_scene, deluge::ui::scenes::arranger::kArrangerSceneKind,
	    deluge::gui::ui::RootViewTraits{.type = UIType::ARRANGER,
	                                    .knobs = UIModControllableContext::SONG,
	                                    .clip_minder = false,
	                                    .triplets = false,
	                                    .graphics_routine = &scene_root_graphics},
	    &scene_root_focus};
	return root;
}

inline RootUI& RootSide::root() const {
	return root_ == Root::SCENE ? static_cast<RootUI&>(scene_root()) : static_cast<RootUI&>(arrangerView);
}

inline bool RootSide::shell_drawn(const UI* ui) {
	return note_edit::shell_drawn(ui) || ui == &scene_root();
}

} // namespace deluge::ui::test::arranger
