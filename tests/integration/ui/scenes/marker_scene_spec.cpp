/// @file
/// @brief `MarkerScene` -- the port of `SampleMarkerEditor` -- driven through a real `Shell` over
///        `uitest::FakeSurfaceSet`, against a real `Sample`.
///
/// @par The sample fixture, and why it never touches the card
///
/// A spec process has no mounted card with the file this `Sample` claims to be. It does not have to: a column is read
/// from the sample's **peak index** (`deluge::sample::waveform_columns`), which the fixture seeds with a chosen
/// min/max per cluster (`support/peak_seed.h`). Every column on block boundaries is then answered from the index, the
/// waveform is exactly the shape the fixture asked for, and no I/O happens.
///
/// That is not a workaround for the harness: it is the path every render takes on the device once the sample's
/// index holds the blocks under the view, which playback and the background scan fill.
///
/// @par The reference
///
/// The "against main's editor" group, and the select-encoder examples, compare the port against what upstream
/// `main`'s `SampleMarkerEditor` answers for the same gesture on the same fixture, as
/// `tests/golden/ui/menu_oracle/marker_scene.tsv` and its `pads/marker_*` and `pixels/marker_*` files hold it: the
/// markers after each turn or tap, the selected marker, the loop lock, the view after a zoom or a scroll, the main
/// pads (`renderMainPads`, which draws `renderColumn` and `renderMarkerInCol` over the waveform) and the 128x48 OLED
/// page (`renderOLED`).
///
/// The pad overlay in particular is compared against the real `renderColumn`/`renderMarkerInCol`, reached through the
/// public `renderMainPads` because both are private (`SampleMarkerEditor::renderColumn` and `renderMarkerInCol` in
/// `origin/main:src/deluge/gui/ui/sample_marker_editor.h`). A transcription of those two bodies, as the host target
/// `tests/unit/ui/widgets/markers_grid_spec.cpp` would have to keep (it cannot link `deluge_app`), would drift from
/// them.
///
/// One divergence is **measured** here rather than only written down: `renderMainPads`'
/// phase-2 suppression, which the scene deliberately does not follow (see `marker_scene.h`). It is
/// asserted in both directions at its example.
///
/// @note The spec may include `gui/`; the library may not. Same rule `browser_scene_spec.cpp` runs under.

#include "base/divide.h"
#include "board_config.h"
#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/l10n/strings.h"
#include "gui/ui/menu_view_of.h"
#include "gui/ui/shell_host/host_ports.h"
#include "instruments/classic/source_constants.h"
#include "instruments/classic/state_access.h"
#include "instruments/classic/words.h"
#include "libdeluge/board.h"
#include "libdeluge/control_surface.h"
#include "model/lane_owner.h"
#include "project/clip_address.h"
#include "project/device_settings.h"
#include "project/instrument_slot.h"
#include "project/lane_write_scope.h"
#include "project/note_probability.h"
#include "project/sample_marker.h"
#include "ui/gfx/grid/pad_grid.h"
#include "ui/gfx/grid/palette.h"
#include "ui/gfx/oled/geometry.h"
#include "ui/scenes/bind/ports/device_settings.h"
#include "ui/scenes/bind/ports/sound_writes.h"
#include "ui/scenes/bind/ports/waveforms.h"
#include "ui/scenes/bind/ports/write_sink.h"
#include "ui/scenes/marker/marker_scene.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_core.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/menu/node_id.h"
#include "ui/scenes/menu/nodes/nodes.h"
#include "ui/scenes/menu/nodes/sound_filters.h"
#include "ui/scenes/menu/nodes/sound_osc.h"
#include "ui/scenes/menu/nodes/sound_voice.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/registry.h"
#include "ui/scenes/services/peak_retry.h"
#include "ui/scenes/services/view_state.h"

#include "ui/scenes/services/waveform_paint.h"
#include "ui/shell/profile.h"
#include "ui/shell/profiles/deluge.h"
#include "ui/shell/router.h"
#include "ui/shell/scene.h"
#include "ui/shell/shell.h"
#include "ui/views/grid/marker.h"
#include "ui/views/grid/playhead.h"
#include "ui/views/oled/marker.h"
#include "ui/views/waveform/peaks.h"
#include "ui/views/waveform/view.h"
#include "ui/widgets/core/input.h"
#include "ui/widgets/core/metrics.h"
#include "ui/widgets/core/style.h"
#include "ui/widgets/grid/columns.h"
#include "ui/widgets/oled/sample_position.h"
#include "ui/widgets/oled/text.h"

#include "gui/ui/shell_guest_services.h"
#include "gui/ui/shell_host_ui.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_root.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/led/pad_leds.h"
#include "model/clip/audio_clip.h"
#include "model/edits/setting_edit.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/sample/sample.h"
#include "model/sample/sample_holder_for_voice.h"
#include "model/song/song.h"
#include "model/voice/voice_sample.h"
#include "playback/playback_handler.h"
#include "processing/sound/sound.h"
#include "processing/sound/source_resources.h"
#include "storage/cluster/cluster.h"
#include "storage/multi_range/multisample_range.h"

#include "fakes.h"
#include "integration/scenarios/slot_coherence.h"
#include "model/project_bridge/slot_bridge.h"
#include "model/project_bridge/source_bridge.h"
#include "support/global_guest_menu.h"
#include "support/marker_scene_fixtures.h"
#include "support/menu_over_root.h"
#include "support/oracle_files.h"
#include "support/oracle_table.h"
#include "support/popup_capture.h"
#include "support/slot_record.h"
#include "support/song_fixture.h"

// Before <cppspec.hpp>: it #defines `it`, which collides with every local named `it` in the project
// headers this drags in.
#include "support/card_access.h"
#include "support/fake_host_rig.h"

#include "support/mocks/fake_surfaces.h"
#include "support/printers/project_address_printer.h"
#include "support/printers/ranges_cause_printer.h"
#include "support/printers/rgb_printer.h"
#include "support/printers/sound_record_printer.h"
#include "unit/ui/widgets/support/frames.h"

#include "support/record_state.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "support/menu_context.h"

#include "cppspec.hpp"
#include "support/matchers/value_matchers.h"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"

/// `Buttons::isButtonPressed` reads `buttonStates` (`hid/buttons.cpp`), which the header does not export.
namespace Buttons {
extern bool buttonStates[NUM_BUTTON_COLS + 1][NUM_BUTTON_ROWS];
} // namespace Buttons

using deluge::project::SampleMarker;
using namespace deluge::ui::scenes;
using deluge::ui::scenes::marker::kMarkerSceneKind;
using deluge::ui::scenes::marker::marker_scene;
using deluge::ui::scenes::marker::MarkerScene;
using deluge::ui::scenes::menu::MenuContext;
using deluge::ui::shell::BoardProfile;
using deluge::ui::shell::SceneId;
using deluge::ui::shell::SceneKind;
using deluge::ui::shell::Shell;
using deluge::ui::shell::ShellConfig;

namespace mf = deluge::ui::scenes::spec::marker_fx;
using mf::AudioRig;
using mf::kBytesPerFrame;
using mf::kSampleLength;
using mf::kZoomMax;
using mf::make_sample;
using mf::Rig;

namespace {

// --- the fixture ------------------------------------------------------------------------------

/// @brief A 128x64 single-panel board, so the same scene can be recorded at the other shipped
///        panel geometry.
constexpr DelugeDisplayDesc kDisplays64[] = {{128, 64, 0}};

DelugeBoard board_64() {
	DelugeBoard b = deluge::ui::shell::kDelugeBoard;
	b.display_height = 64;
	b.display_count = 1;
	b.displays = kDisplays64;
	return b;
}

const BoardProfile& profile_64() {
	static const BoardProfile p = [] {
		static constexpr const deluge::ui::widgets::core::Style* kStyles[] = {
		    &deluge::ui::widgets::core::kDelugeStyle64};
		BoardProfile q = deluge_profile();
		q.style_by_index = kStyles;
		return q;
	}();
	return p;
}

/// @brief Events handed to the marker scene itself, so the actions it files come back for the example to read.
struct DirectEvents {
	deluge::ui::shell::ButtonSet held{};
	deluge::ui::widgets::core::PadMask pads{};

	/// @brief One main-pad event.
	/// @param shift Is shift held?
	deluge::ui::shell::Result pad(int32_t x, int32_t y, bool on, bool shift = false) {
		const deluge::ui::shell::UiContext ctx{held, pads, shift, false, 0, deluge_profile()};
		return marker_scene().handle(deluge::ui::shell::UiEvent{.kind = deluge::ui::shell::UiEvent::Kind::Pad,
		                                                        .x = static_cast<uint8_t>(x),
		                                                        .y = static_cast<uint8_t>(y),
		                                                        .velocity = static_cast<uint8_t>(on ? 127 : 0),
		                                                        .on = on},
		                             ctx);
	}

	/// @brief One turn of the horizontal encoder.
	deluge::ui::shell::Result horizontal(int32_t delta, bool shift) {
		const deluge::ui::shell::UiContext ctx{held, pads, shift, false, 0, deluge_profile()};
		return marker_scene().handle(
		    deluge::ui::shell::UiEvent{.kind = deluge::ui::shell::UiEvent::Kind::Encoder,
		                               .encoder = deluge::ui::widgets::core::EncoderRole::Horizontal,
		                               .delta = static_cast<int8_t>(delta)},
		    ctx);
	}
};

/// @brief The string ids of the popups @p r files, in order.
std::vector<uint16_t> popups_of(const deluge::ui::shell::Result& r) {
	std::vector<uint16_t> out;
	for (const auto& a : r.actions) {
		if (a.kind == deluge::ui::shell::Action::Kind::Popup) {
			out.push_back(a.popup_string);
		}
	}
	return out;
}

constexpr uint16_t popup_id(deluge::l10n::String s) {
	return static_cast<uint16_t>(s);
}

/// @brief `marker_scene.tsv`: where `main`'s editor leaves the markers after each gesture below.
spec::OracleTable& table() {
	return spec::OracleTable::named("marker_scene");
}

/// @brief The values of row (`marker/<name>`, @p column), or `<no row>` alone when there is none.
std::vector<std::string> frozen(std::string_view name, std::string_view column) {
	const std::vector<std::string>* v = table().find("marker/" + std::string{name}, column);
	return v != nullptr ? *v : std::vector<std::string>{"<no row>"};
}

/// @brief The one value of row (`marker/<name>`, @p column), as a number; -1 when there is no such row.
int64_t frozen_number(std::string_view name, std::string_view column) {
	const std::vector<std::string> v = frozen(name, column);
	return v.size() == 1 && v[0] != "<no row>" ? std::stoll(v[0]) : -1;
}

/// @brief Where the port's main pads first differ from a reference pad image, and how many differ.
///
/// Main columns only: the sidebar is `renderSidebar`'s, which this scene does not port (see the class docstring), so
/// main's two sidebar columns have no counterpart to compare. A missing image differs everywhere.
struct PadDiff {
	int32_t count = 0;
	int32_t first_x = -1;
	int32_t first_y = -1;
};

PadDiff pad_diff_excusing(int32_t excused_column, Rig& r, const std::optional<spec::OraclePads>& frozen_pads) {
	const deluge::ui::gfx::grid::PadGrid& g = r.fake.grid().grid();
	PadDiff d;
	for (int32_t x = 0; x < kDisplayWidth; x++) {
		if (x == excused_column) {
			continue;
		}
		for (int32_t y = 0; y < kDisplayHeight; y++) {
			if (!frozen_pads || !(g.at(static_cast<uint8_t>(x), static_cast<uint8_t>(y)) == (*frozen_pads)[y][x])) {
				if (d.count == 0) {
					d.first_x = x;
					d.first_y = y;
				}
				d.count++;
			}
		}
	}
	return d;
}

PadDiff pad_diff(Rig& r, const std::optional<spec::OraclePads>& frozen_pads) {
	return pad_diff_excusing(-1, r, frozen_pads);
}

/// @brief Q30's column: the fixture's first column starts at frame 0, where main's scan reads only the first whole
///        cluster (`origin/main:src/deluge/gui/waveform/waveform_renderer.cpp` `WaveformRenderer::findPeaksPerCol`'s
///        initial-transient arm), and ours takes the peak of every frame the column covers.
constexpr int32_t kQ30Column = 0;

/// @brief Assert the port's main pads are `pads/<name>.txt`, pad for pad, but for Q30's column, which must differ.
/// @param self The enclosing `it(...)` block's lambda parameter -- `expect` expands to `self.expect`.
template <typename Self>
void expect_pads_match(Self& self, Rig& r, std::string_view name) {
	const std::optional<spec::OraclePads> main_pads = spec::OracleFiles::pads(name);
	const PadDiff d = pad_diff_excusing(kQ30Column, r, main_pads);
	// The coordinates first, so a failure names a pad rather than only a count.
	expect(d.first_x).to_equal(-1);
	expect(d.first_y).to_equal(-1);
	expect(d.count).to_equal(0);
	// The excused column differs from main's: a port that matched it there would have lost Q30.
	expect(pad_diff(r, main_pads).count).to_be_greater_than(0);
}

/// @brief A fake holding the host's waveform at @p at: its info, and its peaks over the whole-waveform window, which is
///        the window the editor opens on with no view remembered. The fake answers those peaks by column at any window
///        inside its length, so under a remembered view it stands in for the host's info alone.
/// @param length The length the fake answers in place of the host's, when given.
bind::test::FakeWaveforms host_fake(const bind::WaveformAddress& at, std::optional<uint64_t> length = std::nullopt) {
	const bind::Waveforms& host = *deluge::gui::shell_host::host_ports().waveforms;
	const int64_t whole =
	    deluge::base::ceil_div(static_cast<int64_t>(host.info(at).value_or(bind::WaveformInfo{}).length_samples),
	                           deluge::ui::views::waveform::kColumns);
	const deluge::ui::views::waveform::PeakRead read =
	    host.peaks(at, {.scroll = 0, .zoom = std::max<int64_t>(1, whole)});
	bind::test::FakeWaveforms::Entry entry{.at = at, .info = host.info(at).value_or(bind::WaveformInfo{})};
	for (int32_t c = 0; c < deluge::ui::views::waveform::kColumns; c++) {
		entry.peaks[static_cast<size_t>(c)] = read.column(c).peak().value_or(deluge::ui::views::waveform::Peak{});
	}
	if (length) {
		entry.info.length_samples = *length;
	}
	bind::test::FakeWaveforms fake;
	fake.waveforms.push_back(entry);
	return fake;
}

/// @brief The host's waveforms, passed through, with each read counted: the read's own widening of the running range
///        is the host's.
struct Counted final : bind::Waveforms {
	mutable int32_t reads = 0;
	[[nodiscard]] std::optional<bind::WaveformInfo> info(const bind::WaveformAddress& a) const override {
		return deluge::gui::shell_host::host_ports().waveforms->info(a);
	}
	[[nodiscard]] deluge::ui::views::waveform::PeakRead peaks(const bind::WaveformAddress& a,
	                                                          deluge::ui::views::waveform::Window at) const override {
		reads++;
		return deluge::gui::shell_host::host_ports().waveforms->peaks(a, at);
	}
	[[nodiscard]] std::optional<int64_t> play_position(const bind::WaveformAddress&) const override {
		return std::nullopt;
	}
};

/// A length past what 32 bits count: 2^33 frames.
constexpr uint64_t kLongLength = uint64_t{1} << 33;

/// @brief How many main pads of @p a differ from @p b.
int32_t main_pads_differ(const deluge::ui::gfx::grid::PadGrid& a, const deluge::ui::gfx::grid::PadGrid& b) {
	int32_t n = 0;
	for (uint8_t x = 0; x < kDisplayWidth; x++) {
		for (uint8_t y = 0; y < kDisplayHeight; y++) {
			n += a.at(x, y) == b.at(x, y) ? 0 : 1;
		}
	}
	return n;
}

/// @brief The pin of marker @p m.
deluge::ui::views::waveform::MarkerPin pin_of(SampleMarker m) {
	return marker_scene().pins()[static_cast<size_t>(m)];
}

/// @brief The editor over the ports' fakes and a model song of its own: a synth whose source 0 plays one range, with a
///        zone over 1000 frames, and a fake waveform of 1000 frames there. No legacy song or host port is read.
struct FakeMarkerRig {
	spec::FakeHostRig fakes;
	deluge::ui::shell::SceneRegistry reg = scene_registry();
	uitest::FakeSurfaceSet fake;
	Shell shell;
	/// The synth's range, where the waveform is.
	static constexpr bind::WaveformAddress kRange{
	    .kind = bind::WaveformAddress::Kind::RANGE, .slot = spec::FakeHostRig::kSynthSlot, .source = 0, .range = 0};
	/// The synth clip, as an audio clip's address.
	static constexpr bind::WaveformAddress kClip{.kind = bind::WaveformAddress::Kind::AUDIO_CLIP,
	                                             .clip = spec::FakeHostRig::kSynthClip};
	/// A finished mono file of 1000 frames, its bars centred on 0, one pad a 2^24 range (Q8.24).
	static constexpr bind::WaveformInfo kInfo{
	    .length_samples = 1000, .sample_rate = 44100, .channels = 1, .centre = 0, .span = 1 << 24, .identity = 1};

