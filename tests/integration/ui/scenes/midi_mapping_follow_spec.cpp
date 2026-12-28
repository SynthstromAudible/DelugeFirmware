/// @file
/// @brief Mapped MIDI targets and MIDI follow reach the screen through the UI's receivers: a clip-mute mapping takes
///        SHIFT from the shell's shift, and what follow reads of the screen (the clip held or shown, SHIFT, whether
///        the written param is on screen) is the UI's answer. Each is shown refused and accepted.

#include "control/midi_dispatch.h"
#include "definitions_cxx.hpp"
#include "gui/ui/root_ui.h"
#include "gui/ui/shell_guest_services.h"
#include "gui/ui/shell_root_view.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "gui/views/automation_root.h"
#include "gui/views/performance_root.h"
#include "gui/views/session_root.h"
#include "hid/buttons.h"
#include "host/chains/params.h"
#include "io/midi/learned_midi.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "io/midi/ui_receivers.h"
#include "model/clip/clip.h"
#include "model/edits/clip_address_for.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_selection.h"
#include "model/song/song.h"
#include "modulation/params/param.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "ports/host_ports.h"
#include "project/mapping_table.h"
#include "project/param_address.h"
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/bind/ports/root_views.h"
#include "ui/scenes/performance/performance_scene.h"

#include <cstdint>

#include "gui/views/clip_transition_running.h"
#include "support/midi_live_group.h"
#include "support/received_midi.h"
#include "support/root_input.h"
#include "support/session_rig.h"

#include "support/session_song.h"
#include "support/song_fixture.h"

#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

using deluge::control::Edge;

/// @brief Whether SHIFT is held on the shell, set for as long as this lives.
struct ShellShift {
	explicit ShellShift(bool on) {
		deluge::gui::ui::installUiReceivers();
		deluge::gui::ui::shellRuntime().shell().lowering().toggle_shift(on, 0);
	}
	~ShellShift() { deluge::gui::ui::shellRuntime().shell().lowering().clear_shift_sticky(); }
	ShellShift(const ShellShift&) = delete;
	ShellShift& operator=(const ShellShift&) = delete;
};

/// @brief What a toggle left a playing clip as.
enum class Toggle : uint8_t { Untouched, Armed, Flipped };

Toggle toggle_of(const Clip& clip, bool was_active) {
	if (clip.activeIfNoSolo != was_active) {
		return Toggle::Flipped;
	}
	return clip.armState != ArmState::OFF ? Toggle::Armed : Toggle::Untouched;
}

/// @brief Press a clip-mute mapping for the song's first session clip, the song playing; what it did.
Toggle press_mute_mapping() {
	deluge::gui::ui::installUiReceivers();
	Clip& clip = *currentSong->live.clips.session_clips[0];
	deluge::ui::test::session::Rig::play();
	clip.activeIfNoSolo = true; // playing, so a press stops it: at the next launch point, or at once with SHIFT
	const bool was_active = clip.activeIfNoSolo;
	deluge::control::ui_receivers()->mapping(deluge::project::ClipMuteTarget{.clip_id = clip.id()}, Edge::Press);
	return toggle_of(clip, was_active);
}

enum class Held : uint8_t { No, Yes };

Held held_of(bool on) {
	return on ? Held::Yes : Held::No;
}

/// @brief Track 1's MIDI follow channel on DIN channel @p channel, for as long as this lives.
struct TrackOneChannel {
	static constexpr size_t kIndex = kNumMIDIFollowChannelTypes; // Track1, the first of the per-track channels
	LearnedMIDI saved = midiEngine.midiFollowChannelType[kIndex];
	explicit TrackOneChannel(uint8_t channel) {
		midiEngine.midiFollowChannelType[kIndex].clear();
		midiEngine.midiFollowChannelType[kIndex].cable = &MIDIDeviceManager::dinMIDIPorts;
		midiEngine.midiFollowChannelType[kIndex].channelOrZone = channel;
	}
	~TrackOneChannel() { midiEngine.midiFollowChannelType[kIndex] = saved; }
	TrackOneChannel(const TrackOneChannel&) = delete;
	TrackOneChannel& operator=(const TrackOneChannel&) = delete;
};

/// @brief What a launch CC left the song's session clips as: one changed at once, one armed, or none touched.
enum class Launch : uint8_t { Untouched, Armed, AtOnce };

