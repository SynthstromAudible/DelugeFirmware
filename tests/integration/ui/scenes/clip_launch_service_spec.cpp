/// @file
/// @brief `services::ClipLaunch`'s grammar against a recording `LaunchActions`: which press calls which action.

#include "gui/l10n/l10n.h"
#include "gui/l10n/strings.h"
#include "project/clip_address.h"
#include "project/launch_style.h"
#include "project/topology/ids.h"
#include "project/track_kind.h"
#include "support/popup_capture.h"
#include "ui/scenes/bind/ports/launch_actions.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/session_facts.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/services/clip_launch.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "ui/widgets/core/input.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

using deluge::project::ClipAddress;
using deluge::project::TrackId;
using deluge::project::TrackKind;
using deluge::ui::scenes::services::ClipLaunch;
using deluge::ui::shell::ButtonId;
using deluge::ui::shell::ButtonSet;
using deluge::ui::shell::UiContext;
namespace bind = deluge::ui::scenes::bind;

namespace {

/// @brief Records every action as a line.
struct RecordingLaunch final : bind::LaunchActions {
	std::vector<std::string> calls;
	bool cycles = true; ///< what a section cycle answers: false while the song records to the arrangement
	void toggle(ClipAddress c, bool immediate) override {
		calls.push_back("toggle " + std::to_string(c.clip_id) + (immediate ? " now" : ""));
	}
	void solo(ClipAddress c, bool immediate) override {
		calls.push_back("solo " + std::to_string(c.clip_id) + (immediate ? " now" : ""));
	}
	void toggle_record_arm(ClipAddress c) override { calls.push_back("record_arm " + std::to_string(c.clip_id)); }
	bool arming_view_press(ClipAddress c) override {
		calls.push_back("arming_view " + std::to_string(c.clip_id));
		return true;
	}
	void arm_section(uint8_t s) override { calls.push_back("arm_section " + std::to_string(s)); }
	void start_section(uint8_t s, bool immediate) override {
		calls.push_back("start_section " + std::to_string(s) + (immediate ? " now" : ""));
	}
	bool cycle_clip_section(ClipAddress c) override {
		calls.push_back("cycle " + std::to_string(c.clip_id));
		return cycles;
	}
	void set_section_repeats(uint8_t s, int32_t n) override {
		calls.push_back("repeats " + std::to_string(s) + " " + std::to_string(n));
	}
	void next_section_command(int8_t offset) override { calls.push_back("next " + std::to_string(offset)); }
	void cancel_arming() override { calls.push_back("cancel"); }
	void set_launch_style(ClipAddress c, deluge::project::LaunchStyle s) override {
		calls.push_back("style " + std::to_string(c.clip_id) + " " + std::to_string(static_cast<int>(s)));
	}
	void loop_command(bool layering) override { calls.push_back(layering ? "layering" : "loop"); }
	void disarm(ClipAddress c) override { calls.push_back("disarm " + std::to_string(c.clip_id)); }
	void switch_to_session() override { calls.push_back("to_session"); }
	void mute_in_arrangement(TrackId t) override {
		calls.push_back("mute_track " + std::to_string(std::to_underlying(t)));
	}
	void solo_in_arrangement(TrackId t) override {
		calls.push_back("solo_track " + std::to_string(std::to_underlying(t)));
	}
	void arm_track(TrackId t) override { calls.push_back("arm_track " + std::to_string(std::to_underlying(t))); }
};

/// @brief Section 2 repeats twice; nothing else is read.
struct OneSection final : bind::SessionFacts {
	[[nodiscard]] std::vector<bind::SessionClipFact> clips() const override { return {}; }
	[[nodiscard]] std::vector<uint32_t> grid_tracks() const override { return {}; }
	[[nodiscard]] std::optional<bind::SessionClipFact> clip_at(uint32_t, uint8_t) const override { return {}; }
	[[nodiscard]] bind::SectionFact section(uint8_t s) const override { return {.repeats = s == 2 ? 2 : 0}; }
	[[nodiscard]] bind::RowImage row_image(ClipAddress) const override { return {}; }
	[[nodiscard]] bind::SessionScreen screen() const override { return {}; }
	[[nodiscard]] std::optional<int32_t> launch_countdown() const override { return {}; }
	[[nodiscard]] bool arrangement_playing() const override { return false; }
	[[nodiscard]] bool session_playing() const override { return false; }
	[[nodiscard]] bool any_soloing() const override { return false; }
	[[nodiscard]] int32_t rows_scroll() const override { return 0; }
	[[nodiscard]] bool grid_layout() const override { return false; }
	[[nodiscard]] bind::GridSettings grid_settings() const override { return {}; }
	[[nodiscard]] int32_t grid_scroll_x() const override { return 0; }
	[[nodiscard]] int32_t grid_scroll_y() const override { return 0; }
	[[nodiscard]] bind::SessionNavigation navigation() const override { return {}; }
	[[nodiscard]] bool transitioning() const override { return false; }
	[[nodiscard]] bind::RowPlay row_play(ClipAddress) const override { return {}; }
	[[nodiscard]] bool any_armed() const override { return false; }
	[[nodiscard]] bool arm_flash_on() const override { return false; }
	[[nodiscard]] std::optional<deluge::project::ClipAddress> current_clip() const override { return std::nullopt; }
	[[nodiscard]] bool frontmost() const override { return true; }
	[[nodiscard]] TrackKind new_clip_kind(std::optional<TrackKind>) const override { return TrackKind::SYNTH; }
	[[nodiscard]] TrackKind new_track_kind(std::optional<TrackKind>) const override { return TrackKind::SYNTH; }
};

struct Rig {
	RecordingLaunch launch;
	OneSection facts;
	bind::Ports ports{};
	ButtonSet held{};
	deluge::ui::widgets::core::PadMask pads{};
	ClipLaunch service;
	Rig() {
		ports.launch = &launch;
		ports.session = &facts;
		service.set_ports(&ports);
	}
	[[nodiscard]] UiContext at(uint32_t now_ms, bool shift = false) const {
		return UiContext{held, pads, shift, false, now_ms, deluge::ui::scenes::deluge_profile()};
	}
	void tap_track(uint32_t track, uint32_t now_ms, ClipLaunch::ArrangerHold hold = ClipLaunch::ArrangerHold::NOTHING) {
		(void)service.track_status_pad(TrackId{track}, true, at(now_ms), {.arranger = hold});
		(void)service.track_status_pad(TrackId{track}, false, at(now_ms + 50), {.arranger = hold});
	}
	void tap_status(uint32_t clip, uint32_t now_ms, bool shift = false) {
		(void)service.status_pad(ClipAddress{clip}, true, at(now_ms, shift), {});
		(void)service.status_pad(ClipAddress{clip}, false, at(now_ms + 50, shift), {});
	}
};

} // namespace

