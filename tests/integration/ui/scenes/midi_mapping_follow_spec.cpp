/// @file
/// @brief Mapped MIDI targets and MIDI follow reach the screen through the UI's receivers: a clip-mute mapping takes
///        SHIFT from the shell's shift, and what follow reads of the screen (the clip held or shown, SHIFT, whether
///        the written param is on screen) is the UI's answer. Each is shown refused and accepted.

#include "control/midi_dispatch.h"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_guest_services.h"
#include "gui/ui/shell_runtime.h"
#include "gui/views/session_root.h"
#include "hid/buttons.h"
#include "io/midi/ui_receivers.h"
#include "model/clip/clip.h"
#include "model/song/song.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "project/mapping_table.h"
#include "project/param_address.h"

#include <cstdint>

#include "support/session_rig.h"

#include "support/session_song.h"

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
		expect(sessionView.opened()).to_be_true();
		auto& view = deluge::control::ui_receivers()->follow_view();
		const Clip* const none = view.selected_clip();
		(void)sessionView.padAction(3, 5, 64);
		(void)sessionView.timerCallback();
		const Clip* const held = view.selected_clip();
		(void)sessionView.padAction(3, 5, 0);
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
});
// clang-format on

DELUGE_SPEC(midi_mapping_follow_spec, midi_clip_mute_mapping, midi_follow_view)