/// @brief Send follow CC @p cc on track 1's channel, the song playing and every session clip playing and unarmed,
/// and soloing (@p soloing) or not first; what it did to the clips.
Launch send_launch_cc(uint8_t cc, bool soloing) {
	constexpr uint8_t kTrackChannel = 5;
	const TrackOneChannel track{kTrackChannel};
	deluge::gui::ui::installUiReceivers();
	deluge::ui::test::session::Rig::play();
	auto& clips = currentSong->live.clips.session_clips;
	for (int32_t i = 0; i < std::ssize(clips); i++) {
		clips[i]->activeIfNoSolo = true;
		clips[i]->soloingInSessionMode = soloing;
		clips[i]->armState = ArmState::OFF;
	}
	currentSong->reassessWhetherAnyClipsSoloing();
	bool thru = false;
	deluge::test::received::cc(deluge::test::group_of(MIDIDeviceManager::dinMIDIPorts), kTrackChannel, cc, 127, &thru);
	Launch launch = Launch::Untouched;
	for (int32_t i = 0; i < std::ssize(clips); i++) {
		const Clip& clip = *clips[i];
		if (!clip.activeIfNoSolo || clip.soloingInSessionMode != soloing) {
			launch = Launch::AtOnce;
		}
		else if (clip.armState != ArmState::OFF && launch == Launch::Untouched) {
			launch = Launch::Armed;
		}
	}
	for (int32_t i = 0; i < std::ssize(clips); i++) {
		clips[i]->soloingInSessionMode = false;
	}
	currentSong->reassessWhetherAnyClipsSoloing();
	return launch;
}

} // namespace

// clang-format off
describe midi_clip_mute_mapping("a clip-mute mapping pressed by MIDI", $ {
	it("arms a playing clip to stop at the next launch point while the song plays and SHIFT is up", _ {
		deluge::ui::test::session::Rig rig{deluge::ui::test::session::SongKind::EightClips};
		expect(press_mute_mapping()).to_equal(Toggle::Armed);
	});
	it("stops a playing clip at once when the shell's SHIFT is held", _ {
		deluge::ui::test::session::Rig rig{deluge::ui::test::session::SongKind::EightClips};
		ShellShift shift{true};
		expect(press_mute_mapping()).to_equal(Toggle::Flipped);
	});
});

