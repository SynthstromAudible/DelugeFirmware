/// @file
/// @brief `services::MidiLearn` -- the shell's MIDI-learn service, driven through the real `Router` and
///        `GlobalControls` on real `Song`s built by `support/song_fixture.h`, and asserted against literal values on
///        the model.
///
/// @par Why the assertions are on the MODEL
///
/// Learning writes the model: every one of the eight things a user can hold under MIDI learn ends
/// with three fields written into a `LearnedMIDI` that lives on a `Song`'s section, a `Clip`, a
/// `NoteRow`'s `Drum`, an `Instrument`, or on `midiEngine.globalMIDICommands`. So each example is
/// asserted on **that object**, never on the service's report of it:
///
///   * **The model is poisoned first** with a value no learn can produce (a `LearnedMIDI` whose
///     `channelOrZone` is `kPoisonChannel`), and the poison is asserted. A service that stores nothing
///     therefore leaves the poison in place, and the example fails.
///   * **The service is driven from its own sentinel** -- its own `MidiLearn`, its own `LearnTarget`,
///     its own note-on -- and the *model* is read back.
///   * **The expectation is literal**: the cable, `channelOrZone` and `noteOrCC` the note-on carried (a CC carries
///     `IS_A_CC` on top of its channel). The model must also have MOVED off the poison.
///
/// The `LearnedMIDI` objects themselves are per-fixture where they can be (sections, clips, note
/// rows, instruments) and process singletons where the engine makes them so
/// (`midiEngine.globalMIDICommands`); the poison step is what makes the singleton case honest.
///
/// @par What this spec counts as uncovered
///
///   * **The two calls a learn hands the host** (`bind::LearnSink::clear_mono_expression`,
///     `end_press_session`): the rig's `CountingLearnSink` counts them on their way to the app's sink. The
///     `INSTRUMENT_INPUT` examples assert the `LearnedMIDI`, and assert the clear by the instrument it named.
///   * **`FlashStorage::writeSettings()`** (`origin/main:src/deluge/gui/views/view.cpp`'s `endMIDILearn`). The
///     service guards it on `!AudioEngine::audioBusy()` (through `bind::AudioFacts::audio_busy`, before
///     `bind::DeviceActions::save_settings`), and `spec::QuietAudio` holds the audio tick for the whole
///     process -- so the call is skipped. (Driving it would put a spec process's settings on the fixture card.)
///   * **The grid repaint** main's `midiLearnFlash` asks for (`getRootUI()->midiLearnFlash()`). This layer has no
///     `Shell`; what is asserted here is `MidiLearn::timer_repaints()`'s claim, and the shell honouring a service's
///     claim is `tests/unit/ui/shell/flush_spec.cpp`'s.
///
/// @par Why a stub ROOT view, and why it must really be a `RootUI`
///
/// `getRootUI()` is a **C-style cast** of `uiNavigationHierarchy[0]` (`gui/ui/ui.cpp`), and the app's grid repaint
/// calls `RootUI::midiLearnFlash()` through it. `global_controls_spec.cpp`'s `StubUI` derives from `UI` because
/// nothing on its paths calls a `RootUI` virtual; here that would be a virtual call through a wrong-type pointer.
/// `StubRootUI` below derives from `RootUI`, whose `midiLearnFlash()` is an empty virtual (`gui/ui/root_ui.h`), so
/// the call is real and does nothing -- which is exactly what a root view that renders no pads does. It claims no
/// button, so `UI::buttonAction`'s base (`NOT_DEALT_WITH`) hands every press on to the services.

#include "gui/ui/menu_view_of.h"
#include "hid/display/oled_canvas/canvas.h"
#include "io/midi/midi_settings_app.h"
#include "libdeluge/control_surface.h"
#include "model/action/action.h"
#include "model/edits/edit.h"
#include "model/edits/recording.h"
#include "model/edits/write_recorder.h"
#include "model/model_stack.h"
#include "modulation/action/action_type.h"
#include "modulation/params/param.h"
#include "plugin/types/param.h"
#include "project/capture_stores.h"
#include "project/clip_address.h"
#include "project/device_settings.h"
#include "project/lane_write_scope.h"
#include "project/mapping_table.h"
#include "project/midi_command.h"
#include "project/midi_device_ref.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "support/midi_live_group.h"
#include "support/midi_settings_held.h"
#include "support/received_midi.h"
#include "ui/controls/sink.h"
#include "ui/scenes/bind/ports/audio_facts.h"
#include "ui/scenes/bind/ports/learn_sink.h"
#include "ui/scenes/bind/ports/midi_devices.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/services/global_controls.h"
#include "ui/scenes/services/midi_learn.h"
#include "ui/scenes/services/view_state.h"

#include "ui/shell/input_lowering.h"
#include "ui/shell/leds.h"
#include "ui/shell/profile.h"
#include "ui/shell/profiles/deluge.h"
#include "ui/shell/router.h"
#include "ui/shell/scene.h"
#include "ui/shell/scene_stack.h"

#include "definitions_cxx.hpp"
#include "gui/ui/root_ui.h"
#include "gui/ui/shell_guest_knobs.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/learn_sink.h"
#include "gui/ui/shell_host_ui.h"
#include "gui/ui/ui.h"
#include "hid/display/display.h"
#include "io/midi/device_registry.h"
#include "io/midi/learned_midi.h"
#include "io/midi/midi_device.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_follow.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/edits/instance_edits.h"
#include "model/edits/learn_mapping.h"
#include "model/instrument/kit.h"
#include "model/note/note_row.h"
#include "model/project_bridge/mapping_bridge.h"
#include "model/project_bridge/midi_command.h"
#include "model/project_bridge/patch_cable_words.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "modulation/params/param_set.h"
#include "playback/playback_handler.h"
#include "processing/sound/sound_drum.h"
#include "project/setting_group.h"
#include "storage/flash_storage.h"
#include "support/spec_device.h"
#include "ui/scenes/menu/context.h"

#include "fakes.h"
#include "support/card_access.h" // before <cppspec.hpp> -- see its @warning
#include "support/popup_capture.h"
#include "support/printers/learn_input_printer.h"
#include "support/printers/mapping_printer.h"
#include "support/song_fixture.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "model/edits/edit.h"
#include "plugin/types/param.h"
#include "project/clip_address.h"
#include "project/device_settings.h"
#include "project/mapping_table.h"
#include "project/midi_command.h"
#include "project/midi_device_ref.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "support/current_song.h"
#include "support/menu_context.h"
#include "ui/widgets/core/led_frame.h"
#include "util/misc.h"

#include "ui/controls/sink.h"
#include "ui/scenes/bind/ports/learn_sink.h"
#include "ui/scenes/bind/ports/midi_devices.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/target.h"
#include "util/misc.h"
#include <string_view>
#include <utility>
#include <variant>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.midi.device;
import deluge.midi.device_id;
import deluge.midi.protocol;
import deluge.instruments.classic.patch;
import deluge.serialization.value;
import deluge.project.transaction;

using namespace deluge::ui::scenes;
using deluge::ui::scenes::services::GlobalControls;
using deluge::ui::scenes::services::LearnTarget;
/// @brief `services::MidiLearn`, the class.
///
/// Aliased rather than `using`-declared because the global `enum class MidiLearn`
/// (`definitions_cxx.hpp`) is the SAME NAME. A `using` of the class into this file's scope is
/// silently resolved to the enum by GCC, which turns every `rig.ml.foo()` into "request for member
/// in a non-class type". So: `LearnService` is the class, `::MidiLearn` is the enum, and neither
/// spelling can be mistaken for the other.
using LearnService = deluge::ui::scenes::services::MidiLearn;
using deluge::ui::shell::BoardProfile;
using deluge::ui::shell::ButtonId;
using deluge::ui::shell::deluge_profile;
using deluge::ui::shell::InputLowering;
using deluge::ui::shell::Result;
using deluge::ui::shell::Router;
using deluge::ui::shell::Scene;
using deluge::ui::shell::SceneKind;
using deluge::ui::shell::SceneRegistry;
using deluge::ui::shell::SceneStack;
using deluge::ui::shell::Services;
using deluge::ui::shell::UiContext;
using deluge::ui::shell::UiEvent;

namespace indicator_leds {
/// The LED shadow array (`ledStates` in `hid/led/indicator_leds.cpp`), which `setLedState` writes.
/// `indicator_leds.h` declares `ledBlinkState` but not this one, so a bare `extern` is the only spelling available.
extern bool ledStates[];
} // namespace indicator_leds

namespace {

/// @brief A `channelOrZone` no learn can produce, for poisoning a `LearnedMIDI` before the service runs.
///
/// `LearnedMIDI::channelOrZone` is a `uint8_t` whose meaningful range tops out at
/// `MIDI_CHANNEL_MPE_UPPER_ZONE + IS_A_CC` (`io/midi/learned_midi.h`), and `MIDI_CHANNEL_NONE`
/// is the "nothing learned" value; 0xEE is neither, and no arm of the service writes a constant.
constexpr uint8_t kPoisonChannel = 0xEE;

/// @brief A section's launch command as the examples read and write it: the song's record
/// (the section's entry in `project.mappings`), seen through the `LearnedMIDI` both learns edit and commit back to it.
struct SectionSlot {
	::Song& song;
	uint8_t index;

	[[nodiscard]] deluge::project::MidiCommand record() const {
		return deluge::bridge::sectionCommand(song.project.mappings, index);
	}
	void set(const deluge::project::MidiCommand& command) const {
		deluge::bridge::setSectionCommand(song.project, index, command);
	}
	[[nodiscard]] ::LearnedMIDI learned() const { return deluge::bridge::learned_of(record()); }
	void clear() const { set(deluge::project::MidiCommand{}); }
	[[nodiscard]] bool containsSomething() const { return record().contains_something(); }
};

/// @brief The three fields a learn commit writes, as one comparable value.
///
/// Read together so an example asserts all three: a service that wrote the right note onto the wrong channel,
/// or the right pair with a null cable, must fail and not merely move one third of it.
struct Learned {
	const deluge::midi::Device* cable = nullptr;
	uint8_t channel_or_zone = 0;
	uint8_t note_or_cc = 0;

	static Learned of(const ::LearnedMIDI& m) {
		return Learned{.cable = m.cable, .channel_or_zone = m.channelOrZone, .note_or_cc = m.noteOrCC};
	}
	static Learned of(const SectionSlot& slot) { return of(slot.learned()); }
	bool operator==(const Learned&) const = default;