	FakeMarkerRig(const FakeMarkerRig&) = delete;
	FakeMarkerRig& operator=(const FakeMarkerRig&) = delete;
	FakeMarkerRig()
	    : fake(deluge::ui::shell::kDelugeBoard, deluge_profile()),
	      shell(fake, deluge_profile(), reg, deluge::ui::shell::Services{}, ShellConfig{}) {
		using deluge::instruments::classic::SourceId;
		const deluge::instruments::classic::SoundState sample = deluge::test::with_kind(
		    deluge::instruments::classic::SoundState{}, SourceId::A, deluge::instruments::classic::OscType::Sample);
		fakes.hold_synth(deluge::instruments::classic::with_ranges(
		    sample, SourceId::A,
		    {deluge::synth::SourceRange{.top_note = deluge::instruments::classic::kOpenTopNote,
		                                .file_path = "SAMPLES/a.wav",
		                                .zone = {.start = 0, .end = 1000}}}));
		fakes.model.getOrCreateDocAudioClip(spec::FakeHostRig::kSynthClip).end_pos = 1000;
		fakes.host.waveforms.waveforms.push_back({.at = kRange, .info = kInfo});
		bind::WaveformInfo clip = kInfo;
		clip.identity = 2; // another file than the range's
		fakes.host.waveforms.waveforms.push_back({.at = kClip, .info = clip});
	}
	~FakeMarkerRig() {
		while (shell.stack().depth() > 0) {
			shell.stack().pop(SceneKind::Null);
		}
	}

	/// @brief The sound root's context over the synth's source 0: its one range resolved.
	[[nodiscard]] MenuContext range_context() { return fakes.synth_context(); }
	/// @brief The synth clip's context, as an audio clip's.
	[[nodiscard]] MenuContext clip_context() {
		MenuContext ctx = fakes.synth_context();
		ctx.is_audio_clip = true;
		ctx.addresses.clip = spec::FakeHostRig::kSynthClip;
		return ctx;
	}
	/// @brief Open the editor over @p ctx on @p marker.
	void open(const MenuContext& ctx, SampleMarker marker) {
		marker_scene().open(ctx);
		shell.init(SceneId{kMarkerSceneKind, static_cast<uint16_t>(static_cast<int16_t>(marker))});
	}
	void tick(uint32_t at_ms) { shell.tick(at_ms); }
	/// @brief One detent of the select encoder.
	void turn_select(int32_t detents, uint32_t at_ms) {
		shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_ENCODER, 3, 0, static_cast<int16_t>(detents * 2)}, at_ms);
	}
	void pad(int32_t x, int32_t y, bool on, uint32_t at_ms) {
		shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_PAD, static_cast<uint8_t>(x), static_cast<uint8_t>(y),
		                                      static_cast<int16_t>(on ? 255 : 0)},
		                     at_ms);
	}
	/// @brief Whether the editor is on the shell's stack.
	[[nodiscard]] bool editing() {
		for (const deluge::ui::shell::Scene* sc : shell.stack().scenes()) {
			if (sc->kind() == kMarkerSceneKind) {
				return true;
			}
		}
		return false;
	}
};

} // namespace