// clang-format off
describe clip_launch_service("scenes/services ClipLaunch's grammar", $ {
	it("launches a stopped clip at the next launch point on a tap, at once with SHIFT", _ {
		Rig r;
		r.tap_status(3, 1000);
		r.tap_status(3, 2000, true);
		expect(r.launch.calls).to_equal(std::vector<std::string>{"toggle 3", "toggle 3 now"});
	});

	it("solos with X_ENC held and record-arms with RECORD held", _ {
		Rig r;
		r.held.set(ButtonId::XEnc, true);
		r.tap_status(4, 1000);
		r.held.set(ButtonId::XEnc, false);
		r.held.set(ButtonId::Record, true);
		r.tap_status(5, 2000);
		expect(r.launch.calls).to_equal(std::vector<std::string>{"solo 4", "record_arm 5"});
		expect(r.service.arming_view()).to_equal(true);
	});

	it("opens the arming view after RECORD is held 500 ms, its pads then arm, and RECORD's release closes it", _ {
		Rig r;
		r.held.set(ButtonId::Record, true);
		(void)r.service.record_button(true, r.at(1000));
		expect(r.service.tick(1499, r.held.has(ButtonId::Record))).to_equal(false);
		expect(r.service.tick(1500, r.held.has(ButtonId::Record))).to_equal(true);
		expect(r.service.arming_view()).to_equal(true);
		expect(r.service.arming_blink_on()).to_equal(false);
		(void)r.service.tick(1560, r.held.has(ButtonId::Record));
		expect(r.service.arming_blink_on()).to_equal(true);
		r.tap_status(6, 1600);
		r.held.set(ButtonId::Record, false);
		expect(r.service.record_button(false, r.at(1700))).to_equal(true);
		expect(r.service.arming_view()).to_equal(false);
		expect(r.launch.calls).to_equal(std::vector<std::string>{"arming_view 6"});
	});

	it("arms a tapped section on its release, and cycles a clip's section with SHIFT", _ {
		Rig r;
		(void)r.service.section_pad(1, ClipAddress{7}, true, r.at(1000), {});
		(void)r.service.section_pad(1, ClipAddress{7}, false, r.at(1100), {});
		(void)r.service.section_pad(1, ClipAddress{7}, true, r.at(2000, true), {});
		(void)r.service.section_pad(1, ClipAddress{7}, false, r.at(2100, true), {});
		expect(r.launch.calls).to_equal(std::vector<std::string>{"arm_section 1", "cycle 7"});
	});

	it("says a section cycle refused while the song records to the arrangement", _ {
		deluge::ui::scenes::spec::PopupCapture popups;
		Rig r;
		r.launch.cycles = false;
		(void)r.service.section_pad(1, ClipAddress{7}, true, r.at(2000, true), {});
		expect(popups.last_popup())
		    .to_equal(std::string{deluge::l10n::get(deluge::l10n::String::STRING_FOR_RECORDING_TO_ARRANGEMENT)});
	});

	it("edits a section held 300 ms: SELECT turns its repeats from what the section holds, a press makes it infinite, the release arms nothing", _ {
		Rig r;
		(void)r.service.section_pad(2, ClipAddress{1}, true, r.at(1000), {});
		expect(r.service.tick(1299, r.held.has(ButtonId::Record))).to_equal(false);
		expect(r.service.tick(1300, r.held.has(ButtonId::Record))).to_equal(true);
		expect(r.service.held_section().value_or(ClipLaunch::HeldSection{}).editing_repeats).to_equal(true);
		expect(r.service.select_turn(1)).to_equal(true);
		expect(r.service.select_press()).to_equal(true);
		(void)r.service.section_pad(2, ClipAddress{1}, false, r.at(1500), {});
		expect(r.launch.calls).to_equal(std::vector<std::string>{"repeats 2 3", "repeats 2 0"});
		expect(r.service.select_turn(1)).to_equal(false);
	});

	it("ends every hold on release_all", _ {
		Rig r;
		(void)r.service.section_pad(2, ClipAddress{1}, true, r.at(1000), {});
		(void)r.service.tick(1300, r.held.has(ButtonId::Record));
		r.held.set(ButtonId::Record, true);
		(void)r.service.record_button(true, r.at(1400));
		r.service.release_all();
		expect(r.service.held_section().has_value()).to_equal(false);
		expect(r.service.arming_view()).to_equal(false);
		expect(r.service.next_due_ms().has_value()).to_equal(false);
		(void)r.service.section_pad(2, ClipAddress{1}, false, r.at(1500), {});
		expect(r.launch.calls).to_equal(std::vector<std::string>{});
	});

	it("launches through a held clip without a status hold, and leaves a clip's tap to the scene once it has", _ {
		Rig r;
		(void)r.service.status_pad(ClipAddress{2}, true, r.at(1000), {.clip_held = true});
		expect(r.service.consumed_clip_release()).to_equal(true);
		expect(r.service.status_held()).to_equal(false);
		expect(r.launch.calls).to_equal(std::vector<std::string>{"toggle 2"});
	});

	it("launches through a held clip with X_ENC held after it, as the clip press's mode stays", _ {
		// `View::clipStatusPadAction` switches on the mode: a clip pressed first keeps `UI_MODE_CLIP_PRESSED_IN_SONG_VIEW`
		// whatever X_ENC does after, and that arm toggles.
		Rig r;
		r.held.set(ButtonId::XEnc, true);
		(void)r.service.status_pad(ClipAddress{3}, true, r.at(1000), {.clip_held = true});
		expect(r.launch.calls).to_equal(std::vector<std::string>{"toggle 3"});
	});
});