	std::string describe() const {
		return std::string{cable != nullptr ? "cable" : "null"} + ":" + std::to_string(channel_or_zone) + ":"
		       + std::to_string(note_or_cc);
	}
};

/// @brief Put @p m into the poison state and confirm it took.
[[nodiscard]] bool poison(::LearnedMIDI& m) {
	m.cable = nullptr;
	m.channelOrZone = kPoisonChannel;
	m.noteOrCC = 0;
	return m.channelOrZone == kPoisonChannel && m.cable == nullptr;
}

/// @brief Make a section's record LOOK learned, so a cleared or freshly learned record cannot be inherited.
[[nodiscard]] bool poison(const SectionSlot& slot) {
	::LearnedMIDI m;
	(void)poison(m);
	slot.set(deluge::bridge::command_of(m));
	return slot.record().channel_or_zone == kPoisonChannel && !slot.record().device;
}

/// @brief A cable this spec owns outright: a hosted USB device, which is what every cable but the built-in DIN and
/// upstream ports is on the Deluge, so a section's record can name it.
///
/// None of the shipped cable types can be built in a host spec without a USB or DIN backend behind it, so this one
/// overrides the sending half. Two are built, so "the port stored *a* cable" cannot pass for "the port stored the
/// cable it was handed". Both are registered with the device manager, so a section's record, which names its device
/// rather than holding a pointer, resolves back to them.
struct SpecCable final : deluge::ui::test::SpecDevice {
	explicit SpecCable(const char* n) : SpecDevice(n) {}
};

/// @brief A device that is none of the app's own ports and not hosted (a DIN-kind device that is not the DIN port):
///        one the bridge has no reference for.
struct UnnamedCable final : deluge::midi::Device {
	UnnamedCable() : Device{Device::din(endpoint(), false)} {}

private:
	/// @brief A DIN-kind endpoint of the specs' own: not the DIN port's.
	static const deluge::midi::Endpoint& endpoint() {
		static const deluge::midi::Endpoint kEndpoint{deluge::midi::EndpointKind::Din, "unnamed", 0, 0};
		return kEndpoint;
	}
};

/// @brief A real `RootUI` that claims nothing of its own.
///
/// See the file docstring: it must be a `RootUI` and not merely a `UI`, because `getRootUI()`
/// C-casts and the app's grid repaint calls `midiLearnFlash()` through the result.
class StubRootUI final : public RootUI {
public:
	void renderOLED(deluge::hid::display::oled_canvas::Canvas&) override {}
	UIType getUIType() override { return UIType::NONE; }
};

StubRootUI& stub_root_ui() {
	static StubRootUI instance;
	return instance;
}

/// @brief `spec::QuietAudio`, held for the whole process.
///
/// Ending a learn writes the settings to flash unless `AudioEngine::audioBusy()`, which is a real card write; the
/// service guards on that check through its audio port, so holding the tick keeps it on the skipping branch. It also
/// keeps the audio routine still while the transport runs, as in `global_controls_spec.cpp`.
spec::QuietAudio& quiet_audio() {
	static spec::QuietAudio instance;
	return instance;
}

/// @brief `deluge_profile()`'s button matrix, inverted -- the `(x, y)` for @p b.
std::pair<uint8_t, uint8_t> matrix_xy(ButtonId b) {
	const BoardProfile& p = deluge_profile();
	for (uint8_t y = 0; y < p.button_rows; y++) {
		for (uint8_t x = 0; x < p.button_cols; x++) {
			const size_t i = static_cast<size_t>(y) * p.button_cols + x;
			if (i < p.button_by_matrix.size() && p.button_by_matrix[i] == b) {
				return {x, y};
			}
		}
	}
	return {255, 255};
}

/// @brief A scene that declares itself a root and claims nothing -- the scene-side counterpart of
///        `StubRootUI`, and the thing `MidiLearn`'s reachability gate reads.
///
/// Spec-local rather than a registry scene for the reason `Scene::is_root()` is a virtual at all:
/// the registry's scenes are process singletons, so pushing one to satisfy a stack-position rule
/// would leak it into the next example. `root` is a plain member so one example
/// can flip it.
class RootScene final : public Scene {
public:
	SceneKind kind() const override { return SceneKind::FirstApp; }
	bool is_root() const override { return root; }
	Result handle(const UiEvent& e, const UiContext&) override {
		// `claim_midi` is the port-side stand-in for a UI that overrides
		// `noteOnReceivedForMidiLearn` and answers true -- `SoundEditor` is the one that does
		// (`SoundEditor::noteOnReceivedForMidiLearn`), and the scenes that will answer
		// `learnable_at(pad)`. Off by default, so every other example in this file routes
		// through a scene that declines exactly as `StubRootUI` does.
		if (claim_midi && (e.kind == UiEvent::Kind::MidiNoteOn || e.kind == UiEvent::Kind::MidiCc)) {
			midi_seen++;
			return Result{.handled = true};
		}
		return Result::unhandled();
	}

	bool root = true;
	bool claim_midi = false;
	int midi_seen = 0;
};

/// @brief The `channelOrZone` the dispatchers compute before they call either learn function
///        (`PlaybackHandler::noteMessageReceived`, `PlaybackHandler::midiCCReceived`).
///
/// The service is driven with this value rather than the raw channel, because that is what its
/// producer is handed: `ShellHostUI::noteOnReceivedForMidiLearn`'s `channel` argument IS
/// `channelOrZone`, already mapped by the dispatcher one line above the call. Computing it here
/// rather than assuming it equals the channel is what keeps the expectations right on an MPE
/// port, where they would differ.
uint8_t zone_of(deluge::midi::Device& cable, uint8_t channel) {
	return static_cast<uint8_t>(::channelOrZone(cable.expression_config().zones(deluge::midi::Direction::In), channel));
}

/// @brief The `UiEvent` `ShellHostUI::noteOnReceivedForMidiLearn` builds (`gui/ui/shell_host_ui.cpp`).
UiEvent midi_note_on(deluge::midi::Device& cable, uint8_t channel, uint8_t note, uint8_t velocity) {
	return UiEvent{.kind = UiEvent::Kind::MidiNoteOn,
	               .channel = zone_of(cable, channel),
	               .data1 = note,
	               .data2 = velocity,
	               .device = deluge::midi::id_of(cable)};
}

/// @brief The `UiEvent` a CC producer would build. **There is none in `src/`** -- see the section
///        comment below, and `MidiLearn::cc_received`'s `@warning`.
UiEvent midi_cc(deluge::midi::Device& cable, uint8_t channel, uint8_t cc, uint8_t value) {
	return UiEvent{.kind = UiEvent::Kind::MidiCc,
	               .channel = zone_of(cable, channel),
	               .data1 = cc,
	               .data2 = value,
	               .device = deluge::midi::id_of(cable)};
}

/// @brief The app's learn sink, with the two calls a learn hands the host counted on the way through.
struct CountingLearnSink final : deluge::ui::scenes::bind::LearnSink {
	deluge::ui::scenes::bind::LearnSink& app = deluge::gui::shell_host::learn_sink();
	uint32_t press_sessions_ended = 0;
	std::vector<uint32_t> expressions_cleared; ///< each instrument whose held expression was let go, in order

	bool learn(deluge::project::MappingTarget target, std::optional<deluge::project::MidiCommand> command,
	           std::optional<deluge::ui::scenes::bind::LearnInput> input) override {
		return app.learn(target, command, input);
	}
	bool learn_knob(const deluge::project::OwnerParamTarget& target, deluge::midi::DeviceId device, int32_t which_knob,
	                int32_t midi_channel) override {
		return app.learn_knob(target, device, which_knob, midi_channel);
	}
	void learn_global(deluge::project::GlobalCommand command,
	                  std::optional<deluge::ui::scenes::bind::LearnedBinding> binding) override {
		app.learn_global(command, binding);
	}
	void learn_follow(deluge::project::FollowInput input,
	                  std::optional<deluge::ui::scenes::bind::LearnedBinding> binding) override {
		app.learn_follow(input, binding);
	}
	void end_press_session() override {
		press_sessions_ended++;
		app.end_press_session();
	}
	void clear_mono_expression(uint32_t output_id) override {
		expressions_cleared.push_back(output_id);
		app.clear_mono_expression(output_id);
	}
};

/// @brief The full chain a shell builds, minus the shell: a real `Router` over a real
///        `SceneStack`, a real `InputLowering`, and BOTH services in their shipped slots.
///
/// The whole rig is a `Router` and not a bare `MidiLearn::handle` call precisely because the
/// routing claim ("`midi_learn` last, after `global_controls`") is a claim about the chain.
/// `GlobalControls` is live in its own slot, so an example that presses PLAY under learn is
/// really proving that `GlobalControls` abstained and `MidiLearn` picked the event up -- not that
/// a lone service was handed it.
struct LearnRig {
	RootScene root;
	std::array<Scene*, 17> table{};
	SceneRegistry reg{};
	SceneStack stack{reg};
	InputLowering lowering{deluge_profile(), {}};
	LearnService ml{stack};
	GlobalControls gc{stack, lowering, ml};
	Router router{stack, Services{.global_controls = &gc, .midi_learn = &ml}, lowering};
	uint32_t now_ms = 0;
	CountingLearnSink learns;
	deluge::ui::scenes::bind::Ports ports = deluge::gui::shell_host::host_ports();

	LearnRig() {
		ports.learn = &learns;
		ml.set_ports(&ports);
		gc.set_ports(&deluge::gui::shell_host::host_ports());
		table[16] = &root;
		reg.by_kind = std::span<Scene* const>{table};
		(void)stack.push({SceneKind::FirstApp});
	}
	LearnRig(const LearnRig&) = delete;
	LearnRig& operator=(const LearnRig&) = delete;

	~LearnRig() {
		while (stack.depth() > 0) {
			stack.pop(SceneKind::Null);
		}
	}

	UiContext ctx() const {
		return UiContext{lowering.held(), lowering.held_pads(), lowering.shift(), lowering.sticky(),
		                 now_ms,          lowering.profile(),   &lowering};
	}

	/// @brief Press or release @p b through the real lowering at @p at_ms and route every event it
	///        emits through the real `Router`.
	void press(ButtonId b, bool on, uint32_t at_ms) {
		now_ms = at_ms;
		const auto [x, y] = matrix_xy(b);
		lowering.begin_tick(at_ms);
		lowering.on_board_event(DelugeInputEvent{DELUGE_EVENT_BUTTON, x, y, static_cast<int16_t>(on ? 255 : 0)}, at_ms);
		UiEvent e{UiEvent::Kind::AllReleased};
		while (lowering.next(e)) {
			router.route(e, ctx());
		}
		lowering.end_tick(at_ms);
	}
};

/// @brief The declared state of one LED in @p f, or `nullopt` when it was not declared.
std::optional<deluge::ui::widgets::core::LedState> led_state(const deluge::ui::widgets::core::LedFrame& f, ButtonId b) {
	for (const auto& [id, state] : f.entries()) {
		if (static_cast<uint8_t>(id) == static_cast<uint8_t>(b)) {
			return state;
		}
	}
	return std::nullopt;
}

/// @brief Is @p b declared in @p f, and is it lit at @p now_ms?
///
/// A pair rather than a bool, so "nothing declared it" and "declared off" cannot be confused --
/// they are different facts and this spec asserts both.
std::pair<bool, bool> led_declared_on(const deluge::ui::widgets::core::LedFrame& f, ButtonId b, uint32_t now_ms) {
	const std::optional<deluge::ui::widgets::core::LedState> s = led_state(f, b);
	return {s.has_value(), s.has_value() && deluge::ui::shell::led_is_on(*s, now_ms)};
}

/// @brief The one `SpecCable` pair every example learns from, built once.
struct Cables {
	SpecCable a{"A"};
	SpecCable b{"B"};
};
Cables& cables() {
	static Cables instance;
	static const bool registered = [] {
		MIDIDeviceManager::hostedEndpoints.push_back(&instance.a.own_endpoint);
		MIDIDeviceManager::hostedEndpoints.push_back(&instance.b.own_endpoint);
		return true;
	}();
	(void)registered;
	return instance;
}

/// @brief Make @p fixture's session clip its instrument's active clip, as a played clip is in a song. The fixture's
/// instrument has neither that nor a backed-up param manager, so reading its params would find none (E170).
void give_active_clip(spec::SongFixture& fixture) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, fixture.song, fixture.clip);
	fixture.instrument->setActiveClip(stack, PgmChangeSend::NEVER);
}

/// @brief The velocity-to-level cable of @p owner in clip @p clip, as its record holds it, or nullopt.
std::optional<int32_t> recorded_velocity_cable(::Song& song, deluge::project::OwnerId owner, uint32_t clip) {
	deluge::instruments::classic::patch::CableTarget volume =
	    deluge::instruments::classic::patch::CableTarget::param(deluge::modulation::params::LOCAL_VOLUME);
	const deluge::project::ParamAddress cable{.owner = owner,
	                                          .space = deluge::project::ParamSpace::ENGINE,
	                                          .id = deluge::bridge::cable_depth(PatchSource::Velocity, volume),
	                                          .clip_id = clip};
	const deluge::project::DocAutoParam* doc = song.project.resolve_param(cable, deluge::edits::recorder());
	return doc != nullptr ? std::optional<int32_t>{base_value(0, *doc)} : std::nullopt;
}

/// @brief Row @p path of @p group on @p owner, as text; empty where there is none.
std::string recorded_row(::Song& song, deluge::project::SettingGroupId group, deluge::project::SettingOwner owner,
                         std::string_view path) {
	const std::optional<deluge::serialization::Value> value =
	    deluge::project::read_setting(song.project, {.group = group, .owner = owner}, path);
	return value ? value->str() : std::string{};
}

/// @brief Set @p cable's velocity-to-level default and channel @p channel's bend range for the scope.
struct CableDefaults {
	deluge::midi::Device& cable;
	uint8_t channel;
	int32_t velocity;
	uint8_t bend;
	CableDefaults(deluge::midi::Device& c, uint8_t ch, int32_t v, uint8_t b)
	    : cable(c), channel(ch), velocity(c.settings().velocity_to_level),
	      bend(channelBendRange(c.expression_config(), ch)) {
		cable.settings().velocity_to_level = v;
		cable.expression_config().expression(deluge::midi::Direction::In).set_channel_bend_range(ch, b);
	}
	~CableDefaults() {
		cable.settings().velocity_to_level = velocity;
		cable.expression_config().expression(deluge::midi::Direction::In).set_channel_bend_range(channel, bend);
	}
	CableDefaults(const CableDefaults&) = delete;
	CableDefaults& operator=(const CableDefaults&) = delete;
};

} // namespace

// ------------------------------------------------------------------------------------------------