// clang-format off
describe marker_scene_spec_body("scenes/marker MarkerScene", $ {

	before_each([] {
		if (display == nullptr) {
			display = &deluge::ui::scenes::spec::quiet_display();
		}
	});

	context("on fakes", _ {
		it("refuses to open with no waveform at the range, and with no waveforms port", _ {
			FakeMarkerRig r;
			MenuContext ctx = r.range_context();
			expect(ctx.range_index).to_equal(int16_t{0});
			expect(MarkerScene::can(ctx)).to_be_true();
			ctx.ports.waveforms = nullptr;
			expect(MarkerScene::can(ctx)).to_be_false();
			r.fakes.host.waveforms.waveforms.clear();
			expect(MarkerScene::can(r.range_context())).to_be_false();
		});

		it("writes a sound's start moved by the select encoder to the sound port, as a marker's move", _ {
			FakeMarkerRig r;
			r.open(r.range_context(), SampleMarker::START);
			r.tick(0);
			r.turn_select(1, 10);
			r.tick(10);
			expect(r.fakes.host.sound_writes.calls.size()).to_equal(size_t{1});
			if (!r.fakes.host.sound_writes.calls.empty()) {
				const bind::test::RecordingSoundWrites::Call& call = r.fakes.host.sound_writes.calls[0];
				expect(call.slot).to_equal(spec::FakeHostRig::kSynthSlot);
				expect(call.cause).to_equal(bind::RangesCause{.kind = bind::RangesCause::Kind::MARKER,
				                                              .marker = SampleMarker::START});
				expect(call.ranges.size()).to_equal(size_t{1});
				if (!call.ranges.empty()) {
					expect(call.ranges[0].zone.start).to_be_greater_than(uint64_t{0});
				}
			}
		});

		it("asks the clip port to move an audio clip's start", _ {
			FakeMarkerRig r;
			r.open(r.clip_context(), SampleMarker::START);
			r.tick(0);
			r.turn_select(1, 10);
			r.tick(10);
			expect(r.fakes.host.clip_writes.calls.size()).to_equal(size_t{1});
			if (!r.fakes.host.clip_writes.calls.empty()) {
				const bind::test::RecordingClipWrites::Call& call = r.fakes.host.clip_writes.calls[0];
				expect(call.kind).to_equal(bind::test::RecordingClipWrites::Call::Kind::MARKER);
				expect(call.clip).to_equal(spec::FakeHostRig::kSynthClip);
				expect(call.path).to_equal(std::string{"startSamplePos"});
			}
			expect(r.fakes.host.sound_writes.calls.size()).to_equal(size_t{0});
		});

		it("asks for the playhead while a voice plays only with the device's flash cursor on", _ {
			// 15 ms is `kPlayheadMs`: `graphicsRoutine`'s every pass.
			FakeMarkerRig r;
			const deluge::project::DevicePath cursor = deluge::project::device_path::kPlayCursor;
			expect(static_cast<int>(r.fakes.host.device.write(cursor, std::to_underlying(deluge::project::FlashCursor::OFF))))
			    .to_equal(static_cast<int>(bind::DeviceWrite::STORED));
			r.open(r.range_context(), SampleMarker::END);
			r.tick(0);
			r.fakes.host.waveforms.waveforms[0].position = 500;
			expect(marker_scene().next_timer()).not_().to_equal(std::optional<uint32_t>{15});
			expect(static_cast<int>(r.fakes.host.device.write(cursor, std::to_underlying(deluge::project::FlashCursor::SLOW))))
			    .to_equal(static_cast<int>(bind::DeviceWrite::STORED));
			expect(marker_scene().next_timer()).to_equal(std::optional<uint32_t>{15});
		});

		it("refuses the mute column's exit while the UI port says a note auditions, and exits on it otherwise", _ {
			FakeMarkerRig r;
			r.open(r.range_context(), SampleMarker::START);
			r.tick(0);
			r.fakes.host.ui.auditioning_now = true;
			r.pad(kDisplayWidth, 0, true, 10);
			r.tick(10);
			expect(r.editing()).to_be_true();
			r.pad(kDisplayWidth, 0, false, 20);
			r.fakes.host.ui.auditioning_now = false;
			r.pad(kDisplayWidth, 0, true, 30);
			r.tick(30);
			expect(r.editing()).to_be_false();
		});

		it("reads the waveform once a frame, at the view's window", _ {
			FakeMarkerRig r;
			r.open(r.range_context(), SampleMarker::START);
			r.tick(0);
			const deluge::ui::views::waveform::Window window{.scroll = marker_scene().x_scroll(), .zoom = marker_scene().x_zoom()};
			expect(window.zoom).to_equal(deluge::base::ceil_div(1000, deluge::ui::views::waveform::kColumns));
			expect(r.fakes.host.waveforms.reads.size()).to_equal(size_t{1});
			if (!r.fakes.host.waveforms.reads.empty()) {
				expect(r.fakes.host.waveforms.reads[0])
				    .to_equal(bind::test::FakeWaveforms::Read{.at = FakeMarkerRig::kRange, .in = window});
			}
			r.tick(200); // the blink's next phase draws again
			expect(r.fakes.host.waveforms.reads.size()).to_equal(size_t{2});
			if (r.fakes.host.waveforms.reads.size() == 2) {
				expect(r.fakes.host.waveforms.reads[1])
				    .to_equal(bind::test::FakeWaveforms::Read{.at = FakeMarkerRig::kRange, .in = window});
			}
		});

		it("Q13: reopens its view clamped into a shorter file swapped in under the range", _ {
			FakeMarkerRig r;
			r.open(r.range_context(), SampleMarker::START);
			r.tick(0);
			expect(marker_scene().x_zoom()).to_equal(deluge::base::ceil_div(1000, deluge::ui::views::waveform::kColumns));
			bind::WaveformInfo& info = r.fakes.host.waveforms.waveforms[0].info;
			info.length_samples = 160;
			info.identity = 7; // another file
			r.tick(200);
			expect(marker_scene().x_zoom()).to_equal(int64_t{10});
			expect(marker_scene().x_scroll()).to_equal(int64_t{0});
			// The same file growing keeps the view where it is.
			info.length_samples = 320;
			r.tick(400);
			expect(marker_scene().x_zoom()).to_equal(int64_t{10});
		});
	});

	// --- composition --------------------------------------------------------------------------

	it("draws the main pads only, leaving the sidebar to the view beneath", _ {
		// `SampleMarkerEditor::renderMainPads` fills the main pads and `renderSidebar` defers to the
		// root (`SampleMarkerEditor::renderSidebar`); `getGreyoutColsAndRows` is `0b10`.
		const deluge::ui::shell::Scene& s = marker_scene();
		expect(s.pad_regions()).to_equal(deluge::ui::shell::PadRegions::Main);
		expect(static_cast<uint64_t>(s.greyout_mask().cols)).to_equal(uint64_t{0b10});
		expect(static_cast<uint64_t>(s.greyout_mask().rows)).to_equal(uint64_t{0});
	});

	it("claims every pad but the audition column, which the host hands to the clip view", _ {
		// `SampleMarkerEditor::padAction`'s audition arm (`origin/main:src/deluge/gui/ui/sample_marker_editor.cpp`).
		expect(marker_scene().grid_pad_claim()).to_equal(deluge::ui::shell::GridPadClaim::AllButClipAudition);
	});

	// --- opening ------------------------------------------------------------------------------

	it("opens zoomed all the way out, on the marker SceneId::arg names", _ {
		Rig r;
		r.open(SampleMarker::END);
		r.tick(0);
		expect(static_cast<int32_t>(marker_scene().marker_type())).to_equal(static_cast<int32_t>(SampleMarker::END));
		// Opened with no remembered view: scroll 0, zoom = max_zoom().
		expect(static_cast<int32_t>(marker_scene().x_scroll())).to_equal(0);
		expect(static_cast<int32_t>(marker_scene().x_zoom())).to_equal(kZoomMax);
	});

	it("adopts the holder's remembered scroll and zoom when it has one", _ {
		Rig r;
		r.remembered = {.scroll = kZoomMax * 2, .zoom = kZoomMax / 2};
		r.open(SampleMarker::START);
		r.tick(0);
		expect(static_cast<int32_t>(marker_scene().x_zoom())).to_equal(kZoomMax / 2);
		expect(static_cast<int32_t>(marker_scene().x_scroll())).to_equal(kZoomMax * 2);
	});

	it("refuses to open with no sample on the holder", _ {
		Rig r;
		r.range->sampleHolder.audioFile = nullptr;
		expect(MarkerScene::can(r.ctx())).to_be_false();
		r.open(SampleMarker::START);
		r.tick(0);
		bool on_stack = false;
		for (const deluge::ui::shell::Scene* s : r.shell.stack().scenes()) {
			on_stack = on_stack || s->kind() == kMarkerSceneKind;
		}
		expect(on_stack).to_be_false();
		r.range->sampleHolder.audioFile = r.sample;
	});

	// --- the select encoder, against main ----------------------------------------------------

	it("moves the START marker one column per detent and writes it through", _ {
		Rig r;
		r.open(SampleMarker::START);
		r.tick(0);
		expect(static_cast<int32_t>(r.range->sampleHolder.startPos)).to_equal(0);

		r.turn_select(1, 10);
		r.tick(10);
		// One column right at max zoom is one column's worth of samples.
		expect(static_cast<int32_t>(r.range->sampleHolder.startPos)).to_equal(kZoomMax);

		r.turn_select(2, 20);
		r.tick(20);
		expect(static_cast<int32_t>(r.range->sampleHolder.startPos)).to_equal(3 * kZoomMax);
	});

	it("writes the same position main's selectEncoderAction writes, for the same turns", _ {
		Rig r;
		r.open(SampleMarker::START);
		r.tick(0);
		r.turn_select(1, 10);
		r.tick(10);
		r.turn_select(1, 20);
		r.tick(20);
		expect(mf::markers_of(r.range->sampleHolder)).to_equal(frozen("select_two_turns", "markers"));
		expect(static_cast<int32_t>(r.range->sampleHolder.startPos)).to_equal(2 * kZoomMax);
	});

	it("keeps the sound's record current: a moved marker is in the record a save writes, as main's Edit puts it", _ {
		Rig r;
		expect(deluge::harness::soundIncoherence(*r.sound, *r.song.song)).to_equal(std::string{});
		const uint64_t start_before = r.range->sampleHolder.startPos;

		r.open(SampleMarker::START);
		r.tick(0);
		r.turn_select(1, 10);
		r.tick(10);
		expect(r.range->sampleHolder.startPos).to_be_greater_than(start_before);
		expect(deluge::harness::soundIncoherence(*r.sound, *r.song.song)).to_equal(std::string{});
		expect(mf::markers_of(r.range->sampleHolder)).to_equal(frozen("record_one_turn", "markers"));
	});

	it("keeps an audio clip's moved marker in its descriptor record, which a save writes, where main's moves it", _ {
		AudioRig r;
		r.open(SampleMarker::START);
		r.tick(0);
		r.turn_select(1, 10);
		r.tick(10);
		expect(r.played().first).to_be_greater_than(0U);
		expect(r.recorded()).to_equal(r.played());
		expect(mf::clip_markers_of(r.played())).to_equal(frozen("audio_clip_turn", "clip_markers"));
	});

	it("keeps a playing audio clip playing from the moved marker's record, turn after turn, as main's does", _ {
		AudioRig r;
		const uint8_t saved_playback_state = playbackHandler.playbackState;
		playbackHandler.playbackState = PLAYBACK_SWITCHED_ON | PLAYBACK_CLOCK_INTERNAL_ACTIVE;
		r.f.clip->activeIfNoSolo = true;
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		r.f.clip->resumePlayback(setupModelStackWithTimelineCounter(memory, r.f.song, r.f.clip), true);
		expect(r.f.clip->voiceSample).not_().to_be_null(); // playing before the turn

		r.open(SampleMarker::START);
		r.tick(0);
		r.turn_select(1, 10);
		r.tick(10);
		expect(r.played().first).to_be_greater_than(0U);
		expect(r.recorded()).to_equal(r.played());
		expect(r.f.clip->voiceSample).not_().to_be_null();

		// Opened again and turned again, where main's editor, opened over the playing clip, takes it.
		while (r.shell.stack().depth() > 0) {
			r.shell.stack().pop(SceneKind::Null);
		}
		const uint64_t before = r.played().first;
		r.open(SampleMarker::START);
		r.tick(20);
		r.turn_select(1, 30);
		r.tick(30);
		expect(r.played().first).to_be_greater_than(before);
		expect(r.recorded()).to_equal(r.played());
		expect(r.f.clip->voiceSample).not_().to_be_null();
		expect(mf::clip_markers_of(r.played())).to_equal(frozen("audio_playing_turn", "clip_markers"));

		r.f.clip->unassignVoiceSample(false);
		r.f.clip->activeIfNoSolo = false;
		playbackHandler.playbackState = saved_playback_state;
	});

	it("hands a moved marker to the sound port as its source's ranges, naming the marker", _ {
		Rig r;
		bind::test::RecordingSoundWrites recording;
		r.open(SampleMarker::START, &recording);
		r.tick(0);
		r.turn_select(1, 10);
		r.tick(10);
		expect(recording.calls.size()).to_equal(size_t{1});
		if (recording.calls.empty()) {
			return;
		}
		const bind::test::RecordingSoundWrites::Call& g = recording.calls[0];
		expect(g.kind).to_equal(bind::test::RecordingSoundWrites::Call::Kind::RANGES);
		expect(g.slot).to_equal(*r.ctx().addresses.slot);
		expect(g.source).to_equal(0);
		expect(g.ranges.size()).to_equal(size_t{1});
		expect(static_cast<int32_t>(g.ranges[0].zone.start)).to_equal(kZoomMax);
		expect(g.cause).to_equal(bind::RangesCause{.kind = bind::RangesCause::Kind::MARKER,
		                                           .marker = SampleMarker::START});
		expect(static_cast<int32_t>(r.range->sampleHolder.startPos)).to_equal(0); // nothing but the port wrote
	});

	it("hands an audio clip's moved marker to the clip port by the clip's address", _ {
		AudioRig r;
		bind::test::RecordingClipWrites clip_writes;
		r.open(SampleMarker::END, &clip_writes);
		r.tick(0);
		r.turn_select(-1, 10);
		r.tick(10);
		expect(clip_writes.calls.size()).to_equal(size_t{1});
		if (clip_writes.calls.empty()) {
			return;
		}
		const bind::test::RecordingClipWrites::Call& g = clip_writes.calls[0];
		expect(g.kind).to_equal(bind::test::RecordingClipWrites::Call::Kind::MARKER);
		expect(g.clip).to_equal(deluge::project::ClipAddress{r.f.clip->id()});
		expect(g.path).to_equal(std::string{"endSamplePos"});
		expect(g.value).to_equal(static_cast<int64_t>(kSampleLength - kZoomMax));
		expect(r.played().second).to_equal(kSampleLength);
	});

	it("counts a moved marker as editing the instrument", _ {
		Rig r;
		r.song.instrument->editedByUser = false;
		r.open(SampleMarker::START);
		r.tick(0);
		r.turn_select(1, 10);
		r.tick(10);
		expect(r.song.instrument->editedByUser).to_be_true();
	});

	it("remembers its view in the view-state store, not on the holder", _ {
		Rig r;
		r.open(SampleMarker::START);
		r.tick(0);
		r.x_enc_button(true, 10);
		r.tick(10);
		r.turn_horizontal(1, 20);
		r.tick(20);
		expect(r.view().has_value()).to_be_true();
		expect(static_cast<int32_t>(r.view()->zoom)).to_equal(kZoomMax / 2);
	});

	it("writes a source's first range into the record when the editor is reached on a source with none", _ {
		spec::SongFixture f = spec::make_synth_song();
		Song* const saved = currentSong;
		currentSong = f.song;
		auto* sound = deluge::model::effects_owner_of(deluge::model::owner_of(*f.instrument))->sound;
		deluge::edits::settingFor(*sound, "osc1/type", deluge::serialization::Value::makeScalar("sample"));
		const deluge::project::SlotAddress slot{deluge::project::SlotAddress::Kind::OUTPUT, *f.instrument->id()};
		const bool had_none = deluge::ui::scenes::spec::first_ranges(slot).empty();

		MenuContext recorded = spec::ctx_of(*f.song, deluge::gui::menuViewOf(f.clip), 0, false, false, false, false);
		bind::test::RecordingSoundWrites recording;
		recorded.ports.sound_writes = &recording;
		if (had_none) {
			expect(menu::ensure_first_range(recorded)).to_be_true();
			expect(recording.calls.size()).to_equal(size_t{1});
			if (recording.calls.empty()) {
				currentSong = saved;
				return;
			}
			expect(recording.calls[0].kind).to_equal(bind::test::RecordingSoundWrites::Call::Kind::RANGES);
			expect(recording.calls[0].ranges.size()).to_equal(size_t{1});
			expect(recording.calls[0].ranges[0].top_note).to_equal(deluge::instruments::classic::kOpenTopNote);
		}

		MenuContext ctx = spec::ctx_of(*f.song, deluge::gui::menuViewOf(f.clip), 0, false, false, false, false);
		expect(menu::ensure_first_range(ctx)).to_be_true();
		expect(ctx.range_index).to_equal(static_cast<int16_t>(0));
		expect(deluge::ui::scenes::spec::first_ranges(slot).size()).to_equal(size_t{1});
		expect(deluge::harness::soundIncoherence(*sound, *f.song)).to_equal(std::string{});
		// The range is the one a source makes for itself, as legacy's getOrCreateFirstRange leaves it.
		deluge::edits::settingFor(*sound, "osc2/type", deluge::serialization::Value::makeScalar("sample"));
		(void)sound->getOrCreateFirstRange(1);
		const std::vector<deluge::synth::SourceRange> legacy = deluge::bridge::rangesOf(sound->sourceResources[1]);
		const std::vector<deluge::synth::SourceRange> first =
		    deluge::ui::scenes::spec::first_ranges(slot);
		expect(legacy.empty()).to_be_false();
		expect(first.empty()).to_be_false();
		if (!legacy.empty() && !first.empty()) {
			expect(first[0]).to_equal(legacy[0]);
		}
		expect(had_none).to_be_true();
		currentSong = saved;
	});

	it("keeps the range's loop lock when another file is loaded into the range, as main's holder keeps it", _ {
		Rig r;
		r.sample->filePath = "SAMPLES/A.WAV";
		r.range->sampleHolder.filePath = "SAMPLES/A.WAV";
		r.range->sampleHolder.startPos = 2 * kZoomMax;
		r.range->sampleHolder.endPos = 12 * kZoomMax;
		r.range->sampleHolder.loopStartPos = 4 * kZoomMax;
		r.range->sampleHolder.loopEndPos = 8 * kZoomMax;
		r.open(SampleMarker::LOOP_START);
		r.tick(0);
		r.pad(4, 3, true, 10); // hold LOOP_START
		r.tick(10);
		r.pad(7, 3, true, 20); // tap LOOP_END: locked
		r.tick(20);

		(void)r.load_into(*r.range, "SAMPLES/B.WAV");
		r.reopen(SampleMarker::LOOP_START, 0);
		r.tick(30);
		expect(deluge::ui::scenes::spec::first_ranges(r.slot())[0].file_path)
		    .to_equal(std::string{"SAMPLES/B.WAV"});
		r.turn_select(1, 40);
		r.tick(40);
		// Still locked: the loop end keeps its length from the start.
		expect(static_cast<int32_t>(r.range->sampleHolder.loopStartPos)).to_equal(5 * kZoomMax);
		expect(static_cast<int32_t>(r.range->sampleHolder.loopEndPos)).to_equal(9 * kZoomMax);
	});

	it("keeps the range's scroll and zoom when another file is loaded into the range", _ {
		Rig r;
		r.sample->filePath = "SAMPLES/A.WAV";
		r.range->sampleHolder.filePath = "SAMPLES/A.WAV";
		r.open(SampleMarker::START);
		r.tick(0);
		r.x_enc_button(true, 10);
		r.tick(10);
		r.turn_horizontal(1, 20);
		r.tick(200); // past the zoom's slide
		const int64_t scroll = marker_scene().x_scroll();
		expect(static_cast<int32_t>(marker_scene().x_zoom())).to_equal(kZoomMax / 2);

		(void)r.load_into(*r.range, "SAMPLES/B.WAV");
		r.reopen(SampleMarker::START, 0);
		r.tick(300);
		expect(static_cast<int32_t>(marker_scene().x_zoom())).to_equal(kZoomMax / 2);
		expect(marker_scene().x_scroll()).to_equal(scroll);
	});

	it("keeps the loop lock with its range as a range is inserted before it, and gives the new range none", _ {
		Rig r;
		r.sample->filePath = "SAMPLES/A.WAV";
		r.range->sampleHolder.filePath = "SAMPLES/A.WAV";
		r.range->sampleHolder.startPos = 2 * kZoomMax;
		r.range->sampleHolder.endPos = 12 * kZoomMax;
		r.range->sampleHolder.loopStartPos = 4 * kZoomMax;
		r.range->sampleHolder.loopEndPos = 8 * kZoomMax;
		r.open(SampleMarker::LOOP_START);
		r.tick(0);
		r.pad(4, 3, true, 10); // hold LOOP_START
		r.tick(10);
		r.pad(7, 3, true, 20); // tap LOOP_END: locked
		r.tick(20);
		expect(r.view().has_value()).to_be_true();
		if (r.view().has_value()) {
			expect(r.view()->loop_locked).to_be_true();
		}

		// A range below it: the locked range is now the source's second, and the new first holds the same file.
		expect(deluge::gui::shell_host::host_ports().sound_writes->insert_range(r.slot(), 0, 0, 40, std::nullopt)).to_be_true();
		auto* inserted = static_cast<MultisampleRange*>(r.source->ranges.getElement(0));
		auto* moved = static_cast<MultisampleRange*>(r.source->ranges.getElement(1));
		r.range = moved; // the source's vector moved it
		inserted->sampleHolder.filePath = "SAMPLES/A.WAV";
		inserted->sampleHolder.audioFile = r.sample;
		inserted->sampleHolder.startPos = 2 * kZoomMax;
		inserted->sampleHolder.endPos = 12 * kZoomMax;
		inserted->sampleHolder.loopStartPos = 4 * kZoomMax;
		inserted->sampleHolder.loopEndPos = 8 * kZoomMax;

		r.reopen(SampleMarker::LOOP_START, 1);
		r.tick(30);
		r.turn_select(1, 40);
		r.tick(40);
		expect(static_cast<int32_t>(moved->sampleHolder.loopStartPos)).to_equal(5 * kZoomMax);
		expect(static_cast<int32_t>(moved->sampleHolder.loopEndPos)).to_equal(9 * kZoomMax);

		r.reopen(SampleMarker::LOOP_START, 0);
		r.tick(50);
		r.turn_select(1, 60);
		r.tick(60);
		expect(static_cast<int32_t>(inserted->sampleHolder.loopStartPos)).to_equal(5 * kZoomMax);
		expect(static_cast<int32_t>(inserted->sampleHolder.loopEndPos)).to_equal(8 * kZoomMax);
	});

	it("keeps the lock and the view with their range as a range before it is deleted, which moves it down", _ {
		Rig r;
		r.sample->filePath = "SAMPLES/A.WAV";
		r.range->sampleHolder.filePath = "SAMPLES/A.WAV";
		r.range->sampleHolder.startPos = 2 * kZoomMax;
		r.range->sampleHolder.endPos = 12 * kZoomMax;
		r.range->sampleHolder.loopStartPos = 4 * kZoomMax;
		r.range->sampleHolder.loopEndPos = 8 * kZoomMax;
		deluge::edits::recordRanges(*r.sound, 0); // the range set up here is the record's
		// A range below the edited one, so the edited one is the source's second.
		expect(deluge::gui::shell_host::host_ports().sound_writes->insert_range(r.slot(), 0, 0, 40, std::nullopt)).to_be_true();
		auto* below = static_cast<MultisampleRange*>(r.source->ranges.getElement(0));
		below->sampleHolder.filePath = "SAMPLES/A.WAV";
		below->sampleHolder.audioFile = r.sample;
		deluge::edits::recordRanges(*r.sound, 0);
		r.range = static_cast<MultisampleRange*>(r.source->ranges.getElement(1));
		// The edited range's remembered view and lock, in the store under its identity.
		deluge::ui::scenes::services::view_state().forget_unless(r.song.song->project.identity());
		deluge::ui::scenes::services::view_state().set_sample_view(
		    r.key(), {.scroll = 0, .zoom = kZoomMax / 2, .loop_locked = true});
		const uint64_t identity = r.range->identity();

		// Deleting the range below moves the edited one down into its slot, by move-assignment.
		expect(deluge::gui::shell_host::host_ports().sound_writes->delete_range(r.slot(), 0, 0, std::nullopt)).to_be_true();
		r.range = static_cast<MultisampleRange*>(r.source->ranges.getElement(0));
		expect(r.range->identity()).to_equal(identity);

		r.reopen(SampleMarker::LOOP_START, 0);
		r.tick(30);
		expect(static_cast<int32_t>(marker_scene().x_zoom())).to_equal(kZoomMax / 2);
		r.turn_select(1, 40);
		r.tick(40);
		// Still locked, at the remembered zoom: one detent is one half-width column, and the loop end keeps its length
		// from the start.
		expect(static_cast<int32_t>(r.range->sampleHolder.loopStartPos)).to_equal(4 * kZoomMax + kZoomMax / 2);
		expect(static_cast<int32_t>(r.range->sampleHolder.loopEndPos)).to_equal(8 * kZoomMax + kZoomMax / 2);
	});

	it("gives a cloned audio clip the original's scroll and zoom, as beenClonedFrom gives the clone's holder", _ {
		using deluge::ui::scenes::services::ViewKey;
		AudioRig r;
		deluge::gui::ui::wireShellClipCloneViews(); // what boot installs
		deluge::ui::scenes::services::view_state().forget_unless(r.f.song->project.identity());
		deluge::ui::scenes::services::view_state().set_sample_view(
		    ViewKey{.kind = ViewKey::Kind::AUDIO_CLIP, .id = r.f.clip->id()}, {.scroll = 3 * kZoomMax, .zoom = kZoomMax / 4});
		r.f.clip->sampleHolder.audioFile = nullptr; // the clone takes no sample: this example is about the view

		alignas(ModelStack) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, r.f.song, r.f.clip);
		expect(r.f.clip->clone(stack)).to_equal(Error::NONE);
		const auto* clone = static_cast<const AudioClip*>(stack->getTimelineCounter());
		expect(clone).not_().to_equal(r.f.clip);
		const std::optional<deluge::ui::scenes::services::SampleView> view =
		    deluge::ui::scenes::services::view_state().sample_view(ViewKey{.kind = ViewKey::Kind::AUDIO_CLIP, .id = clone->id()});
		expect(view.has_value()).to_be_true();
		if (view.has_value()) {
			expect(view->scroll).to_equal(3 * kZoomMax);
			expect(view->zoom).to_equal(kZoomMax / 4);
		}
		r.f.clip->sampleHolder.audioFile = r.sample;
	});

	it("reads the waveform's length again when the range's sample changes under it", _ {
		Rig r;
		r.open(SampleMarker::END);
		r.tick(0);
		Sample* half = make_sample();
		half->lengthInSamples = kSampleLength / 2;
		half->audioDataLengthBytes = kSampleLength / 2 * kBytesPerFrame;
		r.range->sampleHolder.audioFile = half;
		r.tick(10);
		r.turn_select(1, 20);
		r.tick(20);
		// The END marker clamps at the sample now on the range, not the one the editor opened on.
		expect(static_cast<int64_t>(r.range->sampleHolder.endPos)).to_equal(static_cast<int64_t>(kSampleLength / 2));
		r.range->sampleHolder.audioFile = r.sample;
	});

	it("moves a playing clip's marker through SetSetting alone without taking its voice off the sample", _ {
		// A clip-length drag moves the marker this way and then SetClipLength resumes the clip itself.
		AudioRig r;
		const uint8_t saved_playback_state = playbackHandler.playbackState;
		playbackHandler.playbackState = PLAYBACK_SWITCHED_ON | PLAYBACK_CLOCK_INTERNAL_ACTIVE;
		r.f.clip->activeIfNoSolo = true;
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		r.f.clip->resumePlayback(setupModelStackWithTimelineCounter(memory, r.f.song, r.f.clip), true);
		VoiceSample* const voice = r.f.clip->voiceSample;
		expect(voice).not_().to_be_null();
		voice->head().phase = deluge::dsp::UQ<24>::from_raw(0x5EED); // a re-seat takes the voice off the sample, which loses this

		deluge::edits::audioClipSettingFor(*r.f.clip, "endSamplePos",
		                                   deluge::serialization::Value::makeNumber(kSampleLength - 100));
		expect(r.recorded()).to_equal(r.played());
		expect(r.f.clip->voiceSample).to_equal(voice);
		expect(voice->phase().raw()).to_equal(0x5EEDU);

		r.f.clip->unassignVoiceSample(false);
		r.f.clip->activeIfNoSolo = false;
		playbackHandler.playbackState = saved_playback_state;
	});

	it("refuses a turn that would drive one marker into another, exactly as main does", _ {
		Rig r;
		// START at column 4, END at column 5 (`endPos - 1` floors there): one detent right would
		// land START on END's column, and main's "don't drive one marker into the other" loop
		// (`SampleMarkerEditor::selectEncoderAction`) refuses it outright.
		r.range->sampleHolder.startPos = 4 * kZoomMax;
		r.range->sampleHolder.endPos = 6 * kZoomMax;
		r.open(SampleMarker::START);
		r.tick(0);
		r.turn_select(1, 10);
		r.tick(10);
		expect(mf::markers_of(r.range->sampleHolder)).to_equal(frozen("refuse_into_end", "markers"));
		expect(static_cast<int32_t>(r.range->sampleHolder.startPos)).to_equal(4 * kZoomMax);
	});

	it("allows the same turn once the other marker is a column further away", _ {
		// The other half of the refusal above: without this, an implementation that simply never
		// moved START would pass the previous example.
		Rig r;
		r.range->sampleHolder.startPos = 4 * kZoomMax;
		r.range->sampleHolder.endPos = 8 * kZoomMax; // END now at column 7
		r.open(SampleMarker::START);
		r.tick(0);
		r.turn_select(1, 10);
		r.tick(10);
		expect(mf::markers_of(r.range->sampleHolder)).to_equal(frozen("allow_column_away", "markers"));
		expect(static_cast<int32_t>(r.range->sampleHolder.startPos)).to_equal(5 * kZoomMax);
	});

	it("clamps the END marker at the sample's length", _ {
		Rig r;
		r.range->sampleHolder.endPos = kSampleLength;
		r.open(SampleMarker::END);
		r.tick(0);
		r.turn_select(1, 10);
		r.tick(10);
		// `repeatMode` is ONCE and the sample is not reversed, so `shouldAllowExtraScrollRight` is
		// false and the clamp applies.
		expect(static_cast<int32_t>(r.range->sampleHolder.endPos)).to_equal(static_cast<int32_t>(kSampleLength));
	});

	// --- pads ---------------------------------------------------------------------------------

	it("moves the selected marker to a tapped empty column", _ {
		Rig r;
		r.open(SampleMarker::START);
		r.tick(0);
		r.pad(6, 3, true, 10);
		r.tick(10);
		expect(static_cast<int32_t>(r.range->sampleHolder.startPos)).to_equal(6 * kZoomMax);
	});

	it("selects a marker rather than moving one when its own column is tapped, and holds it", _ {
		Rig r;
		r.range->sampleHolder.startPos = 2 * kZoomMax;
		r.range->sampleHolder.endPos = 10 * kZoomMax;
		r.open(SampleMarker::START);
		r.tick(0);
		// Column 9 is END's (endPos - 1 floors there).
		r.pad(9, 3, true, 10);
		r.tick(10);
		expect(static_cast<int32_t>(marker_scene().marker_type())).to_equal(static_cast<int32_t>(SampleMarker::END));
		expect(marker_scene().holding_marker()).to_be_true();
		// Nothing moved.
		expect(static_cast<int32_t>(r.range->sampleHolder.startPos)).to_equal(2 * kZoomMax);
		expect(static_cast<int32_t>(r.range->sampleHolder.endPos)).to_equal(10 * kZoomMax);
		r.pad(9, 3, false, 20);
		r.tick(20);
		expect(marker_scene().holding_marker()).to_be_false();
	});

	it("refuses BACK and the mute column while a marker is held or a note auditions, and exits on them otherwise", _ {
		// `buttonAction`'s BACK arm and `padAction`'s mute arm exit only with no UI mode
		// (`SampleMarkerEditor::buttonAction` and `SampleMarkerEditor::padAction` in
		// `origin/main:src/deluge/gui/ui/sample_marker_editor.cpp`); a held marker and auditioning are UI modes.
		const auto on_stack = [](Rig& r) {
			for (const deluge::ui::shell::Scene* sc : r.shell.stack().scenes()) {
				if (sc->kind() == kMarkerSceneKind) {
					return true;
				}
			}
			return false;
		};
		{
			Rig r;
			r.range->sampleHolder.startPos = 2 * kZoomMax;
			r.open(SampleMarker::START);
			r.tick(0);
			r.pad(2, 3, true, 10); // hold START
			r.tick(10);
			r.shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_BUTTON, 7, 1, 255}, 20);
			r.tick(20);
			r.pad(kDisplayWidth, 0, true, 30);
			r.tick(30);
			expect(on_stack(r)).to_be_true();
			r.pad(2, 3, false, 40);
			r.tick(40);
			r.pad(kDisplayWidth, 0, false, 45);
			r.shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_BUTTON, 7, 1, 0}, 45);
			currentUIMode = UI_MODE_AUDITIONING;
			r.shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_BUTTON, 7, 1, 255}, 50);
			r.tick(50);
			expect(on_stack(r)).to_be_true();
			currentUIMode = UI_MODE_NONE;
			r.shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_BUTTON, 7, 1, 0}, 55);
			r.shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_BUTTON, 7, 1, 255}, 60);
			r.tick(60);
			expect(on_stack(r)).to_be_false();
		}
		{
			Rig r;
			r.open(SampleMarker::START);
			r.tick(0);
			r.pad(kDisplayWidth, 0, true, 10);
			r.tick(10);
			expect(on_stack(r)).to_be_false();
		}
	});

	it("neither zooms nor scrolls while a marker is held, and holds X_ENC only with no other mode", _ {
		// `horizontalEncoderAction`'s `zoomUIModes` and `buttonAction`'s X_ENC arm
		// (`origin/main:src/deluge/gui/ui/sample_marker_editor.cpp`).
		Rig r;
		r.range->sampleHolder.startPos = 2 * kZoomMax;
		r.open(SampleMarker::START);
		r.tick(0);
		r.pad(2, 3, true, 10); // hold START
		r.tick(10);
		r.turn_select(1, 15); // `SampleMarkerEditor::selectEncoderAction`'s guard: refused with a marker held
		r.tick(15);
		expect(static_cast<int32_t>(r.range->sampleHolder.startPos)).to_equal(2 * kZoomMax);
		r.x_enc_button(true, 20);
		r.tick(20);
		expect(marker_scene().holding_xenc()).to_be_false();
		r.turn_horizontal(1, 30);
		r.tick(30);
		expect(static_cast<int32_t>(marker_scene().x_zoom())).to_equal(kZoomMax);
		r.x_enc_button(false, 40);
		r.pad(2, 3, false, 40);
		r.tick(40);
		r.x_enc_button(true, 50);
		r.tick(50);
		expect(marker_scene().holding_xenc()).to_be_true();
		r.turn_horizontal(1, 60); // zoom in
		r.tick(60);
		expect(static_cast<int32_t>(marker_scene().x_zoom())).to_be_less_than(kZoomMax);
		const int32_t zoomed = static_cast<int32_t>(marker_scene().x_zoom());
		for (uint32_t t = 70; t <= 70 + 150; t += 50) { // the slide runs out (110 ms, drawn every 50 ms)
			r.tick(t);
		}
		expect(marker_scene().sliding()).to_be_false();
		r.pad(9, 3, true, 230); // refused with X_ENC held: nothing selected or moved
		r.tick(230);
		expect(marker_scene().holding_marker()).to_be_false();
		expect(static_cast<int32_t>(r.range->sampleHolder.startPos)).to_equal(2 * kZoomMax);
		r.pad(9, 3, false, 235);
		r.x_enc_button(false, 240);
		r.tick(240);
		currentUIMode = UI_MODE_AUDITIONING; // a turn scrolls while auditioning
		const int64_t scroll = r.view().has_value() ? r.view()->scroll : -1;
		r.turn_horizontal(1, 250);
		r.tick(250);
		currentUIMode = UI_MODE_NONE;
		expect(static_cast<int32_t>(marker_scene().x_zoom())).to_equal(zoomed);
		expect(r.view().has_value()).to_be_true();
		if (r.view().has_value()) {
			expect(r.view()->scroll).not_().to_equal(scroll);
		}
		// Zoomed in, with START held in view, a turn does not scroll.
		const int64_t s = r.view().has_value() ? r.view()->scroll : 0;
		const int32_t col = static_cast<int32_t>((2 * kZoomMax - s) / zoomed);
		to_be_at_least(expect(col), 0);
		expect(col).to_be_less_than(kDisplayWidth);
		r.pad(col, 3, true, 260);
		r.tick(260);
		expect(marker_scene().holding_marker()).to_be_true();
		r.turn_horizontal(1, 270);
		r.tick(270);
		expect(r.view().has_value()).to_be_true();
		if (r.view().has_value()) {
			expect(r.view()->scroll).to_equal(s);
		}
		r.pad(col, 3, false, 280);
	});

	it("slides a zoom over 110 ms from the old view to the new one, refusing every input while it slides", _ {
		// `WaveformBasicNavigator::zoom` and `PadLEDs::renderZoom`, drawn every 50 ms; under `UI_MODE_HORIZONTAL_ZOOM`
		// the select encoder (`selectEncoderAction`), the horizontal encoder (`zoomUIModes`), BACK and the mute column
		// (`!currentUIMode`), a pad press (`padAction`) and X_ENC (`buttonAction`) are all refused.
		Rig r;
		r.range->sampleHolder.startPos = 4 * kZoomMax;
		r.range->sampleHolder.endPos = 12 * kZoomMax;
		r.open(SampleMarker::START);
		r.tick(0);
		const deluge::ui::gfx::grid::PadGrid old = r.fake.grid().grid();
		r.x_enc_button(true, 10);
		r.tick(10);
		r.turn_horizontal(1, 20);
		r.tick(20);
		expect(marker_scene().sliding()).to_be_true();
		r.x_enc_button(false, 25);
		r.tick(25);
		r.turn_select(1, 30);
		r.turn_horizontal(1, 35);
		r.x_enc_button(true, 40); // held past the slide, and still never the editor's
		r.pad(9, 3, true, 45);
		r.pad(9, 3, false, 47);
		r.shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_BUTTON, 7, 1, 255}, 50); // BACK
		r.shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_BUTTON, 7, 1, 0}, 52);
		r.pad(kDisplayWidth, 3, true, 55);
		r.pad(kDisplayWidth, 3, false, 57);
		r.tick(60);
		expect(static_cast<int32_t>(r.range->sampleHolder.startPos)).to_equal(4 * kZoomMax);
		expect(static_cast<int32_t>(marker_scene().x_zoom())).to_equal(kZoomMax / 2);
		expect(marker_scene().holding_xenc()).to_be_false();
		expect(marker_scene().holding_marker()).to_be_false();
		expect(&r.shell.stack().input_top()).to_equal(&marker_scene());

		// Halfway (the step at 70 ms), neither view.
		r.tick(70);
		const deluge::ui::gfx::grid::PadGrid mid = r.fake.grid().grid();
		r.tick(120);
		expect(marker_scene().sliding()).to_be_true();
		// The first step at or past 110 ms ends it: the settled frame, with its marker.
		r.tick(170);
		expect(marker_scene().sliding()).to_be_false();
		// The settled frame re-arms the blink's whole period, which the slide held still.
		expect(marker_scene().next_timer()).to_equal(std::optional<uint32_t>{200});
		expect(marker_scene().holding_xenc()).to_be_false();
		r.x_enc_button(false, 175);
		const deluge::ui::gfx::grid::PadGrid settled = r.fake.grid().grid();
		bool from_is_old = marker_scene().zoom_slide().from.has_value();
		for (uint8_t y = 0; from_is_old && y < kDisplayHeight; y++) {
			for (uint8_t x = 0; x < kDisplayWidth; x++) {
				from_is_old = from_is_old && marker_scene().zoom_slide().from->at(x, y) == old.at(x, y);
			}
		}
		expect(from_is_old).to_be_true();
		bool mid_is_old = true;
		bool mid_is_settled = true;
		for (uint8_t y = 0; y < kDisplayHeight; y++) {
			for (uint8_t x = 0; x < kDisplayWidth; x++) {
				mid_is_old = mid_is_old && mid.at(x, y) == old.at(x, y);
				mid_is_settled = mid_is_settled && mid.at(x, y) == settled.at(x, y);
			}
		}
		expect(mid_is_old).to_be_false();
		expect(mid_is_settled).to_be_false();
		// START, at 4 * kZoomMax, is column 8 at half the zoom, and is drawn again.
		const int32_t col = static_cast<int32_t>((4 * kZoomMax - static_cast<int32_t>(marker_scene().x_scroll()))
		                                         / static_cast<int32_t>(marker_scene().x_zoom()));
		expect(settled.at(static_cast<uint8_t>(col), 0).g)
		    .to_be_greater_than(settled.at(static_cast<uint8_t>(col), 0).r);
		r.turn_select(1, 180);
		r.tick(180);
		expect(static_cast<int32_t>(r.range->sampleHolder.startPos)).not_().to_equal(4 * kZoomMax);
	});

	it("leaves no slide behind when it closes mid-slide, or when its waveform goes away", _ {
		// Legacy's `currentUIMode` is dropped on the way out of every UI; a slide left running would refuse every
		// input of the next visit, or of this one with nothing left to draw.
		{
		Rig r;
		r.open(SampleMarker::START);
		r.tick(0);
		r.x_enc_button(true, 10);
		r.turn_horizontal(1, 20);
		r.tick(20);
		expect(marker_scene().sliding()).to_be_true();
		marker_scene().on_exit();
		expect(marker_scene().sliding()).to_be_false();
		expect(marker_scene().holding_xenc()).to_be_false();
		expect(marker_scene().zoom_slide().active).to_be_false();
		r.x_enc_button(false, 30);
		}

		Rig q;
		bind::test::FakeWaveforms gone = host_fake(q.address());
		q.waveforms = &gone;
		q.open(SampleMarker::START);
		q.tick(0);
		q.x_enc_button(true, 10);
		q.turn_horizontal(1, 20);
		q.tick(20);
		expect(marker_scene().sliding()).to_be_true();
		gone.waveforms.clear(); // the file is gone from under the editor
		q.tick(80);
		expect(marker_scene().sliding()).to_be_false();
		q.x_enc_button(false, 90);
	});

	it("jumps with SHIFT to a shortcut's item, and stays on an empty cell, with a marker held, or auditioning", _ {
		// `SampleMarkerEditor::padAction`'s `soundEditor.potentialShortcutPadAction`.
		Rig r;
		r.range->sampleHolder.startPos = 2 * kZoomMax;
		r.open_through_menu();
		for (uint32_t t = 0; t <= 40; t += 10) {
			r.tick(t);
		}
		expect(static_cast<int>(r.top())).to_equal(static_cast<int>(kMarkerSceneKind));
		r.pad(2, 3, true, 50); // hold START
		r.tick(50);
		r.shift(true, 60);
		r.pad(8, 7, true, 70); // with START held: swallowed, as `potentialShortcutPadAction`'s mode gate does
		r.tick(70);
		r.pad(8, 7, false, 75);
		r.pad(2, 3, false, 75);
		r.tick(80);
		expect(static_cast<int>(r.top())).to_equal(static_cast<int>(kMarkerSceneKind));
		expect(static_cast<int32_t>(r.range->sampleHolder.loopStartPos)).to_equal(0);
		const SampleHolderForVoice& h = r.range->sampleHolder;
		const std::array<uint64_t, 4> before{h.startPos, h.endPos, h.loopStartPos, h.loopEndPos};
		r.pad(7, 6, true, 90); // an empty cell: the editor stays, and no marker moves
		r.tick(90);
		r.pad(7, 6, false, 95);
		r.tick(100);
		expect(static_cast<int>(r.top())).to_equal(static_cast<int>(kMarkerSceneKind));
		const std::array<uint64_t, 4> after{h.startPos, h.endPos, h.loopStartPos, h.loopEndPos};
		expect(after).to_equal(before);
		currentUIMode = UI_MODE_AUDITIONING;
		r.pad(8, 7, true, 110); // LPF frequency while auditioning: the marker's own press
		r.tick(110);
		r.pad(8, 7, false, 115);
		currentUIMode = UI_MODE_NONE;
		r.tick(120);
		expect(static_cast<int>(r.top())).to_equal(static_cast<int>(kMarkerSceneKind));
		r.pad(8, 7, true, 130); // LPF frequency: the menu, on its page, focused on it
		for (uint32_t t = 130; t <= 170; t += 10) {
			r.tick(t);
		}
		r.pad(8, 7, false, 175);
		r.shift(false, 175);
		r.tick(180);
		expect(static_cast<int>(r.top())).to_equal(static_cast<int>(SceneKind::FirstApp));
		expect(menu::focused_value(menu_scene().menu_context(), menu_scene().state())).to_equal(&menu::nodes::lpf_freq);
	});

	it("takes SHIFT + (0,7) and (0,6) over the automation view as its own presses, a marker held or not", _ {
		// `potentialShortcutPadAction`'s `ignoreAction`: with SHIFT and the automation view as the root, its
		// interpolation and pad-selection pads are no shortcut, so `padAction` goes on to the marker's own arms.
		Rig r;
		r.range->sampleHolder.startPos = 2 * kZoomMax;
		r.range->sampleHolder.endPos = 12 * kZoomMax;
		r.range->sampleHolder.loopStartPos = 5 * kZoomMax;
		r.open_through_menu(/*root_is_automation=*/true);
		for (uint32_t t = 0; t <= 40; t += 10) {
			r.tick(t);
		}
		expect(static_cast<int>(r.top())).to_equal(static_cast<int>(kMarkerSceneKind));
		r.shift(true, 50);
		r.pad(0, 7, true, 60); // START is selected and column 0 is empty: START moves there
		r.tick(60);
		r.pad(0, 7, false, 65);
		r.shift(false, 70);
		r.tick(70);
		expect(static_cast<int>(r.top())).to_equal(static_cast<int>(kMarkerSceneKind));
		expect(static_cast<int32_t>(r.range->sampleHolder.startPos)).to_equal(0);
		r.pad(5, 3, true, 80); // hold LOOP_START
		r.tick(80);
		expect(marker_scene().holding_marker()).to_be_true();
		r.shift(true, 90);
		r.pad(0, 6, true, 100); // START's column under the LOOP_START hold: the loop start goes
		r.tick(100);
		r.pad(0, 6, false, 105);
		r.pad(5, 3, false, 105);
		r.shift(false, 110);
		r.tick(110);
		expect(static_cast<int>(r.top())).to_equal(static_cast<int>(kMarkerSceneKind));
		expect(static_cast<int32_t>(r.range->sampleHolder.loopStartPos)).to_equal(0);
		expect(static_cast<int32_t>(marker_scene().marker_type())).to_equal(static_cast<int32_t>(SampleMarker::START));
	});

	it("jumps from SHIFT + (0,6) to its item when the root is not the automation view", _ {
		Rig r;
		r.open_through_menu();
		for (uint32_t t = 0; t <= 40; t += 10) {
			r.tick(t);
		}
		r.shift(true, 50);
		r.pad(0, 6, true, 60);
		for (uint32_t t = 60; t <= 100; t += 10) {
			r.tick(t);
		}
		r.pad(0, 6, false, 105);
		r.shift(false, 105);
		r.tick(110);
		expect(static_cast<int>(r.top())).to_equal(static_cast<int>(SceneKind::FirstApp));
		expect(menu::focused_value(menu_scene().menu_context(), menu_scene().state()))
		    .to_equal(&menu::nodes::sample0_interpolation);
	});

	it("jumps over the automation view to an item that is no param, as main's shortcut from outside the editor", _ {
		// `potentialShortcutPadAction` refuses a non-param item over the automation view only while the editor itself
		// is the current UI; from the marker editor it is not.
		expect(menu::is_automation_item(menu::nodes::polyphony)).to_be_false();
		Rig r;
		r.open_through_menu(/*root_is_automation=*/true);
		for (uint32_t t = 0; t <= 40; t += 10) {
			r.tick(t);
		}
		r.shift(true, 50);
		r.pad(7, 1, true, 60); // POLYPHONY
		for (uint32_t t = 60; t <= 100; t += 10) {
			r.tick(t);
		}
		r.pad(7, 1, false, 105);
		r.shift(false, 105);
		r.tick(110);
		expect(static_cast<int>(r.top())).to_equal(static_cast<int>(SceneKind::FirstApp));
		expect(menu::focused_value(menu_scene().menu_context(), menu_scene().state()))
		    .to_equal(&menu::nodes::polyphony);
	});

	it("hands a vertical turn to the instrument clip view under the editor, and keeps it with SHIFT or X_ENC held", _ {
		// `SampleMarkerEditor::verticalEncoderAction` (`origin/main:src/deluge/gui/ui/sample_marker_editor.cpp`).
		Rig r;
		spec::UiStackGuard ui_guard;
		spec::GlobalGuestGuard guest_guard;
		currentUIMode = UI_MODE_NONE;
		setRootUILowLevel(&instrumentClipRootView());
		(void)instrumentClipRootView().opened(); // the scene holds the clip, whose rows the turn scrolls
		expect(spec::open_shortcut_over(&instrumentClipRootView(), r.song.clip, 0, 7)).to_be_true();
		for (int32_t i = 0; i < 4; i++) {
			(void)shellHostUI.timerCallback();
		}
		expect(&shellHostUI.shell().stack().input_top()).to_equal(&marker_scene());
		const int32_t before = r.song.clip->yScroll;
		(void)shellHostUI.verticalEncoderAction(1);
		expect(r.song.clip->yScroll).not_().to_equal(before);
		const int32_t moved = r.song.clip->yScroll;
		// With SHIFT or X_ENC held the clip view would move or transpose the notes on screen; the editor keeps the
		// turn.
		NoteRow* row = r.song.clip->createNewNoteRowForYVisual(moved + 2, r.song.song);
		expect(row).not_().to_be_null();
		if (row == nullptr) {
			return;
		}
		{
			alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
			ModelStackWithTimelineCounter* stack = r.song.song->setupModelStackWithCurrentClip(memory);
			ModelStackWithNoteRow* with_row = r.song.clip->getNoteRowForYNote(row->y(), stack);
			(void)row->attemptNoteAdd(0, 24, 64, deluge::project::kProbabilityValueCount, row->getDefaultIterance(), 0, with_row);
		}
		r.song.song->persistentView.xScroll[NAVIGATION_CLIP] = 0;
		r.song.song->persistentView.xZoom[NAVIGATION_CLIP] = 48;
		const int32_t note_y = row->y();
		const int32_t colour = r.song.clip->colourOffset();
		{
			spec::ShiftHeld shift;
			(void)shellHostUI.verticalEncoderAction(1);
		}
		expect(r.song.clip->yScroll).to_equal(moved);
		expect(r.song.clip->colourOffset()).to_equal(colour); // the clip view would shift its colours
		expect(r.song.clip->getNoteRowForYNote(note_y)).not_().to_be_null();
		if (r.song.clip->getNoteRowForYNote(note_y) != nullptr) {
			expect(r.song.clip->getNoteRowForYNote(note_y)->hasNoNotes()).to_be_false();
		}
		const auto xy = deluge::hid::button::toXY(deluge::hid::button::X_ENC);
		Buttons::buttonStates[xy.x][xy.y] = true;
		(void)shellHostUI.verticalEncoderAction(1);
		Buttons::buttonStates[xy.x][xy.y] = false;
		NoteRow* still = r.song.clip->getNoteRowForYNote(note_y);
		expect(still).not_().to_be_null();
		if (still != nullptr) {
			expect(still->hasNoNotes()).to_be_false();
		}
	});

	it("draws the playhead on every row with the flash cursor Slow, flashes it Fast, and shows nothing Off", _ {
		// `graphicsRoutine` (`origin/main:src/deluge/gui/ui/sample_marker_editor.cpp`): `(pos - xScroll) / xZoom`, all
		// eight rows, through `PadLEDs::setTickSquares`.
		const uint8_t saved = PadLEDs::flashCursor;
		PadLEDs::flashCursor = FLASH_CURSOR_SLOW;
		Rig r;
		bind::test::FakeWaveforms playing = host_fake(r.address());
		r.waveforms = &playing;
		r.open(SampleMarker::END);
		r.tick(0);
		if (marker_scene().next_timer().has_value()) {
			expect(*marker_scene().next_timer()).to_be_greater_than(15);
		}
		// A voice that starts after a render is found by the timer, with no other event (`graphicsRoutine` runs every
		// pass).
		playing.waveforms[0].position = 7 * kZoomMax;
		expect(marker_scene().next_timer()).to_equal(std::optional<uint32_t>{15});
		r.tick(1);
		r.tick(20);
		const RGB tick = deluge::ui::widgets::grid::tick_colour(deluge::ui::widgets::grid::TickColour::Normal, RGB{});
		for (uint8_t y = 0; y < 8; y++) {
			expect(r.fake.grid().grid().at(7, y)).to_equal(tick);
		}
		// Fast: nothing painted; the PIC flashes each row's square when it moves (`setTickSquares`' fast arm), and
		// only then -- the square it is on was already handed over under Slow.
		PadLEDs::flashCursor = FLASH_CURSOR_FAST;
		size_t from = r.fake.flashes_sent.size();
		r.tick(40);
		expect(r.fake.grid().grid().at(7, 0)).not_().to_equal(tick);
		expect(r.fake.flashes_sent.size()).to_equal(from);
		playing.waveforms[0].position = 9 * kZoomMax;
		r.tick(60);
		size_t at_nine = 0;
		for (size_t i = from; i < r.fake.flashes_sent.size(); i++) {
			at_nine += r.fake.flashes_sent[i].x == 9 ? 1 : 0;
		}
		expect(at_nine).to_equal(size_t{8});
		expect(r.fake.grid().grid().at(9, 0)).not_().to_equal(tick);
		// Off: nothing, and nothing asked for.
		PadLEDs::flashCursor = FLASH_CURSOR_OFF;
		from = r.fake.flashes_sent.size();
		playing.waveforms[0].position = 11 * kZoomMax;
		r.tick(80);
		expect(r.fake.grid().grid().at(11, 0)).not_().to_equal(tick);
		expect(r.fake.flashes_sent.size()).to_equal(from);
		expect(marker_scene().next_timer()).not_().to_equal(std::optional<uint32_t>{15});
		// The voice ends under Slow: one more frame, which clears the playhead, and then no more.
		PadLEDs::flashCursor = FLASH_CURSOR_SLOW;
		playing.waveforms[0].position = 7 * kZoomMax;
		r.tick(100);
		r.tick(120);
		expect(r.fake.grid().grid().at(7, 0)).to_equal(tick);
		playing.waveforms[0].position.reset();
		expect(marker_scene().next_timer()).to_equal(std::optional<uint32_t>{15});
		r.tick(140);
		r.tick(160);
		expect(r.fake.grid().grid().at(7, 0)).not_().to_equal(tick);
		expect(marker_scene().next_timer()).not_().to_equal(std::optional<uint32_t>{15});
		PadLEDs::flashCursor = saved;
	});

	it("adds a loop start by holding START and tapping to its right", _ {
		Rig r;
		r.range->sampleHolder.startPos = 2 * kZoomMax;
		r.range->sampleHolder.endPos = 12 * kZoomMax;
		r.open(SampleMarker::START);
		r.tick(0);
		r.pad(2, 3, true, 10); // hold START (its column)
		r.tick(10);
		expect(marker_scene().holding_marker()).to_be_true();
		r.pad(6, 3, true, 20); // tap column 6
		r.tick(20);
		expect(static_cast<int32_t>(r.range->sampleHolder.loopStartPos)).to_equal(6 * kZoomMax);
		expect(static_cast<int32_t>(marker_scene().marker_type()))
		    .to_equal(static_cast<int32_t>(SampleMarker::LOOP_START));
	});

	it("refuses a tap and the held pad's release once a note auditions under the hold", _ {
		// `padAction` refuses a press unless `currentUIMode` is exactly AUDITIONING or HOLDING_SAMPLE_MARKER, and ends
		// the hold only under HOLDING_SAMPLE_MARKER exactly (`SampleMarkerEditor::padAction`'s press and release arms).
		// The hold assigns the mode in the same function, so an audition already sounding when the marker went down no
		// longer counts.
		Rig r;
		r.range->sampleHolder.startPos = 2 * kZoomMax;
		r.range->sampleHolder.endPos = 12 * kZoomMax;
		r.open(SampleMarker::START);
		r.tick(0);
		r.pad(2, 3, true, 10); // hold START
		r.tick(10);
		currentUIMode = UI_MODE_AUDITIONING; // a note auditioned under the hold
		r.pad(6, 3, true, 20);
		r.pad(6, 3, false, 25);
		r.pad(2, 3, false, 30); // the held pad's release, refused too
		r.tick(30);
		expect(static_cast<int32_t>(r.range->sampleHolder.loopStartPos)).to_equal(0);
		expect(marker_scene().holding_marker()).to_be_true();
		currentUIMode = UI_MODE_NONE;
	});

	it("takes a tap and the held pad's release under an audition that was already sounding when the hold began", _ {
		Rig q;
		q.range->sampleHolder.startPos = 2 * kZoomMax;
		q.range->sampleHolder.endPos = 12 * kZoomMax;
		q.open(SampleMarker::START);
		q.tick(0);
		currentUIMode = UI_MODE_AUDITIONING; // already sounding when START goes down
		q.pad(2, 3, true, 10);
		q.tick(10);
		q.pad(6, 3, true, 20);
		q.tick(20);
		expect(static_cast<int32_t>(q.range->sampleHolder.loopStartPos)).to_equal(6 * kZoomMax);
		q.pad(6, 3, false, 25);
		q.pad(2, 3, false, 30);
		q.tick(30);
		expect(marker_scene().holding_marker()).to_be_false();
		currentUIMode = UI_MODE_NONE;
	});

	it("pops LOCK and then FREE as the loop lock toggles, and FREE as a loop marker is removed", _ {
		// `loopLock` / `loopUnlock` (`displayPopup("LOCK")` / `("FREE")`) on the lock toggle and on every removal.
		Rig r;
		r.range->sampleHolder.startPos = 2 * kZoomMax;
		r.range->sampleHolder.endPos = 12 * kZoomMax;
		r.range->sampleHolder.loopStartPos = 4 * kZoomMax;
		r.range->sampleHolder.loopEndPos = 8 * kZoomMax;
		r.open(SampleMarker::LOOP_START);
		r.tick(0);
		DirectEvents d;
		(void)d.pad(4, 3, true); // hold LOOP_START
		const std::vector<uint16_t> lock = popups_of(d.pad(7, 3, true)); // tap LOOP_END
		expect(lock).to_equal(std::vector<uint16_t>{popup_id(deluge::l10n::String::STRING_FOR_LOOP_LOCKED)});
		(void)d.pad(7, 3, false);
		const std::vector<uint16_t> free = popups_of(d.pad(7, 3, true));
		expect(free).to_equal(std::vector<uint16_t>{popup_id(deluge::l10n::String::STRING_FOR_LOOP_FREE)});
		(void)d.pad(7, 3, false);
		(void)d.pad(4, 3, false);
	});

	it("pops FREE as held START removes the loop start", _ {
		Rig r;
		r.range->sampleHolder.startPos = 2 * kZoomMax;
		r.range->sampleHolder.endPos = 12 * kZoomMax;
		r.range->sampleHolder.loopStartPos = 4 * kZoomMax;
		r.open(SampleMarker::START);
		r.tick(0);
		DirectEvents d;
		(void)d.pad(2, 3, true); // hold START
		const std::vector<uint16_t> p = popups_of(d.pad(4, 3, true)); // tap LOOP_START
		expect(p).to_equal(std::vector<uint16_t>{popup_id(deluge::l10n::String::STRING_FOR_LOOP_FREE)});
		expect(static_cast<int32_t>(r.range->sampleHolder.loopStartPos)).to_equal(0);
	});

	it("pops FREE as held END removes the loop end", _ {
		Rig r;
		r.range->sampleHolder.startPos = 2 * kZoomMax;
		r.range->sampleHolder.endPos = 12 * kZoomMax;
		r.range->sampleHolder.loopStartPos = 4 * kZoomMax;
		r.range->sampleHolder.loopEndPos = 8 * kZoomMax;
		r.open(SampleMarker::END);
		r.tick(0);
		DirectEvents d;
		(void)d.pad(11, 3, true); // hold END
		const std::vector<uint16_t> p = popups_of(d.pad(7, 3, true)); // tap LOOP_END
		expect(p).to_equal(std::vector<uint16_t>{popup_id(deluge::l10n::String::STRING_FOR_LOOP_FREE)});
		expect(static_cast<int32_t>(r.range->sampleHolder.loopEndPos)).to_equal(0);
	});

	it("pops FREE as held LOOP_START removes itself by tapping START", _ {
		Rig r;
		r.range->sampleHolder.startPos = 2 * kZoomMax;
		r.range->sampleHolder.endPos = 12 * kZoomMax;
		r.range->sampleHolder.loopStartPos = 4 * kZoomMax;
		r.open(SampleMarker::LOOP_START);
		r.tick(0);
		DirectEvents d;
		(void)d.pad(4, 3, true); // hold LOOP_START
		const std::vector<uint16_t> p = popups_of(d.pad(2, 3, true)); // tap START
		expect(p).to_equal(std::vector<uint16_t>{popup_id(deluge::l10n::String::STRING_FOR_LOOP_FREE)});
		expect(static_cast<int32_t>(r.range->sampleHolder.loopStartPos)).to_equal(0);
	});

	it("pops FREE as held LOOP_END removes itself by tapping END", _ {
		Rig r;
		r.range->sampleHolder.startPos = 2 * kZoomMax;
		r.range->sampleHolder.endPos = 12 * kZoomMax;
		r.range->sampleHolder.loopStartPos = 4 * kZoomMax;
		r.range->sampleHolder.loopEndPos = 8 * kZoomMax;
		r.open(SampleMarker::LOOP_END);
		r.tick(0);
		DirectEvents d;
		(void)d.pad(7, 3, true); // hold LOOP_END
		const std::vector<uint16_t> p = popups_of(d.pad(11, 3, true)); // tap END
		expect(p).to_equal(std::vector<uint16_t>{popup_id(deluge::l10n::String::STRING_FOR_LOOP_FREE)});
		expect(static_cast<int32_t>(r.range->sampleHolder.loopEndPos)).to_equal(0);
	});

	it("halves and doubles a locked loop with SHIFT and the horizontal encoder without a LOCK or FREE popup", _ {
		// The shift arm writes `loopLocked` itself (`horizontalEncoderAction`), never through `loopLock`/`loopUnlock`.
		Rig r;
		r.range->sampleHolder.startPos = 2 * kZoomMax;
		r.range->sampleHolder.endPos = 12 * kZoomMax;
		r.range->sampleHolder.loopStartPos = 4 * kZoomMax;
		r.range->sampleHolder.loopEndPos = 8 * kZoomMax;
		r.range->sampleHolder.loopLocked = true;
		r.open(SampleMarker::LOOP_START);
		r.tick(0);
		DirectEvents d;
		const std::vector<uint16_t> halved = popups_of(d.horizontal(-1, /*shift=*/true));
		expect(halved).to_equal(std::vector<uint16_t>{popup_id(deluge::l10n::String::STRING_FOR_LOOP_HALVED)});
		const std::vector<uint16_t> doubled = popups_of(d.horizontal(1, /*shift=*/true));
		expect(doubled).to_equal(std::vector<uint16_t>{popup_id(deluge::l10n::String::STRING_FOR_LOOP_DOUBLED)});
		expect(r.view().has_value()).to_be_true();
		if (r.view().has_value()) {
			expect(r.view()->loop_locked).to_be_true();
		}
		// ...and none is left queued for the next pad press to file.
		expect(popups_of(d.pad(13, 3, true)).empty()).to_be_true();
		(void)d.pad(13, 3, false);
	});

	it("swallows SHIFT + a main pad while a marker is held, as potentialShortcutPadAction does", _ {
		Rig r;
		r.range->sampleHolder.startPos = 2 * kZoomMax;
		r.range->sampleHolder.endPos = 12 * kZoomMax;
		r.open(SampleMarker::START);
		r.tick(0);
		DirectEvents d;
		(void)d.pad(2, 3, true); // hold START
		const deluge::ui::shell::Result r1 = d.pad(8, 7, true, /*shift=*/true);
		expect(r1.handled).to_be_true();
		expect(static_cast<int32_t>(r.range->sampleHolder.loopStartPos)).to_equal(0);
		expect(marker_scene().holding_marker()).to_be_true();
		const deluge::ui::shell::Result r2 = d.pad(6, 3, true, /*shift=*/true);
		expect(r2.handled).to_be_true();
		expect(static_cast<int32_t>(r.range->sampleHolder.loopStartPos)).to_equal(0);
	});

	it("greys at once over the keyboard screen and fades in elsewhere", _ {
		// `SampleMarkerEditor::opened`: `if (getRootUI() == &keyboardScreen) PadLEDs::skipGreyoutFade()`.
		Rig r;
		r.open(SampleMarker::START);
		expect(marker_scene().greyout_changes_instantly()).to_be_false();
		MenuContext c = r.ctx();
		c.root_is_keyboard = true;
		marker_scene().open(c);
		expect(marker_scene().greyout_changes_instantly()).to_be_true();
	});

	it("removes the loop start by holding it and tapping START", _ {
		Rig r;
		r.range->sampleHolder.startPos = 2 * kZoomMax;
		r.range->sampleHolder.endPos = 12 * kZoomMax;
		r.range->sampleHolder.loopStartPos = 6 * kZoomMax;
		r.open(SampleMarker::LOOP_START);
		r.tick(0);
		r.pad(6, 3, true, 10); // hold LOOP_START
		r.tick(10);
		r.pad(2, 3, true, 20); // tap START
		r.tick(20);
		expect(static_cast<int32_t>(r.range->sampleHolder.loopStartPos)).to_equal(0);
		expect(static_cast<int32_t>(marker_scene().marker_type())).to_equal(static_cast<int32_t>(SampleMarker::START));
	});

	// --- the blink ----------------------------------------------------------------------------

	it("asks for a tick every blink period while the selected marker is on screen", _ {
		Rig r;
		r.open(SampleMarker::START);
		r.tick(0);
		expect(marker_scene().next_timer().has_value()).to_be_true();
		expect(static_cast<int32_t>(marker_scene().next_timer().value_or(0)))
		    .to_equal(static_cast<int32_t>(marker::kBlinkPhaseMs));
		expect(static_cast<int32_t>(marker_scene().blink_phase())).to_equal(0);

		r.tick(marker::kBlinkPhaseMs);
		expect(static_cast<int32_t>(marker_scene().blink_phase())).to_equal(1);
		r.tick(2 * marker::kBlinkPhaseMs);
		expect(static_cast<int32_t>(marker_scene().blink_phase())).to_equal(2);
		r.tick(4 * marker::kBlinkPhaseMs);
		expect(static_cast<int32_t>(marker_scene().blink_phase())).to_equal(0);
	});

	it("asks for no tick at all when the selected marker is scrolled off screen", _ {
		// `SampleMarkerEditor::timerCallback`'s early return
		// (`origin/main:src/deluge/gui/ui/sample_marker_editor.cpp`). The witness is the TIMER, not the phase: a scene
		// that kept asking would keep the whole shell awake for a blink nobody can see.
		Rig r;
		r.range->sampleHolder.startPos = 0;
		r.range->sampleHolder.endPos = kSampleLength;
		// A remembered view zoomed right in, a long way to the right of the START marker: at zoom
		// 1024 and scroll 100000, START (sample 0) is at column -98.
		r.remembered = {.scroll = 100000, .zoom = 1024};
		r.open(SampleMarker::START);
		r.tick(0);
		expect(static_cast<int32_t>(marker_scene().x_scroll())).to_equal(100000);
		expect(marker_scene().next_timer().has_value()).to_be_false();

		// ...and the phase stays put across a tick that would otherwise have advanced it.
		r.tick(marker::kBlinkPhaseMs * 3);
		expect(static_cast<int32_t>(marker_scene().blink_phase())).to_equal(0);
	});

	it("paints the blink: phases 0, 1 and 2 alike, the selected marker gone on phase 3", _ {
		// The visible half of the blink, and the half `SampleMarkerEditor::timerCallback`
		// disagrees with `renderMainPads` about -- see `marker_scene.h`. Phases 0 and 2 must look the
		// same as each other; 1 and 3 must each look different from them and from one another.
		Rig r;
		r.range->sampleHolder.startPos = 4 * kZoomMax;
		r.range->sampleHolder.endPos = 12 * kZoomMax;
		r.open(SampleMarker::START);
		r.tick(0);
		const std::string phase0 = r.fake.state();

		r.tick(marker::kBlinkPhaseMs);
		expect(static_cast<int32_t>(marker_scene().blink_phase())).to_equal(1);
		const std::string phase1 = r.fake.state();

		r.tick(2 * marker::kBlinkPhaseMs);
		expect(static_cast<int32_t>(marker_scene().blink_phase())).to_equal(2);
		const std::string phase2 = r.fake.state();

		r.tick(3 * marker::kBlinkPhaseMs);
		expect(static_cast<int32_t>(marker_scene().blink_phase())).to_equal(3);
		const std::string phase3 = r.fake.state();

		expect(phase0).to_equal(phase2); // phases 0 and 2 both draw normally
		// **Phase 1 is indistinguishable from phase 0 here, and that is legacy's behaviour, not a missing arm.** Phase
		// 1 floods the selected column with the marker colour
		// (`renderMarkerInCol(x, image, markerType, 0, kDisplayHeight, false)`, in
		// `SampleMarkerEditor::timerCallback`); a column with exactly one marker on it is *already* a full-height
		// undimmed bar, because `renderColumn`'s one-marker case takes `yStart = kDisplayHeight / 2` and mirrors it and
		// the selected marker is never dimmed. The flood only shows when the selected marker is SHARING its column,
		// which no legal marker layout on this fixture does.
		expect(phase0).to_equal(phase1);
		expect(phase0).not_().to_equal(phase3); // phase 3 removes the selected marker
		expect(phase1).not_().to_equal(phase3);

		// Phase 3 leaves the END marker (which is not the selected one) exactly where phase 0 had
		// it: only the SELECTED marker is suppressed.
		expect(phase3.find("pad 11 0 ") != std::string::npos)
		    .to_equal(phase0.find("pad 11 0 ") != std::string::npos);
	});

	// --- the OLED ---------------------------------------------------------------------------

	it("draws the marker's own title, and the loop-lock badge only when the loop is locked", _ {
		Rig r;
		r.range->sampleHolder.startPos = 3 * kZoomMax;
		r.open(SampleMarker::START);
		r.tick(0);
		const std::string unlocked = r.oled();

		r.range->sampleHolder.loopStartPos = 5 * kZoomMax;
		r.range->sampleHolder.loopEndPos = 9 * kZoomMax;
		r.range->sampleHolder.loopLocked = true;
		r.open(SampleMarker::LOOP_START);
		r.tick(10);
		const std::string locked = r.oled();
		expect(unlocked).not_().to_equal(locked);
	});

	it("mirrors each marker of a reversed sample onto its partner", _ {
		using deluge::ui::scenes::marker::mirrored;
		expect(std::to_underlying(mirrored(SampleMarker::START))).to_equal(std::to_underlying(SampleMarker::END));
		expect(std::to_underlying(mirrored(SampleMarker::END))).to_equal(std::to_underlying(SampleMarker::START));
		expect(std::to_underlying(mirrored(SampleMarker::LOOP_START)))
		    .to_equal(std::to_underlying(SampleMarker::LOOP_END));
		expect(std::to_underlying(mirrored(SampleMarker::LOOP_END)))
		    .to_equal(std::to_underlying(SampleMarker::LOOP_START));
	});

	it("labels a reversed sample's START marker 'End point', as reverseRemap does", _ {
		Rig r;
		r.range->sampleHolder.startPos = 3 * kZoomMax;
		r.open(SampleMarker::START);
		r.tick(0);
		const std::string forwards = r.oled();

		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			deluge::test::set(r.sound->writeRecord().state(), "osc1/reversed", "1");
		}
		r.open(SampleMarker::START);
		r.tick(10);
		const std::string reversed = r.oled();
		expect(forwards).not_().to_equal(reversed);

		// ...and it is the same picture the END marker draws forwards, which is the actual claim.
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			deluge::test::set(r.sound->writeRecord().state(), "osc1/reversed", "0");
		}
		r.range->sampleHolder.endPos = 3 * kZoomMax;
		r.open(SampleMarker::END);
		r.tick(20);
		expect(reversed).to_equal(r.oled());
	});

	// --- against main's editor ---------------------------------------------------------------
	//
	// Every example below runs a gesture through the shell into `MarkerScene` and compares what it
	// leaves with what main's `SampleMarkerEditor` left after the same gesture on the same fixture.
	//
	// **Uncovered, and deliberately so.** Main's `SampleMarkerEditor::renderSidebar` has no
	// counterpart -- the scene does not port the sidebar (see the class docstring) -- and neither does
	// `verticalEncoderAction`, which falls through to the UI beneath. The audition-column and
	// mute-column arms of `padAction` reach `instrumentClipView` and `exitUI()`, neither of which this
	// layer performs.

	it("draws the same pads as SampleMarkerEditor::renderMainPads, four markers apart", _ {
		Rig r;
		r.range->sampleHolder.startPos = 2 * kZoomMax;
		r.range->sampleHolder.loopStartPos = 6 * kZoomMax;
		r.range->sampleHolder.loopEndPos = 10 * kZoomMax;
		r.range->sampleHolder.endPos = 14 * kZoomMax;
		r.open(SampleMarker::LOOP_START);
		r.tick(0);
		// Main's `renderMainPads` draws the waveform underneath its `renderColumn` and `renderMarkerInCol`, so this
		// compares the blend rather than the overlay on black.
		expect_pads_match(self, r, "marker_four_apart_0");
	});

	it("stacks a shared column the same way SampleMarkerEditor::renderColumn does", _ {
		// All four markers land on column 4: START floors `pos / zoom`, the two end-ish markers floor
		// `(pos - 1) / zoom`, so 4z, 4z+1, 4z+2 and 4z+3 are one column between them. This is the
		// stacking arithmetic -- `numMarkers`, `baseIncrement`/`selectedIncrement`, and the mirror
		// about the middle row -- which a column with one marker on it cannot exercise at all.
		Rig r;
		r.range->sampleHolder.startPos = 4 * kZoomMax;
		r.range->sampleHolder.loopStartPos = 4 * kZoomMax + 1;
		r.range->sampleHolder.loopEndPos = 4 * kZoomMax + 2;
		r.range->sampleHolder.endPos = 4 * kZoomMax + 3;
		r.open(SampleMarker::LOOP_END);
		r.tick(0);
		expect_pads_match(self, r, "marker_shared_column_0");
	});

	it("gives the selected marker the wider slice when three share a column, as main does", _ {
		// `numMarkers == 3` is the ONE case where `baseIncrement` (1) and `selectedIncrement` (2)
		// differ (`SampleMarkerEditor::renderColumn`); with two or four sharing they are equal and
		// swapping them changes nothing. Without this example a port that swapped the two passes.
		Rig r;
		r.range->sampleHolder.startPos = 4 * kZoomMax;
		r.range->sampleHolder.loopStartPos = 4 * kZoomMax + 1;
		r.range->sampleHolder.loopEndPos = 4 * kZoomMax + 2;
		r.range->sampleHolder.endPos = 12 * kZoomMax;
		r.open(SampleMarker::LOOP_START);
		r.tick(0);
		expect_pads_match(self, r, "marker_three_share_0");
	});

	it("suppresses the same markers as renderMainPads does at every blink phase", _ {
		// The suppression mask is `blinkPhase >= 1` and the phase-1 flood is `blinkPhase == 1`
		// (`SampleMarkerEditor::renderMainPads`). With the selected marker SHARING a column the two
		// are distinguishable, which is exactly what the port-only blink example above says a
		// one-marker column cannot show.
		Rig r;
		r.range->sampleHolder.startPos = 4 * kZoomMax;
		r.range->sampleHolder.loopStartPos = 4 * kZoomMax + 1;
		r.range->sampleHolder.loopEndPos = 9 * kZoomMax;
		r.range->sampleHolder.endPos = 13 * kZoomMax;
		r.open(SampleMarker::LOOP_START);
		for (int32_t phase = 0; phase < 4; phase++) {
			r.tick(static_cast<uint32_t>(phase) * marker::kBlinkPhaseMs);
			expect(static_cast<int32_t>(marker_scene().blink_phase())).to_equal(phase);
			// **Phase 2 is the documented divergence, and this is where it is measured rather than
			// merely asserted.** Main renders the blink two ways: `timerCallback` draws phases 0 and 2
			// normally, while `renderMainPads` suppresses whenever `blinkPhase >= 1`. The scene follows
			// `timerCallback` on purpose (`marker_scene.h`), so at phase 2 it must match `renderMainPads`'
			// PHASE-0 image and must not match its phase-2 image. Both halves are asserted, so a port that
			// quietly started following `renderMainPads` would fail here.
			expect_pads_match(self, r, "marker_suppress_" + std::to_string(phase == 2 ? 0 : phase));
			if (phase == 2) {
				const std::optional<spec::OraclePads> suppressed = spec::OracleFiles::pads("marker_suppress_2");
				expect(suppressed.has_value()).to_be_true();
				expect(pad_diff(r, suppressed).count).to_be_greater_than(0);
			}
		}
	});

	it("moves the marker to the column main's padAction moves it to", _ {
		Rig r;
		r.open(SampleMarker::START);
		r.tick(0);
		r.pad(6, 3, true, 10);
		r.tick(10);
		expect(mf::markers_of(r.range->sampleHolder)).to_equal(frozen("pad_move", "markers"));
		expect(static_cast<int32_t>(r.range->sampleHolder.startPos)).to_equal(6 * kZoomMax);
	});

	it("selects the marker main's padAction selects, and holds it the same way", _ {
		Rig r;
		r.range->sampleHolder.startPos = 2 * kZoomMax;
		r.range->sampleHolder.endPos = 10 * kZoomMax;
		r.open(SampleMarker::START);
		r.tick(0);
		r.pad(9, 3, true, 10); // column 9 is END's
		r.tick(10);
		const SampleMarker ported = marker_scene().marker_type();
		const bool ported_holding = marker_scene().holding_marker();
		expect(static_cast<int64_t>(ported)).to_equal(frozen_number("pad_select", "marker"));
		expect(static_cast<int32_t>(ported)).to_equal(static_cast<int32_t>(SampleMarker::END));
		// Main's `UI_MODE_HOLDING_SAMPLE_MARKER` is what the scene's `holding_marker()` replaces.
		expect(int64_t{ported_holding ? 1 : 0}).to_equal(frozen_number("pad_select", "holding"));
		expect(ported_holding).to_be_true();
	});

	it("adds the loop start where main's hold-and-tap adds it", _ {
		Rig r;
		r.range->sampleHolder.startPos = 2 * kZoomMax;
		r.range->sampleHolder.endPos = 12 * kZoomMax;
		r.open(SampleMarker::START);
		r.tick(0);
		r.pad(2, 3, true, 10); // hold START's own column
		r.tick(10);
		r.pad(6, 3, true, 20); // tap column 6
		r.tick(20);
		const SampleMarker ported_marker = marker_scene().marker_type();
		expect(mf::markers_of(r.range->sampleHolder)).to_equal(frozen("add_loop_start", "markers"));
		expect(static_cast<int64_t>(ported_marker)).to_equal(frozen_number("add_loop_start", "marker"));
		expect(static_cast<int32_t>(ported_marker)).to_equal(static_cast<int32_t>(SampleMarker::LOOP_START));
	});

	it("removes the loop start where main's hold-and-tap removes it", _ {
		Rig r;
		r.range->sampleHolder.startPos = 2 * kZoomMax;
		r.range->sampleHolder.endPos = 12 * kZoomMax;
		r.range->sampleHolder.loopStartPos = 6 * kZoomMax;
		r.open(SampleMarker::LOOP_START);
		r.tick(0);
		r.pad(6, 3, true, 10); // hold LOOP_START
		r.tick(10);
		r.pad(2, 3, true, 20); // tap START
		r.tick(20);
		const SampleMarker ported_marker = marker_scene().marker_type();
		expect(mf::markers_of(r.range->sampleHolder)).to_equal(frozen("remove_loop_start", "markers"));
		expect(static_cast<int32_t>(r.range->sampleHolder.loopStartPos)).to_equal(0);
		expect(static_cast<int64_t>(ported_marker)).to_equal(frozen_number("remove_loop_start", "marker"));
		expect(static_cast<int32_t>(ported_marker)).to_equal(static_cast<int32_t>(SampleMarker::START));
	});

	it("removes the loop end where main's hold-and-tap removes it", _ {
		// The LOOP_END arm of `SampleMarkerEditor::padAction`, which the LOOP_START one above does
		// not reach: a different marker held, a different column tapped, and a different write.
		Rig r;
		r.range->sampleHolder.startPos = 2 * kZoomMax;
		r.range->sampleHolder.endPos = 12 * kZoomMax;
		r.range->sampleHolder.loopStartPos = 4 * kZoomMax;
		r.range->sampleHolder.loopEndPos = 8 * kZoomMax;
		r.open(SampleMarker::LOOP_END);
		r.tick(0);
		r.pad(7, 3, true, 10); // hold LOOP_END (`(pos - 1) / zoom` floors to 7)
		r.tick(10);
		r.pad(11, 3, true, 20); // tap END's own column
		r.tick(20);
		const SampleMarker ported_marker = marker_scene().marker_type();
		expect(mf::markers_of(r.range->sampleHolder)).to_equal(frozen("remove_loop_end", "markers"));
		expect(static_cast<int32_t>(r.range->sampleHolder.loopEndPos)).to_equal(0);
		expect(static_cast<int64_t>(ported_marker)).to_equal(frozen_number("remove_loop_end", "marker"));
		expect(static_cast<int32_t>(ported_marker)).to_equal(static_cast<int32_t>(SampleMarker::END));
	});

	it("toggles the loop lock where main's hold-and-tap toggles it", _ {
		// `markerHeld == LOOP_START && markerPressed == LOOP_END` (`SampleMarkerEditor::padAction`).
		Rig r;
		r.range->sampleHolder.startPos = 2 * kZoomMax;
		r.range->sampleHolder.endPos = 12 * kZoomMax;
		r.range->sampleHolder.loopStartPos = 4 * kZoomMax;
		r.range->sampleHolder.loopEndPos = 8 * kZoomMax;
		r.open(SampleMarker::LOOP_START);
		r.tick(0);
		r.pad(4, 3, true, 10); // hold LOOP_START
		r.tick(10);
		r.pad(7, 3, true, 20); // tap LOOP_END
		r.tick(20);
		const bool ported_locked = r.view().has_value() && r.view()->loop_locked;
		expect(int64_t{ported_locked ? 1 : 0}).to_equal(frozen_number("lock", "locked"));
		expect(ported_locked).to_be_true();
	});

	it("zooms to the same scroll and zoom main's horizontalEncoderAction reaches", _ {
		// Main zooms only while the horizontal encoder's BUTTON is held
		// (`UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON`, `SampleMarkerEditor::horizontalEncoderAction`), and
		// the port is driven through that gate rather than around it. `QuietAudio` (`support/card_access.h`) keeps
		// the audio routine from running inside the example.
		spec::QuietAudio quiet;
		Rig r;
		r.range->sampleHolder.startPos = 4 * kZoomMax;
		r.range->sampleHolder.endPos = 12 * kZoomMax;
		r.open(SampleMarker::START);
		r.tick(0);
		r.x_enc_button(true, 10);
		r.tick(10);
		r.turn_horizontal(1, 20);
		r.tick(20);
		const int32_t ported_zoom = static_cast<int32_t>(marker_scene().x_zoom());
		const int32_t ported_scroll = static_cast<int32_t>(marker_scene().x_scroll());
		const deluge::ui::widgets::grid::ZoomTransition slide = marker_scene().zoom_slide();
		// A second detent while the first slides.
		r.turn_horizontal(1, 30);
		r.tick(30);
		const int32_t ported_second = static_cast<int32_t>(marker_scene().x_zoom());
		const bool ported_second_refused_by_slide = marker_scene().sliding();

		expect(std::vector<std::string>{std::to_string(ported_scroll), std::to_string(ported_zoom)})
		    .to_equal(frozen("zoom", "view"));
		// ...and it really did zoom, so a port that refused the turn could not pass this.
		expect(ported_zoom).to_equal(kZoomMax / 2);
		// The slide main hands `PadLEDs::renderZoom`: its pin square, step and direction, and the new view's bare
		// waveform (`renderFullScreen` into `imageStore[0]`, the old image going to the other half).
		const std::vector<std::string> main_slide = frozen("zoom", "slide");
		expect(main_slide.size()).to_equal(size_t{3});
		if (main_slide.size() == 3) {
			expect(std::to_string(slide.params.pin_square_from)).to_equal(main_slide[0]);
			expect(std::to_string(slide.params.pin_square_to)).to_equal(main_slide[0]);
			expect(std::to_string(slide.params.magnitude)).to_equal(main_slide[1]);
			expect(std::string{slide.params.new_zoom < slide.params.old_zoom ? "1" : "0"}).to_equal(main_slide[2]);
		}
		expect(slide.params.pin_square_from).not_().to_equal(0); // a pin of 0 would match a port that forgot it
		// Main's frozen new-view image is blank: at this zoom each column is one cluster, which main's scan reads from
		// the frames (`origin/main:src/deluge/gui/waveform/waveform_renderer.cpp` `WaveformRenderer::findPeaksPerCol`'s
		// two-cluster arm), and the fixture has none. Ours answers from the sample's peak index, so its new view holds
		// the waveform. Both halves are pinned: main's blank image, and ours lit.
		const std::optional<spec::OraclePads> main_to = spec::OracleFiles::pads("marker_zoom_to");
		expect(main_to.has_value()).to_be_true();
		expect(slide.to.has_value()).to_be_true();
		int32_t main_lit = 0;
		int32_t ours_lit = 0;
		for (uint8_t y = 0; main_to && slide.to && y < kDisplayHeight; y++) {
			for (uint8_t x = 0; x < kDisplayWidth; x++) {
				main_lit += (*main_to)[y][x] == RGB{} ? 0 : 1;
				ours_lit += slide.to->at(x, y) == RGB{} ? 0 : 1;
			}
		}
		expect(main_lit).to_equal(0);
		expect(ours_lit).to_be_greater_than(0);

		// A successful zoom leaves main's `currentUIMode == UI_MODE_HORIZONTAL_ZOOM` until the slide finishes, and
		// `horizontalEncoderAction`'s `isUIModeWithinRange(zoomUIModes)` gate refuses the next detent; the port's
		// slide refuses it the same way: the row's second value is that mode as main's second detent found it, and the
		// port's is its slide still running. Nothing ran main's slide to completion, so a detent after it is the port's
		// alone ("slides a zoom ...").
		expect(std::vector<std::string>{std::to_string(ported_second), ported_second_refused_by_slide ? "1" : "0"})
		    .to_equal(frozen("zoom", "second"));
	});

	it("scrolls to the same position main's horizontalEncoderAction scrolls to", _ {
		// The same entry point's OTHER arm: no button held, so `waveformBasicNavigator.scroll`.
		Rig r;
		r.range->sampleHolder.startPos = 0;
		r.range->sampleHolder.endPos = kSampleLength;
		r.remembered = {.scroll = 8 * (kZoomMax / 4), .zoom = kZoomMax / 4};
		r.open(SampleMarker::START);
		r.tick(0);
		r.turn_horizontal(1, 10);
		r.tick(10);
		const int32_t ported_scroll = static_cast<int32_t>(marker_scene().x_scroll());
		expect(int64_t{ported_scroll}).to_equal(frozen_number("scroll", "scroll"));
		expect(ported_scroll).to_equal(9 * (kZoomMax / 4));
	});

	it("draws the same OLED page as SampleMarkerEditor::renderOLED", _ {
		Rig r;
		r.range->sampleHolder.startPos = 3 * kZoomMax;
		r.range->sampleHolder.endPos = 12 * kZoomMax;
		r.open(SampleMarker::START);
		r.tick(0);
		// The full 128x48 panel, title rows included: `OLED_MAIN_TOPMOST_PIXEL` is 5 and main offsets its own drawing
		// by it, so the faceplate rows are blank on both sides and there is nothing to normalise away.
		expect(r.oled()).to_equal(spec::OracleFiles::pixels("marker_start"));
	});

	it("draws the same OLED page for a locked loop, badge and all", _ {
		// The loop-lock badge and the position readout's other units -- `renderOLED`'s arms the
		// START page never reaches.
		Rig r;
		r.range->sampleHolder.startPos = 0;
		r.range->sampleHolder.endPos = 14 * kZoomMax;
		r.range->sampleHolder.loopStartPos = 5 * kZoomMax;
		r.range->sampleHolder.loopEndPos = 9 * kZoomMax;
		r.range->sampleHolder.loopLocked = true;
		r.open(SampleMarker::LOOP_END);
		r.tick(0);
		expect(r.oled()).to_equal(spec::OracleFiles::pixels("marker_loop_locked"));
	});

	it("labels a reversed sample's marker the same way reverseRemap does", _ {
		// `reverseRemap` (`origin/main:src/deluge/gui/ui/sample_marker_editor.cpp`) is read by BOTH renderers; with the
		// sample reversed, START must draw main's "End point" page.
		Rig r;
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			deluge::test::set(r.sound->writeRecord().state(), "osc1/reversed", "1");
		}
		r.range->sampleHolder.startPos = 3 * kZoomMax;
		r.range->sampleHolder.endPos = 12 * kZoomMax;
		r.open(SampleMarker::START);
		r.tick(0);
		expect(r.oled()).to_equal(spec::OracleFiles::pixels("marker_reversed"));
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			deluge::test::set(r.sound->writeRecord().state(), "osc1/reversed", "0");
		}
	});

	// --- the fixed quirks ----------------------------------------------------------------------

	it("Q23: maps a file past 2^31 frames' markers to their own columns, in 64 bits", _ {
		Rig r;
		bind::test::FakeWaveforms long_file = host_fake(r.address(), kLongLength);
		r.waveforms = &long_file;
		r.range->sampleHolder.startPos = (uint64_t{1} << 31) + 7;
		r.range->sampleHolder.endPos = (uint64_t{1} << 32) + 5;
		r.remembered = {.scroll = int64_t{1} << 31, .zoom = int64_t{1} << 20};
		r.open(SampleMarker::START);
		r.tick(0);
		expect(marker_scene().x_scroll()).to_equal(int64_t{1} << 31);
		expect(marker_scene().x_zoom()).to_equal(int64_t{1} << 20);
		expect(pin_of(SampleMarker::START).column).to_equal(std::optional<int64_t>{0});            // floor(7 / 2^20)
		expect(pin_of(SampleMarker::END).column).to_equal(std::optional<int64_t>{2048});           // floor((2^31 + 4) / 2^20)
		expect(pin_of(SampleMarker::START).position).to_equal(static_cast<int64_t>((uint64_t{1} << 31) + 7));
	});

	it("Q23: writes an end marker pressed past 2^31 frames at its own position", _ {
		Rig r;
		bind::test::FakeWaveforms long_file = host_fake(r.address(), kLongLength);
		r.waveforms = &long_file;
		bind::test::RecordingSoundWrites recording;
		r.range->sampleHolder.startPos = (uint64_t{1} << 31) + 7;
		r.range->sampleHolder.endPos = (uint64_t{1} << 32) + 5;
		r.remembered = {.scroll = int64_t{1} << 31, .zoom = int64_t{1} << 20};
		r.open(SampleMarker::END, &recording);
		r.tick(0);
		r.pad(15, 3, true, 10);
		r.pad(15, 3, false, 12);
		r.tick(20);
		expect(recording.calls.size()).to_equal(size_t{1});
		if (!recording.calls.empty() && !recording.calls[0].ranges.empty()) {
			expect(recording.calls[0].ranges[0].zone.end).to_equal((uint64_t{1} << 31) + 16 * (uint64_t{1} << 20));
		}
	});

	it("Q23: clamps a loop end written past what the record stores to UINT32_MAX", _ {
		Rig r;
		bind::test::FakeWaveforms long_file = host_fake(r.address(), kLongLength);
		r.waveforms = &long_file;
		bind::test::RecordingSoundWrites recording;
		constexpr int64_t kZoom = int64_t{1} << 20;
		constexpr int64_t kScroll = (int64_t{1} << 32) + 3 - 4 * kZoom; // column 3 ends at 2^32 + 3
		r.range->sampleHolder.startPos = (uint64_t{1} << 31) + 7;
		r.range->sampleHolder.endPos = (uint64_t{1} << 32) + 5;
		r.range->sampleHolder.loopEndPos = static_cast<uint32_t>(kScroll + 3 * kZoom); // column 2
		r.remembered = {.scroll = kScroll, .zoom = kZoom};
		r.open(SampleMarker::LOOP_END, &recording);
		r.tick(0);
		expect(pin_of(SampleMarker::LOOP_END).column).to_equal(std::optional<int64_t>{2});
		r.turn_select(1, 10);
		r.tick(10);
		expect(recording.calls.size()).to_equal(size_t{1});
		if (!recording.calls.empty() && !recording.calls[0].ranges.empty()) {
			expect(recording.calls[0].ranges[0].zone.loop_end).to_equal(std::numeric_limits<uint32_t>::max());
		}
	});

	it("Q23: asks for an audio clip's start written past 2^31 frames as INT32_MAX", _ {
		AudioRig r;
		bind::test::FakeWaveforms long_file = host_fake(r.address(), kLongLength);
		r.waveforms = &long_file;
		bind::test::RecordingClipWrites clip_writes;
		constexpr int64_t kZoom = int64_t{1} << 20;
		r.f.clip->setSampleStartPos((uint64_t{1} << 31) - kZoom + 9); // column 2047 at a scroll of 9
		services::view_state().forget_unless(r.f.song->project.identity());
		services::view_state().set_sample_view(
		    {.kind = services::ViewKey::Kind::AUDIO_CLIP, .id = deluge::project::ClipAddress{r.f.clip->id()}.clip_id},
		    {.scroll = 9, .zoom = kZoom});
		r.open(SampleMarker::START, &clip_writes);
		r.tick(0);
		expect(marker_scene().x_scroll()).to_equal(int64_t{9});
		expect(marker_scene().x_zoom()).to_equal(kZoom);
		r.turn_select(1, 10); // to 9 + 2048 * 2^20 = 2^31 + 9
		r.tick(10);
		expect(clip_writes.calls.size()).to_equal(size_t{1});
		if (!clip_writes.calls.empty()) {
			expect(clip_writes.calls[0].path).to_equal(std::string{"startSamplePos"});
			expect(clip_writes.calls[0].value).to_equal(int64_t{std::numeric_limits<int32_t>::max()});
		}
	});

	it("Q23: shows a start past 2^31 frames as its own sample count", _ {
		Rig r;
		bind::test::FakeWaveforms long_file = host_fake(r.address(), kLongLength);
		r.waveforms = &long_file;
		r.range->sampleHolder.startPos = (uint64_t{1} << 31) + 7;
		r.range->sampleHolder.endPos = (uint64_t{1} << 32) + 5;
		r.remembered = {.scroll = int64_t{1} << 31, .zoom = int64_t{1} << 20};
		r.open(SampleMarker::START);
		r.tick(0);
		deluge::ui::test::Rig48 reference;
		deluge::ui::widgets::oled::title(reference.frame, "Start point");
		deluge::ui::widgets::oled::sample_position(
		    reference.frame,
		    deluge::ui::gfx::oled::Rect{1, reference.frame.style.title_height + 5, reference.frame.bounds().w - 1,
		                            2 * deluge::ui::widgets::oled::kSamplePositionLineGap},
		    2147483655, 44100);
		expect(r.oled()).to_equal(reference.pbm());
	});

	it("Q25: refuses a locked loop's move or doubling whose end would pass UINT32_MAX", _ {
		Rig r;
		bind::test::FakeWaveforms long_file = host_fake(r.address(), kLongLength);
		r.waveforms = &long_file;
		bind::test::RecordingSoundWrites recording;
		constexpr uint32_t kLoopStart = std::numeric_limits<uint32_t>::max() - 99; // 2^32 - 100
		constexpr uint32_t kLoopEnd = std::numeric_limits<uint32_t>::max() - 9;    // 2^32 - 10
		r.range->sampleHolder.startPos = (uint64_t{1} << 32) - 1000;
		r.range->sampleHolder.endPos = kLongLength;
		r.range->sampleHolder.loopStartPos = kLoopStart;
		r.range->sampleHolder.loopEndPos = kLoopEnd;
		r.range->sampleHolder.loopLocked = true;
		// 64 frames a column, the loop start 40 frames into column 0 and its end in column 2.
		r.remembered = {.scroll = int64_t{kLoopStart} - 40, .zoom = 64};
		r.open(SampleMarker::LOOP_START, &recording);
		r.tick(0);
		expect(pin_of(SampleMarker::LOOP_START).column).to_equal(std::optional<int64_t>{0});
		expect(pin_of(SampleMarker::LOOP_END).column).to_equal(std::optional<int64_t>{2});
		r.turn_select(1, 10); // to 2^32 - 76, whose locked end would be 2^32 + 14
		r.tick(10);
		expect(recording.calls.size()).to_equal(size_t{1});
		for (const bind::test::RecordingSoundWrites::Call& call : recording.calls) {
			if (!call.ranges.empty()) {
				expect(call.ranges[0].zone.loop_start).to_equal(kLoopStart);
				expect(call.ranges[0].zone.loop_end).to_equal(kLoopEnd);
			}
		}
		DirectEvents d;
		const std::vector<uint16_t> doubled = popups_of(d.horizontal(1, /*shift=*/true));
		expect(doubled).to_equal(std::vector<uint16_t>{popup_id(deluge::l10n::String::STRING_FOR_LOOP_TOO_LONG)});
	});

	it("Q26: pins a zoom's slide by the 64-bit scroll difference", _ {
		const auto pin_after = [](int64_t scroll, int64_t zoom, int32_t turn) {
			Rig r;
			bind::test::FakeWaveforms long_file = host_fake(r.address(), kLongLength);
			r.waveforms = &long_file;
			r.range->sampleHolder.startPos = (uint64_t{1} << 31) + 7;
			r.range->sampleHolder.endPos = (uint64_t{1} << 32) + 5;
			r.remembered = {.scroll = scroll, .zoom = zoom};
			r.open(SampleMarker::START);
			r.tick(0);
			r.x_enc_button(true, 10);
			r.tick(10);
			r.turn_horizontal(turn, 20);
			r.tick(20);
			const int64_t new_scroll = marker_scene().x_scroll();
			const int64_t new_zoom = marker_scene().x_zoom();
			r.x_enc_button(false, 30);
			const int64_t expected = ((scroll - new_scroll) << 16) / (new_zoom - zoom);
			return std::pair{int64_t{marker_scene().zoom_slide().params.pin_square_from}, expected};
		};
		// In, at 2^31 + 2^24 and 2^20 frames a column.
		const auto [in_pin, in_expected] = pin_after((int64_t{1} << 31) + (int64_t{1} << 24), int64_t{1} << 20, 1);
		expect(in_pin).to_equal(in_expected);
		// Out, from 2^32 at 2^28 to the whole file at 2^29: the scroll moves by 2^32, past what 32 bits hold.
		const auto [out_pin, out_expected] = pin_after(int64_t{1} << 32, int64_t{1} << 28, -1);
		expect(out_expected).to_equal(int64_t{1} << 20);
		expect(out_pin).to_equal(out_expected);
	});

	it("Q32: draws its first frame at the scale of its next: the range is the index's, not the reads'", _ {
		Counted counted;
		Rig r;
		r.waveforms = &counted;
		r.open(SampleMarker::START);
		r.tick(0);
		const deluge::ui::gfx::grid::PadGrid first = r.fake.grid().grid();
		r.tick(200); // the blink's next phase draws again
		expect(counted.reads).to_equal(2);
		expect(main_pads_differ(first, r.fake.grid().grid())).to_equal(0);
	});

	it("Q28: draws again while a column is pending, and fills it in", _ {
		Rig r;
		bind::test::FakeWaveforms pending = host_fake(r.address());
		pending.waveforms[0].pending.set(3);
		pending.waveforms[0].pending_reads = 1;
		r.waveforms = &pending;
		r.open(SampleMarker::START);
		r.tick(0);
		expect(pending.reads.size()).to_equal(size_t{1});
		for (uint8_t y = 0; y < kDisplayHeight; y++) {
			expect(r.fake.grid().grid().at(3, y)).to_equal(RGB{});
		}
		expect(r.shell.next_wake()).to_equal(std::optional<uint32_t>{services::kPeakRetryPollMs});
		r.tick(services::kPeakRetryPollMs);
		expect(pending.reads.size()).to_equal(size_t{2});
		int32_t lit = 0;
		for (uint8_t y = 0; y < kDisplayHeight; y++) {
			lit += r.fake.grid().grid().at(3, y) == RGB{} ? 0 : 1;
		}
		expect(lit).to_be_greater_than(0);
		expect(r.shell.next_wake().has_value()).to_be_true();
		if (r.shell.next_wake().has_value()) {
			expect(*r.shell.next_wake()).to_be_greater_than(2 * services::kPeakRetryPollMs);
		}
	});

	it("Q29: draws a re-entry's first frame from the peaks the sample's index keeps", _ {
		Rig r;
		r.open(SampleMarker::START);
		r.tick(0);
		const deluge::ui::gfx::grid::PadGrid last = r.fake.grid().grid();
		r.reopen(SampleMarker::START, 0);
		r.tick(300);
		expect(main_pads_differ(last, r.fake.grid().grid())).to_equal(0);
	});

	// --- what the surfaces show ----------------------------------------------------------------

	it("presents the selected marker's name, the loop lock, its position and the sample's rate", _ {
		Rig r;
		r.range->sampleHolder.startPos = 2 * kZoomMax;
		r.range->sampleHolder.loopStartPos = 6 * kZoomMax;
		r.range->sampleHolder.loopEndPos = 10 * kZoomMax;
		r.range->sampleHolder.endPos = 14 * kZoomMax;
		r.open(SampleMarker::LOOP_START);
		r.tick(0);
		const bind::WaveformInfo info = *deluge::gui::shell_host::host_ports().waveforms->info(r.address());
		const deluge::ui::views::oled::MarkerPosition d = marker_scene().present_position(info);
		expect(d.label).to_equal(std::string_view{"Loop start"});
		expect(d.loop_locked).to_be_false();
		expect(d.position).to_equal(static_cast<uint64_t>(6 * kZoomMax));
		expect(d.sample_rate).to_equal(44100u);
	});

	it("presents a locked loop's lock, and a reversed sample's START under its mirror's name", _ {
		Rig r;
		r.range->sampleHolder.loopStartPos = 5 * kZoomMax;
		r.range->sampleHolder.loopEndPos = 9 * kZoomMax;
		r.range->sampleHolder.loopLocked = true;
		r.open(SampleMarker::LOOP_END);
		r.tick(0);
		const bind::WaveformInfo info = *deluge::gui::shell_host::host_ports().waveforms->info(r.address());
		const deluge::ui::views::oled::MarkerPosition locked = marker_scene().present_position(info);
		expect(locked.label).to_equal(std::string_view{"Loop end"});
		expect(locked.loop_locked).to_be_true();
		expect(locked.position).to_equal(static_cast<uint64_t>(9 * kZoomMax));

		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			deluge::test::set(r.sound->writeRecord().state(), "osc1/reversed", "1");
		}
		r.open(SampleMarker::START);
		r.tick(10);
		expect(marker_scene().present_position(info).label).to_equal(std::string_view{"End point"});
	});

	it("presents the waveform's peaks in the main columns only", _ {
		Rig r;
		r.open(SampleMarker::START);
		r.tick(0);
		deluge::ui::scenes::services::WaveformFrame wf{.read = deluge::ui::views::waveform::PeakRead::all_past_end(),
		                                               .centre = 0,
		                                               .span = 1 << 24};
		for (int32_t c = 0; c < deluge::ui::views::waveform::kColumns; c++) {
			wf.read.set(c, deluge::ui::views::waveform::ColumnRead::of({.min = -(1 << 22), .max = 1 << 22}));
		}
		const auto cols = marker_scene().present_waveform(wf, 4);
		expect(cols[3].valid).to_be_true();
		expect(cols[3].max24).to_be_greater_than(0);
		expect(cols[3].min24).to_be_less_than(0);
		expect(cols[4].valid).to_be_false();
	});

	it("presents each column's markers, their colours and the blink's phase", _ {
		Rig r;
		r.range->sampleHolder.startPos = 2 * kZoomMax;
		r.range->sampleHolder.loopStartPos = 6 * kZoomMax;
		r.range->sampleHolder.loopEndPos = 10 * kZoomMax;
		r.range->sampleHolder.endPos = 14 * kZoomMax;
		r.open(SampleMarker::LOOP_START);
		r.tick(0);
		const deluge::ui::views::grid::MarkerOverlay d = marker_scene().present_overlay(marker_scene().pins(), 16);
		std::array<uint32_t, 16> active{};
		active[2] = 0b0001;
		active[6] = 0b0010;
		active[9] = 0b0100;
		active[13] = 0b1000;
		expect(d.active).to_equal(active);
		expect(d.selected).to_equal(1);
		expect(d.suppress).to_equal(0u);
		expect(d.flood).to_equal(-1);
		expect(d.colours[0]).to_equal(deluge::gui::colours::green);
		expect(d.colours[3]).to_equal(deluge::gui::colours::red);
		r.tick(marker::kBlinkPhaseMs);
		expect(marker_scene().present_overlay(marker_scene().pins(), 16).flood).to_equal(6);
		r.tick(3 * marker::kBlinkPhaseMs);
		expect(marker_scene().present_overlay(marker_scene().pins(), 16).suppress).to_equal(0b0010u);
	});

	it("presents a reversed sample's markers in their mirrors' colours", _ {
		Rig r;
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			deluge::test::set(r.sound->writeRecord().state(), "osc1/reversed", "1");
		}
		r.open(SampleMarker::START);
		r.tick(0);
		const deluge::ui::views::grid::MarkerOverlay d = marker_scene().present_overlay(marker_scene().pins(), 16);
		// `reverseRemap`: START draws as END, LOOP_START as LOOP_END, and the other way round.
		expect(d.colours[0]).to_equal(deluge::gui::colours::red);
		expect(d.colours[1]).to_equal(deluge::gui::colours::magenta);
		expect(d.colours[2]).to_equal(deluge::gui::colours::cyan);
		expect(d.colours[3]).to_equal(deluge::gui::colours::green);
		expect(d.selected).to_equal(0);
	});

	it("presents the playhead's column on every row, painted with the flash cursor Slow", _ {
		const uint8_t saved = PadLEDs::flashCursor;
		PadLEDs::flashCursor = FLASH_CURSOR_SLOW;
		Rig r;
		r.open(SampleMarker::END);
		r.tick(0);
		const deluge::ui::views::grid::Playhead d = marker_scene().present_playhead(16, 7 * kZoomMax);
		expect(d.paint).to_be_true();
		expect(d.flash).to_be_true();
		expect(d.fast).to_be_false();
		expect(d.muted).to_equal(deluge::gui::colours::black);
		for (const deluge::ui::widgets::grid::TickSquare& t : d.per_row) {
			expect(static_cast<int32_t>(t.col)).to_equal(7);
		}
		PadLEDs::flashCursor = FLASH_CURSOR_OFF;
		const deluge::ui::views::grid::Playhead off = marker_scene().present_playhead(16, 7 * kZoomMax);
		expect(off.paint).to_be_false();
		expect(off.flash).to_be_false();
		PadLEDs::flashCursor = saved;
	});

	// --- goldens ------------------------------------------------------------------------------

	it("draws the start point on a 48-row panel", _ {
			Rig r;
			r.range->sampleHolder.startPos = 3 * kZoomMax;
			r.open(SampleMarker::START);
			r.tick(0);
			expect_golden(self, "ui/scenes/marker_start_48.pbm", r.fake.pbm(0));
		});
	it("draws the start point on a 64-row panel", _ {
			Rig r64{board_64(), profile_64()};
			r64.range->sampleHolder.startPos = 3 * kZoomMax;
			r64.open(SampleMarker::START);
			r64.tick(0);
			expect_golden(self, "ui/scenes/marker_start_64.pbm", r64.fake.pbm(0));
		});
		it("draws a locked loop end, badge and all, on a 48-row panel", _ {
			Rig r;
			r.range->sampleHolder.startPos = 0;
			r.range->sampleHolder.loopStartPos = 5 * kZoomMax;
			r.range->sampleHolder.loopEndPos = 9 * kZoomMax;
			r.range->sampleHolder.loopLocked = true;
			r.open(SampleMarker::LOOP_END);
			r.tick(0);
			expect_golden(self, "ui/scenes/marker_loop_locked_48.pbm", r.fake.pbm(0));
		});
		it("draws a locked loop end, badge and all, on a 64-row panel", _ {
			Rig r64{board_64(), profile_64()};
			r64.range->sampleHolder.startPos = 0;
			r64.range->sampleHolder.loopStartPos = 5 * kZoomMax;
			r64.range->sampleHolder.loopEndPos = 9 * kZoomMax;
			r64.range->sampleHolder.loopLocked = true;
			r64.open(SampleMarker::LOOP_END);
			r64.tick(0);
			expect_golden(self, "ui/scenes/marker_loop_locked_64.pbm", r64.fake.pbm(0));
		});

	it("draws the waveform and every marker on the pads", _ {
		Rig r;
		r.range->sampleHolder.startPos = 2 * kZoomMax;
		r.range->sampleHolder.loopStartPos = 6 * kZoomMax;
		r.range->sampleHolder.loopEndPos = 10 * kZoomMax;
		r.range->sampleHolder.endPos = 14 * kZoomMax;
		r.open(SampleMarker::LOOP_START);
		r.tick(0);
		expect_golden(self, "ui/scenes/marker_pads.state", r.fake.state());
	});
});

describe marker_scene_reference_rows("marker_scene: the reference rows", $ {
	it("parses marker_scene.tsv clean and asks every row of it", _ {
		spec::OracleTable& t = spec::OracleTable::named("marker_scene");
		expect(t.problems().size()).to_equal(size_t{0});
		expect(t.size()).to_equal(size_t{20});
		expect(t.unasked()).to_equal(std::string{});
	});

	it("reads every pad image and panel frozen beside it", _ {
		expect(spec::OracleFiles::unread("marker_")).to_equal(std::string{});
	});
});
// clang-format on
DELUGE_SPEC(marker_scene_spec, marker_scene_spec_body, marker_scene_reference_rows)