describe midi_follow_view("what MIDI follow reads of the screen", $ {
	it("takes SHIFT from the shell's shift: up is not immediate", _ {
		deluge::gui::ui::installUiReceivers();
		expect(held_of(deluge::control::ui_receivers()->follow_view().immediate())).to_equal(Held::No);
	});
	it("takes SHIFT from the shell's shift, not legacy's: held is immediate", _ {
		ShellShift shift{true};
		expect(held_of(Buttons::isShiftButtonPressed())).to_equal(Held::No);
		expect(held_of(deluge::control::ui_receivers()->follow_view().immediate())).to_equal(Held::Yes);
	});
	it("selects the song view's held clip pad's clip, and none with no pad held", _ {
		deluge::ui::test::session::Rig rig{deluge::ui::test::session::SongKind::EightClips};
		deluge::gui::ui::installUiReceivers();
		currentSong->persistentView.songViewYScroll = 0;
		expect(deluge::gui::ui::shellRootView.open(deluge::ui::scenes::root_kind::kSession)).to_equal(true);
		auto& view = deluge::control::ui_receivers()->follow_view();
		const Clip* const none = view.selected_clip();
		deluge::ui::test::root_input::pad(3, 5, 64);
		const Clip* const held = view.selected_clip();
		deluge::ui::test::root_input::pad(3, 5, 0);
		// The release enters the clip: its transition runs out before the next example.
		for (int32_t i = 0; i < 200 && deluge::gui::clip_transition_running(); i++) {
			deluge::ui::test::root_input::tick();
		}
		expect(deluge::gui::clip_transition_running()).to_be_false();
		expect(none).to_be_null();
		expect(held).not_().to_be_null();
	});
	it("shows no written param on the song view, so the popup names it", _ {
		deluge::ui::test::session::Rig rig{deluge::ui::test::session::SongKind::EightClips};
		deluge::gui::ui::installUiReceivers();
		const deluge::project::ParamAddress address{};
		auto& view = deluge::control::ui_receivers()->follow_view();
		expect(held_of(view.shows_written_param(currentSong->live.clips.session_clips[0], address, 0))).to_equal(Held::No);
	});
	it("shows the written param in the automation editor on its clip and in the performance view's held column, so no popup names it", _ {
		namespace spec = deluge::ui::scenes::spec;
		namespace params = deluge::modulation::params;
		spec::SongFixture f = spec::make_synth_song();
		Song* const saved = currentSong;
		spec::make_current(f.song);
		f.song->setCurrentClip(f.clip);
		deluge::gui::ui::installUiReceivers();
		auto& view = deluge::control::ui_receivers()->follow_view();
		const deluge::project::ParamAddress lpf{
		    .owner = deluge::project::OwnerId::instrument(*f.instrument->id()),
		    .space = deluge::project::ParamSpace::ENGINE,
		    .id = deluge::bridge::paramIdOf(params::Kind::Patched, params::LOCAL_LPF_FREQ),
		    .clip_id = f.clip->id()};
		f.clip->selectedParam = deluge::bridge::pluginParamOf(params::Kind::Patched, params::LOCAL_LPF_FREQ);
		// The automation editor on the clip, editing its low-pass frequency
		const bool savedArranger = automation_on_arranger_view();
		automation_context_from(deluge::ui::scenes::bind::AutomationEntry::From::CLIP);
		seat_root(deluge::ui::scenes::root_kind::kAutomation);
		deluge::ui::scenes::automation::automation_scene().open(deluge::edits::clipAddressFor(*f.clip), &f.song->project);
		const Held automation = held_of(view.shows_written_param(f.clip, lpf, 5));
		nullifyUIs();
		// The performance view with its first column (the song's low-pass frequency) held, as a press leaves it
		const deluge::project::ParamAddress songLpf{.owner = deluge::project::OwnerId::song(),
		                                           .space = deluge::project::ParamSpace::ENGINE,
		                                           .id = deluge::host::chains::param::kLpfFrequency};
		auto& scene = deluge::ui::scenes::performance::performance_scene();
		scene.set_ports(&deluge::ports::host_ports());
		scene.reset();
		seat_root(deluge::ui::scenes::root_kind::kPerformance);
		(void)deluge::gui::ui::shellRootView.open(deluge::ui::scenes::root_kind::kPerformance);
		deluge::ui::test::root_input::pad(0, 4, 64);
		const Held performance = held_of(view.shows_written_param(f.clip, songLpf, 5));
		deluge::ui::test::root_input::pad(0, 4, 0);
		nullifyUIs();
		automation_context_from(savedArranger ? deluge::ui::scenes::bind::AutomationEntry::From::ARRANGEMENT
		                                      : deluge::ui::scenes::bind::AutomationEntry::From::CLIP);
		spec::make_current(saved);
		expect(automation).to_equal(Held::Yes, "the automation editor");
		expect(performance).to_equal(Held::Yes, "the performance view");
	});
});

describe midi_follow_launch_ccs("MIDI follow's mute and solo CCs on a track's channel, the song playing", $ {
	it("arms the track's playing clip to mute at the launch point with SHIFT up (CC 89)", _ {
		deluge::ui::test::session::Rig rig{deluge::ui::test::session::SongKind::EightClips};
		expect(send_launch_cc(89, false)).to_equal(Launch::Armed);
	});
	it("mutes the track's playing clip at once with the shell's SHIFT held (CC 89)", _ {
		deluge::ui::test::session::Rig rig{deluge::ui::test::session::SongKind::EightClips};
		ShellShift shift{true};
		expect(send_launch_cc(89, false)).to_equal(Launch::AtOnce);
	});
	it("arms the track's soloing clip to stop soloing at the launch point with SHIFT up (CC 90)", _ {
		deluge::ui::test::session::Rig rig{deluge::ui::test::session::SongKind::EightClips};
		expect(send_launch_cc(90, true)).to_equal(Launch::Armed);
	});
	it("stops the track's clip soloing at once with the shell's SHIFT held (CC 90)", _ {
		deluge::ui::test::session::Rig rig{deluge::ui::test::session::SongKind::EightClips};
		ShellShift shift{true};
		expect(send_launch_cc(90, true)).to_equal(Launch::AtOnce);
	});
});
// clang-format on

DELUGE_SPEC(midi_mapping_follow_spec, midi_clip_mute_mapping, midi_follow_view, midi_follow_launch_ccs)