// clang-format off
describe midi_learn_spec_body("scenes::services::MidiLearn", $ {
	before_each([] {
		setRootUILowLevel(&stub_root_ui());
		display = &deluge::ui::scenes::spec::quiet_display();
		(void)quiet_audio();
		(void)cables();
	});

	// -- The five `*MidiLearnPadPressed` overloads are one question --------------------
	//
	// One example per overload. Each poisons the `LearnedMIDI` the overload names, drives the service from
	// `LearnTarget::<factory>` plus a note-on, and asserts the literal cable, channel and note on that same model
	// object. Together they pin the mapping table: if any one of them mapped onto the wrong `LearnedMIDI`, its
	// example fails.

	it("notes a section command set inside an edit's transaction", _ {
		static spec::SongFixture fixture = spec::make_synth_song();
		const SectionSlot slot{*fixture.song, 2};
		deluge::project::Transaction transaction{fixture.song->project};
		{
			const deluge::edits::RecordInto recording{transaction};
			const deluge::project::LaneWriteScope edit{deluge::project::LaneWrite::Edit};
			slot.set(deluge::project::MidiCommand{.channel_or_zone = 2, .note_or_cc = 60});
		}
		expect(transaction.take().of<deluge::project::MappingRecords>().size()).to_equal(1UZ);
		expect(slot.containsSomething()).to_be_true();
		slot.clear();
	});

	it("SECTION: a section pad maps onto `LearnTarget::section`", _ {
		static spec::SongFixture fixture = spec::make_synth_song();
		const SectionSlot slot{*fixture.song, 2};

		slot.clear();

		// --- Poison ------------------------------------------------------------------------
		expect(poison(slot)).to_be_true();

		// --- The service ----------------------------------------------------------------------
		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.ml.begin();
		rig.ml.thing_pressed(LearnTarget::section(2), true);
		rig.ml.note_on_received(deluge::midi::id_of(cables().a), 3, 64, 127);
		const Learned learned = Learned::of(slot);

		expect(learned.channel_or_zone).not_().to_equal(kPoisonChannel);
		expect(learned.cable).to_equal(&cables().a);
		expect(learned.channel_or_zone).to_equal(3);
		expect(learned.note_or_cc).to_equal(64);
	});

	it("CLIP: a clip status pad maps onto `LearnTarget::clip`", _ {
		static spec::SongFixture fixture = spec::make_synth_song();
		::LearnedMIDI& slot = fixture.clip->muteMIDICommand;

		slot.clear();
		expect(poison(slot)).to_be_true();

		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.ml.begin();
		rig.ml.thing_pressed(LearnTarget::clip(deluge::project::ClipAddress{fixture.clip->id()}), true);
		rig.ml.note_on_received(deluge::midi::id_of(cables().b), 5, 70, 100);

		expect(Learned::of(slot).channel_or_zone).not_().to_equal(kPoisonChannel);
		expect(Learned::of(slot).cable).to_equal(&cables().b);
		expect(Learned::of(slot).channel_or_zone).to_equal(5);
		expect(Learned::of(slot).note_or_cc).to_equal(70);
	});

	it("NOTEROW_MUTE: a note row's mute pad maps onto `LearnTarget::note_row_mute`", _ {
		static spec::SongFixture fixture = spec::make_kit_song();
		static SoundDrum* drum = spec::add_drum<SoundDrum>(fixture);
		expect(drum).not_().to_be_null();
		NoteRow* const row = fixture.clip->getNoteRowForDrum(drum);
		expect(row).not_().to_be_null();
		expect(row->drum).to_equal(drum);
		::LearnedMIDI& slot = drum->muteMIDICommand;

		slot.clear();
		expect(poison(slot)).to_be_true();

		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.ml.begin();
		rig.ml.thing_pressed(LearnTarget::note_row_mute(row->drum != nullptr ? row->drum->id() : std::nullopt), true);
		rig.ml.note_on_received(deluge::midi::id_of(cables().a), 7, 41, 127);

		expect(Learned::of(slot).channel_or_zone).not_().to_equal(kPoisonChannel);
		expect(Learned::of(slot).cable).to_equal(&cables().a);
		expect(Learned::of(slot).channel_or_zone).to_equal(7);
		expect(Learned::of(slot).note_or_cc).to_equal(41);
	});

	it("DRUM_INPUT: a drum's input pad maps onto `LearnTarget::drum_input`", _ {
		static spec::SongFixture fixture = spec::make_kit_song();
		static SoundDrum* drum = spec::add_drum<SoundDrum>(fixture);
		::LearnedMIDI& slot = drum->midiInput;

		slot.clear();
		expect(poison(slot)).to_be_true();

		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.ml.begin();
		rig.ml.thing_pressed(LearnTarget::drum_input(*drum->id()), true);
		expect(rig.ml.pressed().mapping)
		    .to_equal(deluge::project::MappingTarget{deluge::project::LaneInputTarget{*drum->id()}});
		rig.ml.note_on_received(deluge::midi::id_of(cables().b), 2, 36, 127);

		expect(Learned::of(slot).channel_or_zone).not_().to_equal(kPoisonChannel);
		expect(Learned::of(slot).cable).to_equal(&cables().b);
		expect(Learned::of(slot).channel_or_zone).to_equal(2);
		expect(Learned::of(slot).note_or_cc).to_equal(36);
	});

	it("INSTRUMENT_INPUT: an instrument's input pad maps onto `LearnTarget::instrument_input`", _ {
		// The instrument arm runs the shared write after its extras rather than inside them.
		static spec::SongFixture fixture = spec::make_synth_song();
		// Learning an instrument's input reads its param manager.
		give_active_clip(fixture);
		::LearnedMIDI& slot = fixture.instrument->midiInput;

		slot.clear();
		expect(poison(slot)).to_be_true();

		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.ml.begin();
		rig.ml.thing_pressed(LearnTarget::instrument_input(*fixture.instrument->id()), true);
		expect(rig.ml.pressed().mapping)
		    .to_equal(deluge::project::MappingTarget{deluge::project::TrackInputTarget{*fixture.instrument->id()}});
		rig.ml.note_on_received(deluge::midi::id_of(cables().a), 9, 55, 127);

		expect(Learned::of(slot).channel_or_zone).not_().to_equal(kPoisonChannel);
		expect(Learned::of(slot).cable).to_equal(&cables().a);
		expect(Learned::of(slot).channel_or_zone).to_equal(9);
		expect(Learned::of(slot).note_or_cc).to_equal(55);
		// The instrument's held expression was let go before the learn.
		expect(rig.learns.expressions_cleared).to_equal(std::vector<uint32_t>{*fixture.instrument->id()});
	});

	// -- The three button targets ----------------------------------------------------------------

	it("LEARN: the button is the mode's on/off switch", _ {
		static spec::SongFixture fixture = spec::make_synth_song();
		expect(fixture.song).not_().to_be_null();

		// --- Through the real chain ---------------------------------------------------------
		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		expect(rig.ml.active()).to_be_false();
		rig.press(ButtonId::Learn, true, 1'000);
		const bool port_on = rig.ml.active();
		rig.press(ButtonId::Learn, false, 1'010);
		const bool port_off = !rig.ml.active();

		expect(port_on).to_be_true();
		expect(port_off).to_be_true();
		// Nothing fell off the end of the chain: `GlobalControls` declined LEARN
		// (`ViewArm::LearnOwns`) and `MidiLearn` claimed it.
		expect(rig.router.dropped_events()).to_equal(0);
	});

	it("PLAY under learn: the button learns, and the transport tail does NOT run", _ {
		// The two halves of main's PLAY arm in one example: the button is learned, and the transport tail does not
		// run. `midiEngine.globalMIDICommands` is a process singleton, so the poison step is what makes this honest.
		static spec::SongFixture fixture = spec::make_synth_song();
		::LearnedMIDI& slot = midiEngine.globalMIDICommands[static_cast<size_t>(GlobalMIDICommand::PLAY)];

		slot.clear();
		expect(poison(slot)).to_be_true();
		playbackHandler.playbackState = 0;

		// --- Through the real chain ---------------------------------------------------------
		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.gc.set_model(&fixture.song->project);
		// LEARN is a HOLD, not a toggle: main starts the mode on the press and ends it on the release, so
		// "LEARN still down" is the gesture that keeps the mode on. Releasing it here would call `end()` and there
		// would be no mode left for the next button to be learned under.
		rig.press(ButtonId::Learn, true, 2'000);
		expect(rig.ml.active()).to_be_true();
		rig.press(ButtonId::Play, true, 2'020);
		expect(rig.ml.pressed().kind).to_equal(services::LearnKind::PLAY_BUTTON);
		rig.ml.note_on_received(deluge::midi::id_of(cables().a), 1, 60, 127);

		expect(Learned::of(slot).channel_or_zone).not_().to_equal(kPoisonChannel);
		// The engine's copy comes from the MIDI settings, which find the device by its registered name: the spec's
		// cables are not registered, so it names no cable. The channel and note are what the learn wrote.
		expect(Learned::of(slot).channel_or_zone).to_equal(1);
		expect(Learned::of(slot).note_or_cc).to_equal(60);
		// `GlobalControls` really did abstain: playback is still stopped.
		expect(playbackHandler.playbackState).to_equal(0);
	});

	it("RECORD under learn: the same shape, on the RECORD slot", _ {
		static spec::SongFixture fixture = spec::make_synth_song();
		::LearnedMIDI& slot = midiEngine.globalMIDICommands[static_cast<size_t>(GlobalMIDICommand::RECORD)];

		slot.clear();
		expect(poison(slot)).to_be_true();
		playbackHandler.recording = RecordingMode::OFF;

		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.gc.set_model(&fixture.song->project);
		// LEARN is a HOLD, not a toggle: main starts the mode on the press and ends it on the release, so
		// "LEARN still down" is the gesture that keeps the mode on. Releasing it here would call `end()` and there
		// would be no mode left for the next button to be learned under.
		rig.press(ButtonId::Learn, true, 3'000);
		expect(rig.ml.active()).to_be_true();
		rig.press(ButtonId::Record, true, 3'020);
		expect(rig.ml.pressed().kind).to_equal(services::LearnKind::RECORD_BUTTON);
		rig.ml.note_on_received(deluge::midi::id_of(cables().b), 4, 62, 127);

		expect(Learned::of(slot).channel_or_zone).not_().to_equal(kPoisonChannel);
		// The engine's copy comes from the MIDI settings, which find the device by its registered name: the spec's
		// cables are not registered, so it names no cable. The channel and note are what the learn wrote.
		expect(Learned::of(slot).channel_or_zone).to_equal(4);
		expect(Learned::of(slot).note_or_cc).to_equal(62);
		expect(playbackHandler.recording).to_equal(RecordingMode::OFF);
	});

	it("TAP_TEMPO under learn: learns TAP, and the metronome/tap arm stays out of it", _ {
		// Main's two TAP_TEMPO branches are disjoint by their own `if`/`else if`. Here they are split across two
		// services, so the disjointness has to be proved: `GlobalControls` asks `LearnMode::active()` and abstains.
		static spec::SongFixture fixture = spec::make_synth_song();
		::LearnedMIDI& slot = midiEngine.globalMIDICommands[static_cast<size_t>(GlobalMIDICommand::TAP)];

		slot.clear();
		expect(poison(slot)).to_be_true();
		playbackHandler.metronomeOn = false;

		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.gc.set_model(&fixture.song->project);
		// LEARN is a HOLD, not a toggle: main starts the mode on the press and ends it on the release, so
		// "LEARN still down" is the gesture that keeps the mode on. Releasing it here would call `end()` and there
		// would be no mode left for the next button to be learned under.
		rig.press(ButtonId::Learn, true, 4'000);
		expect(rig.ml.active()).to_be_true();
		rig.press(ButtonId::TapTempo, true, 4'020);
		expect(rig.ml.pressed().kind).to_equal(services::LearnKind::TAP_TEMPO_BUTTON);
		rig.ml.note_on_received(deluge::midi::id_of(cables().a), 6, 48, 127);

		expect(Learned::of(slot).channel_or_zone).not_().to_equal(kPoisonChannel);
		// The engine's copy comes from the MIDI settings, which find the device by its registered name: the spec's
		// cables are not registered, so it names no cable. The channel and note are what the learn wrote.
		expect(Learned::of(slot).channel_or_zone).to_equal(6);
		expect(Learned::of(slot).note_or_cc).to_equal(48);
		expect(playbackHandler.metronomeOn).to_be_false();
	});

	// -- `endMidiLearnPressSession`'s delete-on-release -----------------------------------

	it("delete on release: holding a learned thing and letting go CLEARS it", _ {
		// The model is asserted before AND after: a spec that only checked "empty afterwards" would pass against a
		// service that never wrote anything in the first place.
		static spec::SongFixture fixture = spec::make_synth_song();
		const SectionSlot slot{*fixture.song, 1};

		slot.clear();

		// --- Poison: make the slot LOOK learned, so "cleared" cannot be inherited -------------
		expect(poison(slot)).to_be_true();
		expect(slot.containsSomething()).to_be_true();

		// --- The service --------------------------------------------------------------------
		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.ml.begin();
		rig.ml.thing_pressed(LearnTarget::section(1), true);
		rig.ml.note_on_received(deluge::midi::id_of(cables().a), 3, 64, 127);
		rig.ml.thing_pressed(LearnTarget::section(1), false);
		expect(slot.containsSomething()).to_be_true();
		expect(Learned::of(slot).channel_or_zone).to_equal(3);

		rig.ml.thing_pressed(LearnTarget::section(1), true);
		rig.ml.thing_pressed(LearnTarget::section(1), false);
		expect(slot.containsSomething()).to_be_false();
		expect(rig.ml.pressed().kind).to_equal(services::LearnKind::NONE);
	});

	it("delete on release: a release of a DIFFERENT kind of thing does nothing", _ {
		// There is one held thing, so a release whose kind does not match falls through -- which is what
		// stops a second finger's release from wiping the first finger's target.
		static spec::SongFixture fixture = spec::make_synth_song();
		const SectionSlot section_slot{*fixture.song, 3};

		section_slot.clear();

		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.ml.begin();
		rig.ml.thing_pressed(LearnTarget::section(3), true);
		rig.ml.thing_pressed(LearnTarget::clip(deluge::project::ClipAddress{fixture.clip->id()}), false);
		expect(rig.ml.pressed().kind).to_equal(services::LearnKind::SECTION);
		// The held target is still section 3: its learn edits a scratch committed to that section's record.
		expect(rig.ml.pressed().section_index).to_equal(section_slot.index);
	});

	// -- The flash -----------------------------------------------------------------------

	it("the flash is time-driven: the phase moves on a QUIET tick, with no input at all", _ {
		// Main's `midiLearnFlash` re-arms itself at `kFastFlashTime`, driven from `UITimerManager::routine`. Here that
		// is `next_timer()` + `tick()`, and the point of the example is that NOTHING is pressed between the
		// assertions.
		LearnRig rig;
		expect(rig.ml.next_timer().has_value()).to_be_false(); // nothing armed while learn is off

		rig.ml.begin();
		// Beginning learn toggles the phase ON and arms the timer.
		expect(rig.ml.flash_on()).to_be_true();
		expect(rig.ml.next_timer().has_value()).to_be_true();
		expect(*rig.ml.next_timer()).to_equal(LearnService::kFlashMs);

		// A quiet tick that does not reach the deadline: the phase must NOT move, and the
		// remaining time must come down by exactly what was spent.
		rig.ml.tick(1'020, 20);
		expect(rig.ml.flash_on()).to_be_true();
		expect(*rig.ml.next_timer()).to_equal(LearnService::kFlashMs - 20);

		// A quiet tick that reaches it: the phase flips and the timer re-arms, with no input.
		rig.ml.tick(1'060, LearnService::kFlashMs - 20);
		expect(rig.ml.flash_on()).to_be_false();
		expect(*rig.ml.next_timer()).to_equal(LearnService::kFlashMs);

		// And again, so "it flipped once" cannot pass for "it is flashing".
		rig.ml.tick(1'120, LearnService::kFlashMs);
		expect(rig.ml.flash_on()).to_be_true();
	});

	it("the flash arms the GRID and never the OLED", _ {
		// The grid's flush diffs against `last_sent`, so an unneeded grid
		// arm costs a repaint; an OLED surface is blitted unconditionally once it has rendered, so
		// an unneeded OLED arm is a permanent blit at the timer's cadence. Every reader of the flash phase is a pad
		// renderer.
		LearnRig rig;
		const Scene::RepaintSurfaces s = rig.ml.timer_repaints();
		expect(s.grid).to_be_true();
		expect(s.oled).to_be_false();
		expect(s.any()).to_be_true();
	});

	it("ending learn stops the flash and its timer", _ {
		// Ending learn unsets the flash timer and the phase. Asserted set, then asserted cleared -- never
		// defensively cleared.
		LearnRig rig;
		rig.ml.begin();
		expect(rig.ml.flash_on()).to_be_true();
		expect(rig.ml.next_timer().has_value()).to_be_true();

		rig.ml.end();
		expect(rig.ml.flash_on()).to_be_false();
		expect(rig.ml.next_timer().has_value()).to_be_false();

		// A tick after the end must not resurrect it.
		rig.ml.tick(9'000, 500);
		expect(rig.ml.flash_on()).to_be_false();
		expect(rig.ml.next_timer().has_value()).to_be_false();
	});

	// -- LEDs ------------------------------------------------------------------------------------

	it("the flash LEDs follow main's three conditions", _ {
		// PLAY, RECORD and TAP_TEMPO follow the flash phase, but only when the command is already learned OR that
		// button is the held thing. An unlearned, unheld button is left to whoever set it -- which here is
		// `GlobalControls`.
		static spec::SongFixture fixture = spec::make_synth_song();
		::LearnedMIDI& play_slot = midiEngine.globalMIDICommands[static_cast<size_t>(GlobalMIDICommand::PLAY)];
		::LearnedMIDI& record_slot = midiEngine.globalMIDICommands[static_cast<size_t>(GlobalMIDICommand::RECORD)];
		::LearnedMIDI& tap_slot = midiEngine.globalMIDICommands[static_cast<size_t>(GlobalMIDICommand::TAP)];

		// --- PLAY learned, RECORD and TAP not -------------------------------------------------
		play_slot.clear();
		record_slot.clear();
		tap_slot.clear();
		play_slot.cable = &cables().a;
		play_slot.channelOrZone = 1;
		play_slot.noteOrCC = 60;
		expect(play_slot.containsSomething()).to_be_true();
		expect(record_slot.containsSomething()).to_be_false();

		// --- The service ----------------------------------------------------------------------
		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.ml.begin(); // phase ON
		expect(rig.ml.flash_on()).to_be_true();
		deluge::ui::widgets::core::LedFrame frame;
		rig.ml.leds(frame);

		const auto [play_declared, play_on] = led_declared_on(frame, ButtonId::Play, 0);
		const auto [record_declared, record_on] = led_declared_on(frame, ButtonId::Record, 0);
		expect(play_declared).to_be_true();
		expect(play_on).to_be_true(); // learned -> follows the phase
		// The RECORD half is the interesting one: it is neither learned nor held, so it is not DECLARED, which is the
		// declarative spelling of "left to whoever set it".
		expect(record_declared).to_be_false();

		// Hold RECORD, and it starts following the phase without ever being learned.
		rig.ml.thing_pressed(LearnTarget::global_command(deluge::project::GlobalCommand::RECORD), true);
		deluge::ui::widgets::core::LedFrame held_frame;
		rig.ml.leds(held_frame);
		const auto [held_declared, held_on] = led_declared_on(held_frame, ButtonId::Record, 0);
		expect(held_declared).to_be_true();
		expect(held_on).to_be_true();

		// And the declaration really is the PHASE, not a constant: one quiet half-period later,
		// both LEDs are declared the other way. This is what ties `leds()` to `flash_on()`: main writes them from
		// the one flash bit, so LEDs that did not move with the phase would be a different UI.
		rig.ml.tick(1'000 + LearnService::kFlashMs, LearnService::kFlashMs);
		expect(rig.ml.flash_on()).to_be_false();
		deluge::ui::widgets::core::LedFrame flipped;
		rig.ml.leds(flipped);
		const auto [play2_declared, play2_on] = led_declared_on(flipped, ButtonId::Play, 0);
		const auto [rec2_declared, rec2_on] = led_declared_on(flipped, ButtonId::Record, 0);
		expect(play2_declared).to_be_true();
		expect(play2_on).to_be_false();
		expect(rec2_declared).to_be_true();
		expect(rec2_on).to_be_false();

		play_slot.clear();
	});

	it("the LEARN LED blinks at kFastFlashTime while learn is on, and is declared off when it is not", _ {
		// Main blinks the LEARN LED with `indicator_leds::blinkLed(IndicatorLED::LEARN, 255, 1)` on entering learn --
		// forever, at `blinkingType` 1's period -- and sets it off on leaving
		// (`origin/main:src/deluge/gui/views/view.cpp`).
		LearnRig rig;
		deluge::ui::widgets::core::LedFrame off_frame;
		rig.ml.leds(off_frame);
		const std::optional<deluge::ui::widgets::core::LedState> off = led_state(off_frame, ButtonId::Learn);
		expect(off.has_value()).to_be_true();
		expect(off->kind).to_equal(deluge::ui::widgets::core::LedState::Kind::Off);

		rig.ml.begin();
		deluge::ui::widgets::core::LedFrame on_frame;
		rig.ml.leds(on_frame);
		const std::optional<deluge::ui::widgets::core::LedState> on = led_state(on_frame, ButtonId::Learn);
		expect(on.has_value()).to_be_true();
		expect(on->kind).to_equal(deluge::ui::widgets::core::LedState::Kind::Shared);
		expect(on->rate).to_equal(deluge::ui::widgets::core::BlinkRate::Fast);
		// A blink with no deadline: `numBlinks == 255` never folds back
		// (`blinkLed` in `hid/led/indicator_leds.cpp`, `updateBlinkingLedStates`).
		expect(on->until_ms).to_equal(0);
		// And it really does change on its own at the fast period, which is what makes the declaration a blink rather
		// than a name for one.
		const deluge::ui::widgets::core::BlinkPhase phases[2] = {{}, {.origin_ms = 0, .initially_on = true, .running = true}};
		expect(deluge::ui::shell::led_is_on(*on, 0, phases))
		    .not_().to_equal(deluge::ui::shell::led_is_on(*on, LearnService::kFlashMs, phases));
	});

	// -- The chain, and the reachability gate ----------------------------------------------------

	it("the chain: outside learn, PLAY reaches the transport tail and MidiLearn declines", _ {
		// The other half of the routing claim. `MidiLearn` is routed LAST; outside learn its
		// `Play` arm reports unhandled and `GlobalControls`'s tail has already claimed the event,
		// so `dropped_events()` stays at zero and playback really starts.
		static spec::SongFixture fixture = spec::make_synth_song();
		playbackHandler.playbackState = 0;

		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.gc.set_model(&fixture.song->project);
		expect(rig.ml.active()).to_be_false();
		rig.press(ButtonId::Play, true, 5'000);

		expect(playbackHandler.playbackState).not_().to_equal(0);
		expect(rig.ml.pressed().kind).to_equal(services::LearnKind::NONE);
		expect(rig.router.dropped_events()).to_equal(0);

		playbackHandler.playbackState = 0;
	});

	it("the root gate: with a NON-root scene on top, LEARN does nothing here", _ {
		// The button arms above the transport tail are the ROOT view's fallback and only the root view's. Main's
		// LEARN inside a menu is the `LEARN` arm of `SoundEditor::buttonAction`
		// (`origin/main:src/deluge/gui/ui/sound_editor.cpp`), which is `MenuScene`'s to port -- so an ungated
		// `MidiLearn` would put a second, wrong owner on the button.
		LearnRig rig;
		rig.root.root = false;

		rig.press(ButtonId::Learn, true, 6'000);
		expect(rig.ml.active()).to_be_false();
		// Not merely unhandled by this service: nothing in the chain claimed it, which is exactly
		// what main does when the current UI declines and no tail arm names the button.
		expect(rig.router.dropped_events()).to_be_greater_than(0);

		// And the gate is the only thing refusing: flip it back and the same press works.
		rig.root.root = true;
		rig.press(ButtonId::Learn, true, 6'010);
		expect(rig.ml.active()).to_be_true();
	});

	// -- `ccReceivedForMIDILearn` ------------------------------------------------------------------

	it("a CC on a non-instrument target is learned as a note-on with the IS_A_CC bias", _ {
		// The bias is what lets one `LearnedMIDI` hold either a note or a CC (`io/midi/learned_midi.h`).
		static spec::SongFixture fixture = spec::make_synth_song();
		const SectionSlot slot{*fixture.song, 0};

		slot.clear();
		expect(poison(slot)).to_be_true();

		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.ml.begin();
		rig.ml.thing_pressed(LearnTarget::section(0), true);
		rig.ml.cc_received(deluge::midi::id_of(cables().a), 2, 74, 100);

		expect(Learned::of(slot).channel_or_zone).not_().to_equal(kPoisonChannel);
		expect(Learned::of(slot).cable).to_equal(&cables().a);
		expect(Learned::of(slot).channel_or_zone).to_equal(2 + IS_A_CC);
		expect(Learned::of(slot).note_or_cc).to_equal(74);
	});

	it("a CC with value 0 is ignored", _ {
		// A separate example because it is the one arm of the CC learn whose whole content is a refusal.
		static spec::SongFixture fixture = spec::make_synth_song();
		const SectionSlot slot{*fixture.song, 4};

		slot.clear();

		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.ml.begin();
		rig.ml.thing_pressed(LearnTarget::section(4), true);
		rig.ml.cc_received(deluge::midi::id_of(cables().a), 2, 74, 0);
		expect(slot.containsSomething()).to_be_false();
		// The release does not clear it either: a zero-valued CC cancels the delete-on-release as well.
		rig.ml.thing_pressed(LearnTarget::section(4), false);
		expect(slot.containsSomething()).to_be_false();
	});

	it("a CC on a MIDI-out instrument learns the input CHANNEL, not a note", _ {
		// The arm with three conjuncts: the held thing is an instrument, the CURRENT output is a MIDI instrument, and
		// nothing has been learned into the slot yet.
		static spec::SongFixture fixture = spec::make_midi_song();
		expect(fixture.instrument->type).to_equal(OutputType::MIDI_OUT);
		::LearnedMIDI& slot = fixture.instrument->midiInput;

		slot.clear();
		expect(poison(slot)).to_be_true();
		// The arm's third conjunct: it only fires on an EMPTY slot, which the song's mapping table holds.
		(void)deluge::edits::learnedMappingIn(*fixture.song,
		                                      deluge::project::TrackInputTarget{*fixture.instrument->id()},
		                                      ::LearnedMIDI{});

		// The clip the view has open is the MIDI track's, as the app tells the view state.
		deluge::ui::scenes::services::view_state().set_current_view(
		    deluge::gui::menuViewOf(fixture.song->getCurrentClip()));
		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.ml.begin();
		rig.ml.thing_pressed(LearnTarget::instrument_input(*fixture.instrument->id()), true);
		rig.ml.cc_received(deluge::midi::id_of(cables().b), 8, 74, 100);
		deluge::ui::scenes::services::view_state().set_current_view({});

		// The channel, with no CC bias, and no note (`LearnedMIDI::clear`'s 255) -- which is what distinguishes this arm
		// from the note-on fallback the previous example drives.
		expect(Learned::of(slot).cable).to_equal(&cables().b);
		expect(Learned::of(slot).channel_or_zone).to_equal(8);
		expect(Learned::of(slot).note_or_cc).to_equal(255);
	});

	// -- The transport: `UiEvent::Kind::MidiNoteOn` / `MidiCc` through the real `Router` -----------
	//
	// `note_on_received` and `cc_received` are reached by every example above by calling the
	// service directly, which pins the service's behaviour and says nothing about whether anything
	// can deliver a message to it.
	//
	// So these four drive the service from a **different sentinel to the rest of the file**:
	// `rig.router.route(...)`, the same call `Shell::route_midi` makes. `GlobalControls` is live in
	// its own slot throughout, one step ahead of `midi_learn` in the chain, so a routed message
	// reaching the model at all is also the evidence that `GlobalControls` did not swallow it.
	//
	// The first two also drive the firmware's own dispatchers (`PlaybackHandler::noteMessageReceived`,
	// `midiCCReceived`), which reach the app's shared `MidiLearn` through the current UI's base learn hooks:
	// `noteMessageReceived`'s `UI_MODE_MIDI_LEARN` gate, its `channelOrZone` mapping and its UI-first `if`/`else`
	// are all inside the path.

	it("MidiNoteOn: the note-on DISPATCHER and the Router both write the learned note", _ {
		static spec::SongFixture fixture = spec::make_synth_song();
		const SectionSlot slot{*fixture.song, 5};

		// --- The dispatcher, from `PlaybackHandler::noteMessageReceived` ----------------------
		slot.clear();
		deluge::ui::scenes::services::MidiLearn& learn = deluge::gui::ui::sharedMidiLearn();
		learn.set_model(&fixture.song->project);
		learn.begin();
		// The dispatcher's learn gate is the global UI mode, which the app mirrors from the service once per tick;
		// the spec sets it directly. Without it the dispatcher falls through to `offerNoteToLearnedThings` and this
		// example would assert two untouched slots.
		currentUIMode = UI_MODE_MIDI_LEARN;
		learn.thing_pressed(LearnTarget::section(5), true);
		bool thru = false;
		deluge::test::received::note(deluge::test::group_of(cables().a), /*on=*/true, 3, 64, 127, &thru);
		expect(Learned::of(slot).cable).to_equal(&cables().a);
		expect(Learned::of(slot).channel_or_zone).to_equal(zone_of(cables().a, 3));
		expect(Learned::of(slot).note_or_cc).to_equal(64);
		learn.thing_pressed(LearnTarget::section(5), false);
		learn.end();
		currentUIMode = UI_MODE_NONE;

		// --- Poison ---------------------------------------------------------------------------
		expect(poison(slot)).to_be_true();

		// --- The Router -----------------------------------------------------------------------
		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.ml.begin();
		rig.ml.thing_pressed(LearnTarget::section(5), true);
		const uint32_t dropped_before = rig.router.dropped_events();
		const bool handled = rig.router.route(midi_note_on(cables().a, 3, 64, 127), rig.ctx());

		// The bool `ShellHostUI::noteOnReceivedForMidiLearn` returns to `PlaybackHandler`, so the note does not also
		// play, nor reach the learn a second time.
		expect(handled).to_be_true();
		expect(rig.router.dropped_events()).to_equal(dropped_before);
		expect(Learned::of(slot).channel_or_zone).not_().to_equal(kPoisonChannel);
		expect(Learned::of(slot).cable).to_equal(&cables().a);
		expect(Learned::of(slot).channel_or_zone).to_equal(zone_of(cables().a, 3));
		expect(Learned::of(slot).note_or_cc).to_equal(64);
	});

	it("MidiCc: the CC DISPATCHER and the Router both write the learned CC", _ {
		// The dispatcher side is `PlaybackHandler::midiCCReceived` with a plain root UI current, whose base
		// `UI::ccReceivedForMidiLearn` reaches the shared learn; the Router side is the event
		// `ShellHostUI::ccReceivedForMidiLearn` routes. Both must land the same model write.
		static spec::SongFixture fixture = spec::make_synth_song();
		const SectionSlot slot{*fixture.song, 6};

		slot.clear();
		deluge::ui::scenes::services::MidiLearn& learn = deluge::gui::ui::sharedMidiLearn();
		learn.set_model(&fixture.song->project);
		learn.begin();
		// The base answer reaches the shared learn only in learn mode, which the app mirrors from the service once
		// per tick; the spec sets the global UI mode directly.
		currentUIMode = UI_MODE_MIDI_LEARN;
		// The current UI is `StubRootUI`, not the menu, so the base answer is the branch this example is about.
		// Asserted, because under the menu this would assert nothing.
		expect(getCurrentUI()).not_().to_equal(static_cast<UI*>(&shellHostUI));
		learn.thing_pressed(LearnTarget::section(6), true);
		bool thru = false;
		deluge::test::received::cc(deluge::test::group_of(cables().a), 2, 74, 100, &thru);
		expect(Learned::of(slot).cable).to_equal(&cables().a);
		// The `IS_A_CC` bias is applied by the learn itself, not by the dispatcher -- so it must appear from
		// `cc_received`, and NOT from the transport. `UiEvent::channel` carries the raw zone.
		expect(Learned::of(slot).channel_or_zone).to_equal(zone_of(cables().a, 2) + IS_A_CC);
		expect(Learned::of(slot).note_or_cc).to_equal(74);
		learn.thing_pressed(LearnTarget::section(6), false);
		learn.end();
		currentUIMode = UI_MODE_NONE;

		expect(poison(slot)).to_be_true();

		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.ml.begin();
		rig.ml.thing_pressed(LearnTarget::section(6), true);
		const bool handled = rig.router.route(midi_cc(cables().a, 2, 74, 100), rig.ctx());

		expect(handled).to_be_true();
		expect(Learned::of(slot).channel_or_zone).not_().to_equal(kPoisonChannel);
		expect(Learned::of(slot).cable).to_equal(&cables().a);
		expect(Learned::of(slot).channel_or_zone).to_equal(zone_of(cables().a, 2) + IS_A_CC);
		expect(Learned::of(slot).note_or_cc).to_equal(74);
	});

	it("the SCENE gets the message first, so a scene that claims it stops `midi_learn` seeing it", _ {
		// `PlaybackHandler::noteMessageReceived`'s first refusal: the current UI's `noteOnReceivedForMidiLearn` runs
		// before the learn, and its `true` is what skips the learn entirely. In the chain that is
		// `Router::run_chain`'s scene step running before its `midi_learn` step, and this example is the only thing in
		// the file that would fail if those two were swapped -- every other one routes through a scene that declines,
		// where the order is unobservable.
		static spec::SongFixture fixture = spec::make_synth_song();
		const SectionSlot slot{*fixture.song, 7};
		expect(poison(slot)).to_be_true();

		LearnRig rig;
		rig.root.claim_midi = true;
		rig.ml.set_model(&fixture.song->project);
		rig.ml.begin();
		rig.ml.thing_pressed(LearnTarget::section(7), true);
		const bool handled = rig.router.route(midi_note_on(cables().a, 3, 64, 127), rig.ctx());

		expect(handled).to_be_true();
		expect(rig.root.midi_seen).to_equal(1);
		// Still poisoned: the service never ran. If the chain consulted `midi_learn` first this
		// would hold `cable A / 3 / 64` instead.
		expect(Learned::of(slot).channel_or_zone).to_equal(kPoisonChannel);

		// And with the scene declining, the SAME rig, the same held thing and the same event do
		// reach the service -- so the assertion above is about the claim and not about some other
		// reason the model did not move.
		rig.root.claim_midi = false;
		expect(rig.router.route(midi_note_on(cables().a, 3, 64, 127), rig.ctx())).to_be_true();
		expect(Learned::of(slot).channel_or_zone).to_equal(zone_of(cables().a, 3));
		expect(Learned::of(slot).note_or_cc).to_equal(64);
	});

	it("a MIDI event naming no device is dropped", _ {
		// `UiEvent::device`'s documented "no message" value: the service reports the event unhandled, so
		// `Router` counts it as dropped, and the learn slot keeps its poison value.
		static spec::SongFixture fixture = spec::make_synth_song();
		const SectionSlot slot{*fixture.song, 8};
		expect(poison(slot)).to_be_true();

		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.ml.begin();
		rig.ml.thing_pressed(LearnTarget::section(8), true);
		const uint32_t dropped_before = rig.router.dropped_events();
		const bool handled = rig.router.route(UiEvent{.kind = UiEvent::Kind::MidiNoteOn, .device = {}}, rig.ctx());

		expect(handled).to_be_false();
		expect(rig.router.dropped_events()).to_equal(dropped_before + 1);
		expect(Learned::of(slot).channel_or_zone).to_equal(kPoisonChannel);
	});

	// -- `startMIDILearn`'s guard ------------------------------------------------------------------

	it("begin() refuses while another UI mode is active", _ {
		// Main's guard is `currentUIMode == UI_MODE_NONE || currentUIMode == UI_MODE_MIDI_LEARN`.
		// The mode lives on the root scene, so the service takes it through `set_other_mode_active`
		// -- the `ViewState` injection pattern, reduced to its one field.
		LearnRig rig;
		rig.ml.set_other_mode_active(true);
		rig.ml.begin();
		expect(rig.ml.active()).to_be_false();

		// And re-entering while ALREADY in learn is allowed and resets the held thing, which the guard's second
		// disjunct is there for.
		rig.ml.set_other_mode_active(false);
		rig.ml.begin();
		rig.ml.thing_pressed(LearnTarget::global_command(deluge::project::GlobalCommand::PLAY), true);
		expect(rig.ml.pressed().kind).to_equal(services::LearnKind::PLAY_BUTTON);
		rig.ml.set_other_mode_active(true);
		rig.ml.begin();
		expect(rig.ml.active()).to_be_true();
		expect(rig.ml.pressed().kind).to_equal(services::LearnKind::NONE);
	});

	// `UI_MODE_RECORD_COUNT_IN` (`origin/main:src/deluge/playback/playback_handler.cpp`
	// `setupPlaybackUsingInternalClock`) and `UI_MODE_STEM_EXPORT` were modes `startMIDILearn` refused, on every root.
	it("begin() refuses during a record count-in and while a stem export runs, whatever root is up", _ {
		LearnRig rig;
		deluge::ui::scenes::bind::test::FakeTransport transport;
		deluge::ui::scenes::bind::test::FakeAudioFacts audio;
		rig.ports.transport = &transport;
		rig.ports.audio = &audio;
		transport.count_in = 4;
		rig.ml.begin();
		expect(rig.ml.active()).to_equal(false, "during the count-in");
		transport.count_in = 0;
		audio.export_progress = deluge::ui::scenes::bind::StemExportProgress{.done = 0, .total = 2, .mixdown = false};
		rig.ml.begin();
		expect(rig.ml.active()).to_equal(false, "during the export");
		audio.export_progress.reset();
		rig.ml.begin();
		expect(rig.ml.active()).to_equal(true, "the control: with neither");
		rig.ml.end();
	});
});

describe midi_learn_reference("bridge::command_of: the device a learned command saves", $ {
	it("saves no device for a cable it cannot name, rather than reading it as a hosted one", _ {
		UnnamedCable cable;
		LearnedMIDI learned;
		learned.cable = &cable;
		learned.channelOrZone = 3;
		learned.noteOrCC = 64;
		const deluge::project::MidiCommand command = deluge::bridge::command_of(learned);
		expect(command.device.has_value()).to_be_false();
		expect(command.channel_or_zone).to_equal(int32_t{3});
		expect(command.note_or_cc).to_equal(int32_t{64});
	});

	it("saves a hosted cable as its own name and ids", _ {
		SpecCable cable{"KEYS"};
		cable.own_endpoint.set_identity(cable.name(), 0x1234, 0x5678);
		LearnedMIDI learned;
		learned.cable = &cable;
		const deluge::project::MidiCommand command = deluge::bridge::command_of(learned);
		expect(command.device.has_value()).to_be_true();
		if (command.device.has_value()) {
			expect(deluge::project::kind_of(*command.device)).to_equal(deluge::project::MidiDeviceKind::UsbDownstream);
		}
		const auto* downstream =
		    command.device ? std::get_if<deluge::project::MidiUsbDownstream>(&*command.device) : nullptr;
		expect(downstream != nullptr ? downstream->name : std::string{}).to_equal(std::string{"KEYS"});
		expect(downstream != nullptr ? static_cast<int32_t>(downstream->vendor_id) : 0).to_equal(int32_t{0x1234});
	});
});

describe midi_learn_table("a pad's learn is the song's mapping table's", $ {
	before_each([] {
		setRootUILowLevel(&stub_root_ui());
		display = &deluge::ui::scenes::spec::quiet_display();
		(void)quiet_audio();
		(void)cables();
	});

	// The command the table holds for a target, or an empty one.
	auto held = [](::Song& song, const deluge::project::MappingTarget& target) {
		const deluge::project::Mapping* entry = song.project.mappings.find(target);
		return entry != nullptr ? entry->source : deluge::project::MidiCommand{};
	};
	// The command a learn of a note from a cable on a channel writes.
	auto command = [](deluge::midi::Device& cable, uint8_t channel, uint8_t note) {
		::LearnedMIDI learned;
		learned.cable = &cable;
		learned.channelOrZone = channel;
		learned.noteOrCC = note;
		return deluge::bridge::command_of(learned);
	};

	it("CLIP: a learn writes the clip's mute entry, and a bare press and release unlearns it", _ {
		static spec::SongFixture fixture = spec::make_synth_song();
		const deluge::project::ClipMuteTarget target{fixture.clip->id()};

		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.ml.begin();
		rig.ml.thing_pressed(LearnTarget::clip(deluge::project::ClipAddress{fixture.clip->id()}), true);
		rig.ml.note_on_received(deluge::midi::id_of(cables().b), 5, 61, 127);
		rig.ml.thing_pressed(LearnTarget::clip(deluge::project::ClipAddress{fixture.clip->id()}), false);
		expect(held(*fixture.song, target)).to_equal(command(cables().b, 5, 61));
		rig.ml.thing_pressed(LearnTarget::clip(deluge::project::ClipAddress{fixture.clip->id()}), true);
		rig.ml.thing_pressed(LearnTarget::clip(deluge::project::ClipAddress{fixture.clip->id()}), false);
		expect(fixture.song->project.mappings.find(target)).to_be_null();
	});

	it("NOTEROW_MUTE and DRUM_INPUT: a learn writes the kit row's mute and input entries", _ {
		static spec::SongFixture fixture = spec::make_kit_song();
		static SoundDrum* drum = spec::add_drum<SoundDrum>(fixture);
		NoteRow* const row = fixture.clip->getNoteRowForDrum(drum);
		const deluge::project::DrumMuteTarget mute{*drum->id()};
		const deluge::project::LaneInputTarget input{*drum->id()};

		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.ml.begin();
		rig.ml.thing_pressed(LearnTarget::note_row_mute(row->drum != nullptr ? row->drum->id() : std::nullopt), true);
		rig.ml.note_on_received(deluge::midi::id_of(cables().a), 6, 40, 127);
		rig.ml.thing_pressed(LearnTarget::note_row_mute(row->drum != nullptr ? row->drum->id() : std::nullopt), false);
		expect(held(*fixture.song, mute)).to_equal(command(cables().a, 6, 40));
		rig.ml.thing_pressed(LearnTarget::note_row_mute(row->drum != nullptr ? row->drum->id() : std::nullopt), true);
		rig.ml.thing_pressed(LearnTarget::note_row_mute(row->drum != nullptr ? row->drum->id() : std::nullopt), false);
		expect(fixture.song->project.mappings.find(mute)).to_be_null();
		rig.ml.thing_pressed(LearnTarget::drum_input(*drum->id()), true);
		rig.ml.note_on_received(deluge::midi::id_of(cables().b), 8, 42, 127);
		rig.ml.thing_pressed(LearnTarget::drum_input(*drum->id()), false);
		expect(held(*fixture.song, input)).to_equal(command(cables().b, 8, 42));
	});

	it("INSTRUMENT_INPUT: a learn writes the track's input entry, and a bare press and release unlearns it", _ {
		static spec::SongFixture fixture = spec::make_synth_song();
		// Learning an instrument's input reads its param manager.
		give_active_clip(fixture);
		const deluge::project::TrackInputTarget target{*fixture.instrument->id()};

		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.ml.begin();
		rig.ml.thing_pressed(LearnTarget::instrument_input(*fixture.instrument->id()), true);
		rig.ml.note_on_received(deluge::midi::id_of(cables().a), 9, 50, 127);
		rig.ml.thing_pressed(LearnTarget::instrument_input(*fixture.instrument->id()), false);
		expect(held(*fixture.song, target)).to_equal(command(cables().a, 9, 50));
		rig.ml.thing_pressed(LearnTarget::instrument_input(*fixture.instrument->id()), true);
		rig.ml.thing_pressed(LearnTarget::instrument_input(*fixture.instrument->id()), false);
		expect(fixture.song->project.mappings.find(target)).to_be_null();
		expect(fixture.instrument->midiInput.containsSomething()).to_be_false();
	});

	it("MIDI_OUT: a CC learns the track's input channel into the table and the instrument", _ {
		static spec::SongFixture fixture = spec::make_midi_song();
		const deluge::project::TrackInputTarget target{*fixture.instrument->id()};

		// The clip the view has open is the MIDI track's, as the app tells the view state.
		deluge::ui::scenes::services::view_state().set_current_view(
		    deluge::gui::menuViewOf(fixture.song->getCurrentClip()));
		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.ml.begin();
		rig.ml.thing_pressed(LearnTarget::instrument_input(*fixture.instrument->id()), true);
		rig.ml.thing_pressed(LearnTarget::instrument_input(*fixture.instrument->id()), false); // unlearned
		expect(fixture.song->project.mappings.find(target)).to_be_null();
		rig.ml.thing_pressed(LearnTarget::instrument_input(*fixture.instrument->id()), true);
		rig.ml.cc_received(deluge::midi::id_of(cables().a), 3, 74, 100);
		deluge::ui::scenes::services::view_state().set_current_view({});
		expect(held(*fixture.song, target).channel_or_zone).to_equal(3);
		expect(fixture.instrument->midiInput.channelOrZone).to_equal(3);
		expect(fixture.instrument->midiInput.cable).to_equal(&cables().a);
	});

	it("CV: a note learns the track's input into the table and the instrument", _ {
		static spec::SongFixture fixture = spec::make_cv_song();
		const deluge::project::TrackInputTarget target{*fixture.instrument->id()};

		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.ml.begin();
		rig.ml.thing_pressed(LearnTarget::instrument_input(*fixture.instrument->id()), true);
		rig.ml.note_on_received(deluge::midi::id_of(cables().b), 4, 48, 127);
		expect(held(*fixture.song, target)).to_equal(command(cables().b, 4, 48));
		expect(fixture.instrument->midiInput.channelOrZone).to_equal(4);
		expect(fixture.instrument->midiInput.cable).to_equal(&cables().b);
	});

	it("a pad learn hands the learn port one learn request by its mapping target, with the note's device on an input", _ {
		static spec::SongFixture fixture = spec::make_synth_song();
		deluge::ui::scenes::bind::test::RecordingLearnSink recording;
		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		bind::Ports ports = deluge::gui::shell_host::host_ports();
		ports.learn = &recording;
		rig.ml.set_ports(&ports);
		rig.ml.begin();
		rig.ml.thing_pressed(LearnTarget::instrument_input(*fixture.instrument->id()), true);
		rig.ml.note_on_received(deluge::midi::id_of(cables().a), 4, 52, 127);
		expect(recording.calls.size()).to_equal(size_t{1});
		if (!recording.calls.empty()) {
			const deluge::ui::scenes::bind::test::RecordingLearnSink::Call& learn = recording.calls[0];
			expect(learn.kind).to_equal(deluge::ui::scenes::bind::test::RecordingLearnSink::Call::Kind::LEARN);
			expect(learn.target)
			    .to_equal(deluge::project::MappingTarget{deluge::project::TrackInputTarget{*fixture.instrument->id()}});
			expect(learn.command.has_value()).to_be_true();
			if (learn.command.has_value()) {
				expect(*learn.command).to_equal(command(cables().a, 4, 52));
			}
			expect(learn.input).to_equal(
			    deluge::ui::scenes::bind::LearnInput{.device = deluge::midi::id_of(cables().a), .channel_or_zone = 4});
		}
		expect(fixture.song->project.mappings.find(deluge::project::TrackInputTarget{*fixture.instrument->id()}))
		    .to_be_null(); // only the request: nothing else wrote
		rig.ml.set_ports(&deluge::gui::shell_host::host_ports());
	});

	it("a release that deletes hands the learn port an unlearn", _ {
		static spec::SongFixture fixture = spec::make_synth_song();
		deluge::ui::scenes::bind::test::RecordingLearnSink recording;
		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		bind::Ports ports = deluge::gui::shell_host::host_ports();
		ports.learn = &recording;
		rig.ml.set_ports(&ports);
		rig.ml.begin();
		rig.ml.thing_pressed(LearnTarget::clip(deluge::project::ClipAddress{fixture.clip->id()}), true);
		rig.ml.thing_pressed(LearnTarget::clip(deluge::project::ClipAddress{fixture.clip->id()}), false);
		expect(recording.calls.size()).to_equal(size_t{1});
		if (!recording.calls.empty()) {
			expect(recording.calls[0].target)
			    .to_equal(deluge::project::MappingTarget{deluge::project::ClipMuteTarget{fixture.clip->id()}});
			expect(recording.calls[0].command.has_value()).to_be_false();
		}
		rig.ml.set_ports(&deluge::gui::shell_host::host_ports());
	});

	it("an input learn on a synth records the velocity-to-level cable and the bend range", _ {
		static spec::SongFixture fixture = spec::make_synth_song();
		give_active_clip(fixture);
		Song* const saved = currentSong;
		deluge::test::make_current(fixture.song);
		const CableDefaults defaults{cables().a, 5, 0x20000000, 7};
		const uint32_t id = *fixture.instrument->id();

		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.ml.begin();
		rig.ml.thing_pressed(LearnTarget::instrument_input(*fixture.instrument->id()), true);
		rig.ml.note_on_received(deluge::midi::id_of(cables().a), 5, 60, 127);
		rig.ml.thing_pressed(LearnTarget::instrument_input(*fixture.instrument->id()), false);

		expect(recorded_velocity_cable(*fixture.song, deluge::project::OwnerId::instrument(id), fixture.clip->id()))
		    .to_equal(std::optional<int32_t>{0x20000000});
		expect(recorded_row(*fixture.song, deluge::project::SettingGroupId::CLIP_VALUES,
		                    deluge::project::ClipAddress{fixture.clip->id()}, "bendRange"))
		    .to_equal(std::string{"7"});
		deluge::test::make_current(saved);
	});

	it("an input learn on a kit row records the cable at that row and the row's bend range", _ {
		static spec::SongFixture fixture = spec::make_kit_song();
		static SoundDrum* drum = spec::add_drum<SoundDrum>(fixture);
		auto* const kit = static_cast<Kit*>(fixture.instrument);
		give_active_clip(fixture);
		Song* const saved = currentSong;
		deluge::test::make_current(fixture.song);
		fixture.song->setCurrentClip(fixture.clip);
		deluge::ui::scenes::services::view_state().set_current_view(deluge::gui::menuViewOf(fixture.clip));
		const CableDefaults defaults{cables().b, 2, 0x10000000, 5};

		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.ml.begin();
		rig.ml.thing_pressed(LearnTarget::drum_input(*drum->id()), true);
		rig.ml.note_on_received(deluge::midi::id_of(cables().b), 2, 36, 127);
		rig.ml.thing_pressed(LearnTarget::drum_input(*drum->id()), false);

		expect(recorded_velocity_cable(*fixture.song, deluge::project::OwnerId::drum(*drum->id()), fixture.clip->id()))
		    .to_equal(std::optional<int32_t>{0x10000000});
		const deluge::ui::scenes::menu::MenuContext ctx =
		    deluge::ui::scenes::spec::ctx_of(*fixture.song, deluge::gui::menuViewOf(fixture.clip), 0, false, false, false, false);
		expect(ctx.addresses.note_row.has_value()).to_be_true();
		if (ctx.addresses.note_row) {
			expect(recorded_row(*fixture.song, deluge::project::SettingGroupId::NOTE_ROW, *ctx.addresses.note_row,
			                    "bendRange"))
			    .to_equal(std::string{"5"});
		}
		fixture.song->setCurrentClip(nullptr);
		deluge::ui::scenes::services::view_state().set_current_view({});
		deluge::test::make_current(saved);
	});

	it("undoes a learn: the table and the track hold nothing they did not before", _ {
		static spec::SongFixture fixture = spec::make_synth_song();
		give_active_clip(fixture);
		Song* const saved = currentSong;
		deluge::test::make_current(fixture.song);
		const deluge::project::TrackInputTarget target{*fixture.instrument->id()};
		actionLogger.deleteAllLogs();

		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.ml.begin();
		rig.ml.thing_pressed(LearnTarget::instrument_input(*fixture.instrument->id()), true);
		rig.ml.note_on_received(deluge::midi::id_of(cables().a), 9, 50, 127);
		rig.ml.thing_pressed(LearnTarget::instrument_input(*fixture.instrument->id()), false);
		expect(held(*fixture.song, target)).to_equal(command(cables().a, 9, 50));

		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(fixture.song->project.mappings.find(target)).to_be_null();
		expect(fixture.instrument->midiInput.containsSomething()).to_be_false();
		deluge::test::make_current(saved);
	});

	it("undoes an unlearn: the table and the track hold the learn again", _ {
		static spec::SongFixture fixture = spec::make_synth_song();
		give_active_clip(fixture);
		Song* const saved = currentSong;
		deluge::test::make_current(fixture.song);
		const deluge::project::TrackInputTarget target{*fixture.instrument->id()};

		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.ml.begin();
		rig.ml.thing_pressed(LearnTarget::instrument_input(*fixture.instrument->id()), true);
		rig.ml.note_on_received(deluge::midi::id_of(cables().a), 9, 50, 127);
		rig.ml.thing_pressed(LearnTarget::instrument_input(*fixture.instrument->id()), false);
		actionLogger.deleteAllLogs();
		rig.ml.thing_pressed(LearnTarget::instrument_input(*fixture.instrument->id()), true);
		rig.ml.thing_pressed(LearnTarget::instrument_input(*fixture.instrument->id()), false);
		expect(fixture.song->project.mappings.find(target)).to_be_null();

		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(held(*fixture.song, target)).to_equal(command(cables().a, 9, 50));
		expect(fixture.instrument->midiInput.containsSomething()).to_be_true();
		deluge::test::make_current(saved);
	});

	it("records no step for a bare press and release on a thing with nothing learned", _ {
		static spec::SongFixture fixture = spec::make_synth_song();
		give_active_clip(fixture);
		Song* const saved = currentSong;
		deluge::test::make_current(fixture.song);
		actionLogger.deleteAllLogs();

		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.ml.begin();
		rig.ml.thing_pressed(LearnTarget::clip(deluge::project::ClipAddress{fixture.clip->id()}), true);
		rig.ml.thing_pressed(LearnTarget::clip(deluge::project::ClipAddress{fixture.clip->id()}), false);
		expect(actionLogger.firstAction[BEFORE]).to_be_null();
		deluge::test::make_current(saved);
	});

	it("records no step for learning again the note a thing has learned", _ {
		static spec::SongFixture fixture = spec::make_synth_song();
		give_active_clip(fixture);
		Song* const saved = currentSong;
		deluge::test::make_current(fixture.song);

		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.ml.begin();
		const auto learn = [&] {
			rig.ml.thing_pressed(LearnTarget::clip(deluge::project::ClipAddress{fixture.clip->id()}), true);
			rig.ml.note_on_received(deluge::midi::id_of(cables().b), 5, 61, 127);
			rig.ml.thing_pressed(LearnTarget::clip(deluge::project::ClipAddress{fixture.clip->id()}), false);
		};
		learn();
		actionLogger.deleteAllLogs();
		learn();
		expect(actionLogger.firstAction[BEFORE]).to_be_null();
		deluge::test::make_current(saved);
	});

	it("redoes a learn", _ {
		static spec::SongFixture fixture = spec::make_synth_song();
		give_active_clip(fixture);
		Song* const saved = currentSong;
		deluge::test::make_current(fixture.song);
		const deluge::project::ClipMuteTarget target{fixture.clip->id()};
		actionLogger.deleteAllLogs();

		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.ml.begin();
		rig.ml.thing_pressed(LearnTarget::clip(deluge::project::ClipAddress{fixture.clip->id()}), true);
		rig.ml.note_on_received(deluge::midi::id_of(cables().b), 5, 61, 127);
		rig.ml.thing_pressed(LearnTarget::clip(deluge::project::ClipAddress{fixture.clip->id()}), false);

		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(fixture.song->project.mappings.find(target)).to_be_null();
		expect(actionLogger.revert(AFTER, false, false)).to_be_true();
		expect(held(*fixture.song, target)).to_equal(command(cables().b, 5, 61));
		deluge::test::make_current(saved);
	});

	it("an input learn's velocity cable and bend range record no undo step of their own", _ {
		// Both are written as setup writes (`AutoParam::setBase`): the learn is the one step to undo.
		static spec::SongFixture fixture = spec::make_synth_song();
		give_active_clip(fixture);
		Song* const saved = currentSong;
		deluge::test::make_current(fixture.song);
		const CableDefaults defaults{cables().a, 4, 0x18000000, 6};
		actionLogger.deleteAllLogs();

		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.ml.begin();
		rig.ml.thing_pressed(LearnTarget::instrument_input(*fixture.instrument->id()), true);
		rig.ml.note_on_received(deluge::midi::id_of(cables().a), 4, 62, 127);
		rig.ml.thing_pressed(LearnTarget::instrument_input(*fixture.instrument->id()), false);

		expect(recorded_velocity_cable(*fixture.song, deluge::project::OwnerId::instrument(*fixture.instrument->id()),
		                               fixture.clip->id()))
		    .to_equal(std::optional<int32_t>{0x18000000});
		expect(actionLogger.firstAction[BEFORE]).not_().to_be_null(); // the learn's own step, and only it
		if (actionLogger.firstAction[BEFORE] != nullptr) {
			expect(actionLogger.firstAction[BEFORE]->type).to_equal(ActionType::SETTING_EDIT);
			expect(actionLogger.firstAction[BEFORE]->nextAction).to_be_null();
		}
		deluge::test::make_current(saved);
	});

	it("a drum-input learn records the row's bend range and velocity cable, and no undo step of their own", _ {
		static spec::SongFixture fixture = spec::make_kit_song();
		static SoundDrum* drum = spec::add_drum<SoundDrum>(fixture);
		give_active_clip(fixture);
		Song* const saved = currentSong;
		deluge::test::make_current(fixture.song);
		fixture.song->setCurrentClip(fixture.clip);
		deluge::ui::scenes::services::view_state().set_current_view(deluge::gui::menuViewOf(fixture.clip));
		const CableDefaults defaults{cables().b, 2, 0x10000000, 5};
		actionLogger.deleteAllLogs();

		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.ml.begin();
		rig.ml.thing_pressed(LearnTarget::drum_input(*drum->id()), true);
		rig.ml.note_on_received(deluge::midi::id_of(cables().b), 2, 36, 127);
		rig.ml.thing_pressed(LearnTarget::drum_input(*drum->id()), false);

		expect(recorded_velocity_cable(*fixture.song, deluge::project::OwnerId::drum(*drum->id()), fixture.clip->id()))
		    .to_equal(std::optional<int32_t>{0x10000000});
		expect(recorded_row(*fixture.song, deluge::project::SettingGroupId::NOTE_ROW,
		                    *deluge::bridge::address_of(*fixture.clip, *fixture.clip->getNoteRowForDrum(drum)),
		                    "bendRange"))
		    .to_equal(std::string{"5"});
		expect(actionLogger.firstAction[BEFORE]).not_().to_be_null(); // the learn's own step, and only it
		if (actionLogger.firstAction[BEFORE] != nullptr) {
			expect(actionLogger.firstAction[BEFORE]->type).to_equal(ActionType::SETTING_EDIT);
			expect(actionLogger.firstAction[BEFORE]->nextAction).to_be_null();
		}
		fixture.song->setCurrentClip(nullptr);
		deluge::ui::scenes::services::view_state().set_current_view({});
		deluge::test::make_current(saved);
	});

	it("an input learn on an MPE zone records the zone's bend ranges", _ {
		static spec::SongFixture fixture = spec::make_synth_song();
		give_active_clip(fixture);
		Song* const saved = currentSong;
		deluge::test::make_current(fixture.song);
		const uint8_t main_before = zoneBendRange(cables().a.expression_config(), deluge::midi::Zone::Lower, BEND_RANGE_MAIN);
		const uint8_t finger_before = zoneBendRange(cables().a.expression_config(), deluge::midi::Zone::Lower, BEND_RANGE_FINGER_LEVEL);
		cables().a.expression_config().expression(deluge::midi::Direction::In).set_zone_bend_range(deluge::midi::Zone::Lower, deluge::midi::BendRangeKind::Main, 3);
		cables().a.expression_config().expression(deluge::midi::Direction::In).set_zone_bend_range(deluge::midi::Zone::Lower, deluge::midi::BendRangeKind::Member, 24);
		actionLogger.deleteAllLogs();

		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.ml.begin();
		rig.ml.thing_pressed(LearnTarget::instrument_input(*fixture.instrument->id()), true);
		rig.ml.note_on_received(deluge::midi::id_of(cables().a), MIDI_CHANNEL_MPE_LOWER_ZONE, 60, 127);
		rig.ml.thing_pressed(LearnTarget::instrument_input(*fixture.instrument->id()), false);

		expect(recorded_row(*fixture.song, deluge::project::SettingGroupId::CLIP_VALUES,
		                    deluge::project::ClipAddress{fixture.clip->id()}, "bendRange"))
		    .to_equal(std::string{"3"});
		expect(recorded_row(*fixture.song, deluge::project::SettingGroupId::CLIP_VALUES,
		                    deluge::project::ClipAddress{fixture.clip->id()}, "bendRangeMPE"))
		    .to_equal(std::string{"24"});
		expect(actionLogger.firstAction[BEFORE]).not_().to_be_null(); // the learn's own step, and only it
		if (actionLogger.firstAction[BEFORE] != nullptr) {
			expect(actionLogger.firstAction[BEFORE]->type).to_equal(ActionType::SETTING_EDIT);
			expect(actionLogger.firstAction[BEFORE]->nextAction).to_be_null();
		}
		cables().a.expression_config().expression(deluge::midi::Direction::In).set_zone_bend_range(deluge::midi::Zone::Lower, deluge::midi::BendRangeKind::Main, main_before);
		cables().a.expression_config().expression(deluge::midi::Direction::In).set_zone_bend_range(deluge::midi::Zone::Lower, deluge::midi::BendRangeKind::Member, finger_before);
		deluge::test::make_current(saved);
	});

	it("an input learn makes a synth's expression set with a synth's bend defaults", _ {
		// A drum's set starts its finger range at the main range; a track's at its own default.
		static spec::SongFixture fixture = spec::make_synth_song();
		give_active_clip(fixture);
		Song* const saved = currentSong;
		deluge::test::make_current(fixture.song);
		expect(FlashStorage::defaultBendRange[BEND_RANGE_MAIN])
		    .not_().to_equal(FlashStorage::defaultBendRange[BEND_RANGE_FINGER_LEVEL]);
		expect(fixture.clip->paramManager.getExpressionParamSet()).to_be_null();
		const CableDefaults defaults{cables().a, 3, 0, 7};

		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.ml.begin();
		rig.ml.thing_pressed(LearnTarget::instrument_input(*fixture.instrument->id()), true);
		rig.ml.note_on_received(deluge::midi::id_of(cables().a), 3, 60, 127);
		rig.ml.thing_pressed(LearnTarget::instrument_input(*fixture.instrument->id()), false);

		const ExpressionParamSet* expression = fixture.clip->paramManager.getExpressionParamSet();
		expect(expression).not_().to_be_null();
		if (expression != nullptr) {
			expect(static_cast<int32_t>(expression->bendRange(BEND_RANGE_FINGER_LEVEL)))
			    .to_equal(static_cast<int32_t>(FlashStorage::defaultBendRange[BEND_RANGE_FINGER_LEVEL]));
		}
		deluge::test::make_current(saved);
	});

	it("a kit row whose drum is learned to a CC takes no bend range when the drum is set on it", _ {
		// A drum learned to a CC holds `channel + IS_A_CC`, which names no zone: setting the drum on a row must not
		// read a zone's range for it. Both zones' finger ranges hold a value no default has, so a misread shows.
		static spec::SongFixture fixture = spec::make_kit_song();
		static SoundDrum* drum = spec::add_drum<SoundDrum>(fixture);
		give_active_clip(fixture);
		Song* const saved = currentSong;
		deluge::test::make_current(fixture.song);
		deluge::midi::ExpressionInput& input = cables().a.expression_config().expression(deluge::midi::Direction::In);
		const deluge::midi::ExpressionInput saved_input = input;
		input.set_zone_bend_range(deluge::midi::Zone::Lower, deluge::midi::BendRangeKind::Member, 9);
		input.set_zone_bend_range(deluge::midi::Zone::Upper, deluge::midi::BendRangeKind::Member, 9);
		::LearnedMIDI& slot = drum->midiInput;
		const ::LearnedMIDI saved_slot = slot;
		slot.cable = &cables().a;
		slot.channelOrZone = static_cast<uint8_t>(IS_A_CC + 1);

		auto* kit = static_cast<Kit*>(fixture.instrument);
		NoteRow* row = fixture.clip->getNoteRowForDrum(drum);
		expect(row).not_().to_be_null();
		if (row != nullptr) {
			alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
			ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, fixture.song, fixture.clip);
			row->setDrum(nullptr, kit, stack->addNoteRow(fixture.clip->getNoteRowId(row, 0), row));
			row->setDrum(drum, kit, stack->addNoteRow(fixture.clip->getNoteRowId(row, 0), row));
			const ExpressionParamSet* expression = row->paramManager.getExpressionParamSet();
			const int32_t finger =
			    expression != nullptr ? static_cast<int32_t>(expression->bendRange(BEND_RANGE_FINGER_LEVEL)) : -1;
			expect(finger).not_().to_equal(9);
		}

		slot = saved_slot;
		input = saved_input;
		deluge::test::make_current(saved);
	});

	it("a kit row learned from a CC takes no bend range", _ {
		// A CC arrives as a note-on on `channel + IS_A_CC`, which names no channel or zone of the cable's.
		static spec::SongFixture fixture = spec::make_kit_song();
		static SoundDrum* drum = spec::add_drum<SoundDrum>(fixture);
		give_active_clip(fixture);
		Song* const saved = currentSong;
		deluge::test::make_current(fixture.song);
		fixture.song->setCurrentClip(fixture.clip);
		deluge::ui::scenes::services::view_state().set_current_view(deluge::gui::menuViewOf(fixture.clip));
		const deluge::ui::scenes::menu::MenuContext ctx =
		    deluge::ui::scenes::spec::ctx_of(*fixture.song, deluge::gui::menuViewOf(fixture.clip), 0, false, false, false, false);
		expect(ctx.addresses.note_row.has_value()).to_be_true();
		const std::string before =
		    ctx.addresses.note_row
		        ? recorded_row(*fixture.song, deluge::project::SettingGroupId::NOTE_ROW, *ctx.addresses.note_row, "bendRange")
		        : std::string{};
		// Channel 0 + IS_A_CC names no channel or zone of the cable's. Plant a range in every place it could be
		// mistaken for (channel 0's own range and both zones' finger ranges), so a misread would show.
		deluge::midi::ExpressionInput& input = cables().a.expression_config().expression(deluge::midi::Direction::In);
		const deluge::midi::ExpressionInput saved_input = input;
		input.set_channel_bend_range(0, 9);
		input.set_zone_bend_range(deluge::midi::Zone::Lower, deluge::midi::BendRangeKind::Member, 9);
		input.set_zone_bend_range(deluge::midi::Zone::Upper, deluge::midi::BendRangeKind::Member, 9);

		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.ml.begin();
		rig.ml.thing_pressed(LearnTarget::drum_input(*drum->id()), true);
		rig.ml.cc_received(deluge::midi::id_of(cables().a), 0, 74, 100);
		rig.ml.thing_pressed(LearnTarget::drum_input(*drum->id()), false);

		input = saved_input;
		expect(drum->midiInput.channelOrZone).to_equal(static_cast<int32_t>(IS_A_CC));
		if (ctx.addresses.note_row) {
			expect(recorded_row(*fixture.song, deluge::project::SettingGroupId::NOTE_ROW, *ctx.addresses.note_row,
			                    "bendRange"))
			    .to_equal(before);
		}
		fixture.song->setCurrentClip(nullptr);
		deluge::ui::scenes::services::view_state().set_current_view({});
		deluge::test::make_current(saved);
	});

	it("an input learn writes the velocity cable into every clip of the track, the arrangement's own too", _ {
		static spec::SongFixture fixture = spec::make_synth_song();
		give_active_clip(fixture);
		Song* const saved = currentSong;
		deluge::test::make_current(fixture.song);
		auto* synth = static_cast<SoundInstrument*>(fixture.instrument);
		const auto clone_onto = [&](InstrumentClip* clip) {
			ParamManagerForTimeline params;
			expect(params.cloneParamCollectionsFrom(&fixture.clip->paramManager, false)).to_equal(Error::NONE);
			clip->setAudioInstrument(synth, fixture.song, true, &params);
		};
		InstrumentClip* second = spec::detail::make_session_clip(fixture.song);
		clone_onto(second);
		InstrumentClip* arranged = spec::detail::place<InstrumentClip>(*fixture.song);
		arranged->setLoopLength(fixture.clip->loopLength());
		(void)fixture.song->live.clips.arrangement_only_clips.insertClipAt(arranged, 0);
		clone_onto(arranged);
		arranged->setSection(255);
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		const deluge::project::LaneWriteScope seed1{deluge::project::LaneWrite::Fresh}; // the spec's seed
		expect(deluge::edits::writes::insert(ctx, *synth, arranged, 0, arranged->loopLength()).has_value())
		    .to_be_true();
		expect(arranged->isArrangementOnlyClip()).to_be_true();
		const CableDefaults defaults{cables().a, 8, 0x14000000, 0};

		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.ml.begin();
		rig.ml.thing_pressed(LearnTarget::instrument_input(*synth->id()), true);
		rig.ml.note_on_received(deluge::midi::id_of(cables().a), 8, 60, 127);
		rig.ml.thing_pressed(LearnTarget::instrument_input(*synth->id()), false);

		const deluge::project::OwnerId owner = deluge::project::OwnerId::instrument(*synth->id());
		for (const Clip* clip : {static_cast<const Clip*>(fixture.clip), static_cast<const Clip*>(second),
		                         static_cast<const Clip*>(arranged)}) {
			expect(recorded_velocity_cable(*fixture.song, owner, clip->id())).to_equal(std::optional<int32_t>{0x14000000});
		}
		deluge::test::make_current(saved);
	});

	it("an input learn on a kit row leaves the row's automated bend range alone", _ {
		static spec::SongFixture fixture = spec::make_kit_song();
		static SoundDrum* drum = spec::add_drum<SoundDrum>(fixture);
		give_active_clip(fixture);
		Song* const saved = currentSong;
		deluge::test::make_current(fixture.song);
		fixture.song->setCurrentClip(fixture.clip);
		deluge::ui::scenes::services::view_state().set_current_view(deluge::gui::menuViewOf(fixture.clip));
		NoteRow* row = fixture.clip->getNoteRowForDrum(drum);
		expect(row).not_().to_be_null();
		(void)row->paramManager.getOrCreateExpressionParamSet(true); // a played bend made it, as a note would
		const deluge::project::ParamAddress bend{.owner = deluge::project::OwnerId::drum(*drum->id()),
		                                         .space = deluge::project::ParamSpace::EXPRESSION,
		                                         .id = deluge::plugin::ParamId{0},
		                                         .clip_id = fixture.clip->id()};
		expect(deluge::gui::shell_host::host_ports().controls_sink->write_param(bend, 0x10000000, 0, 24, deluge::ui::controls::Resolution::Knob)).to_be_true();
		const deluge::ui::scenes::menu::MenuContext ctx =
		    deluge::ui::scenes::spec::ctx_of(*fixture.song, deluge::gui::menuViewOf(fixture.clip), 0, false, false, false, false);
		const std::string before =
		    ctx.addresses.note_row
		        ? recorded_row(*fixture.song, deluge::project::SettingGroupId::NOTE_ROW, *ctx.addresses.note_row, "bendRange")
		        : std::string{};
		const CableDefaults defaults{cables().b, 6, 0, 9};

		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.ml.begin();
		rig.ml.thing_pressed(LearnTarget::drum_input(*drum->id()), true);
		rig.ml.note_on_received(deluge::midi::id_of(cables().b), 6, 40, 127);
		rig.ml.thing_pressed(LearnTarget::drum_input(*drum->id()), false);

		expect(ctx.addresses.note_row.has_value()).to_be_true();
		if (ctx.addresses.note_row) {
			expect(recorded_row(*fixture.song, deluge::project::SettingGroupId::NOTE_ROW, *ctx.addresses.note_row,
			                    "bendRange"))
			    .to_equal(before);
		}
		fixture.song->setCurrentClip(nullptr);
		deluge::ui::scenes::services::view_state().set_current_view({});
		deluge::test::make_current(saved);
	});

	it("an input learn leaves an automated bend range alone", _ {
		static spec::SongFixture fixture = spec::make_synth_song();
		give_active_clip(fixture);
		Song* const saved = currentSong;
		deluge::test::make_current(fixture.song);
		const uint32_t id = *fixture.instrument->id();
		const deluge::project::ParamAddress bend{.owner = deluge::project::OwnerId::instrument(id),
		                                         .space = deluge::project::ParamSpace::EXPRESSION,
		                                         .id = deluge::plugin::ParamId{0},
		                                         .clip_id = fixture.clip->id()};
		(void)fixture.clip->paramManager.getOrCreateExpressionParamSet(); // a played bend made it, as a note would
		expect(deluge::gui::shell_host::host_ports().controls_sink->write_param(bend, 0x10000000, 0, 24, deluge::ui::controls::Resolution::Knob)).to_be_true();
		const std::string before = recorded_row(*fixture.song, deluge::project::SettingGroupId::CLIP_VALUES,
		                                        deluge::project::ClipAddress{fixture.clip->id()}, "bendRange");
		const CableDefaults defaults{cables().a, 6, 0, 9};

		LearnRig rig;
		rig.ml.set_model(&fixture.song->project);
		rig.ml.begin();
		rig.ml.thing_pressed(LearnTarget::instrument_input(*fixture.instrument->id()), true);
		rig.ml.note_on_received(deluge::midi::id_of(cables().a), 6, 61, 127);
		rig.ml.thing_pressed(LearnTarget::instrument_input(*fixture.instrument->id()), false);

		expect(recorded_row(*fixture.song, deluge::project::SettingGroupId::CLIP_VALUES,
		                    deluge::project::ClipAddress{fixture.clip->id()}, "bendRange"))
		    .to_equal(before);
		deluge::test::make_current(saved);
	});
});

describe midi_follow_defaults("MIDI follow's defaults", $ {
	it("start with no follow channel learned, as main's engine does", _ {
		MidiEngine fresh;
		for (const LearnedMIDI& channel : fresh.midiFollowChannelType) {
			expect(channel.containsSomething()).to_be_false();
		}
	});

	it("reset to no follow channel, so incoming MIDI follows only a channel the user sets", _ {
		const deluge::test::midi_settings::Held held;
		LearnedMIDI& a = midiEngine.midiFollowChannelType[util::to_underlying(MIDIFollowChannelType::A)];
		a.clear();
		a.channelOrZone = 0; // a channel the user set
		deluge::midi::settings::reset_follow();
		expect(a.containsSomething()).to_be_false();
	});
});
// clang-format on

DELUGE_SPEC(midi_learn_spec, midi_learn_spec_body, midi_learn_reference, midi_learn_table, midi_follow_defaults)