describe track_status_pad("scenes/services ClipLaunch's grammar over an arrangement track's status pad", $ {
	it("mutes on a tap, solos under X_ENC's solo hold and record-arms with RECORD held, opening the arming view", _ {
		Rig r;
		r.tap_track(7, 1000);
		r.held.set(ButtonId::XEnc, true);
		r.tap_track(8, 2000, ClipLaunch::ArrangerHold::SOLO_BUTTON);
		r.held.set(ButtonId::XEnc, false);
		r.held.set(ButtonId::Record, true);
		r.tap_track(9, 3000);
		expect(r.launch.calls).to_equal(std::vector<std::string>{"mute_track 7", "solo_track 8", "arm_track 9"});
		expect(r.service.arming_view()).to_equal(true);
	});

	it("arms in the arming view, X_ENC held or not, and takes the press but not the release", _ {
		Rig r;
		r.held.set(ButtonId::Record, true);
		(void)r.service.record_button(true, r.at(1000));
		(void)r.service.tick(1500, true);
		r.held.set(ButtonId::XEnc, true);
		expect(r.service.track_status_pad(TrackId{4}, true, r.at(1600), {})).to_equal(true);
		expect(r.service.track_status_pad(TrackId{4}, false, r.at(1650), {})).to_equal(false);
		expect(r.launch.calls).to_equal(std::vector<std::string>{"arm_track 4"});
	});

	// The arranger's answers to the same holds are pinned by its frozen frames (`arranger_differential_spec`'s
	// `mute_with_instance_held` and `mute_with_audition_held`): a held instance or another row's audition mutes
	// whatever X_ENC or RECORD does, and this row's audition or another mode changes nothing.
	it("mutes with an instance held, X_ENC or RECORD held too, and arms nothing", _ {
		Rig r;
		r.held.set(ButtonId::XEnc, true);
		r.tap_track(5, 1000, ClipLaunch::ArrangerHold::INSTANCE);
		r.held.set(ButtonId::XEnc, false);
		r.held.set(ButtonId::Record, true);
		r.tap_track(6, 2000, ClipLaunch::ArrangerHold::INSTANCE);
		expect(r.launch.calls).to_equal(std::vector<std::string>{"mute_track 5", "mute_track 6"});
		expect(r.service.arming_view()).to_equal(false);
	});

	it("mutes with another row's audition held, and does nothing for its own row's or another mode, taking the press", _ {
		Rig r;
		r.held.set(ButtonId::Record, true);
		r.tap_track(1, 1000, ClipLaunch::ArrangerHold::AUDITION);
		expect(r.service.track_status_pad(TrackId{2}, true, r.at(2000), {.arranger = ClipLaunch::ArrangerHold::OWN_AUDITION}))
		    .to_equal(true);
		expect(r.service.track_status_pad(TrackId{3}, true, r.at(3000), {.arranger = ClipLaunch::ArrangerHold::OTHER}))
		    .to_equal(true);
		expect(r.launch.calls).to_equal(std::vector<std::string>{"mute_track 1"});
		expect(r.service.arming_view()).to_equal(false);
	});

	it("does nothing while MIDI learn is on", _ {
		Rig r;
		expect(r.service.track_status_pad(TrackId{2}, true, r.at(1000), {.learning = true})).to_equal(false);
		expect(r.launch.calls.empty()).to_be_true();
	});

	it("launches no clip and holds no status: a clip's status hold is not begun by a track's pad", _ {
		Rig r;
		(void)r.service.track_status_pad(TrackId{3}, true, r.at(1000), {});
		expect(r.service.status_held()).to_equal(false);
		expect(r.service.held_status_clip().has_value()).to_be_false();
	});
});
// clang-format on

DELUGE_SPEC(clip_launch_service_spec, clip_launch_service, track_status_pad)
