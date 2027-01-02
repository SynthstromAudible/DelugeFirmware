/// @file
/// @brief `SlicerScene` -- the port of `Slicer` -- driven through a real `Shell` over
///        `uitest::FakeSurfaceSet`, against a real `Sample`.
///
/// @par The sample fixture, and why it never touches the card
///
/// Identical in shape and reason to `marker_scene_spec.cpp`'s (`support/slicer_scene_fixtures.h`):
/// every display column of the fixture's sample is answered from its seeded peak index, so no I/O happens.
///
/// @par What is NOT covered here, and why
///
///   * **`Slicer::graphicsRoutine`, the playhead.** Its only interesting
///     branch needs a sound's voice pool to report a live voice, which needs a running
///     `AudioEngine`; `support/song_fixture.h` builds a `Song` by direct construction and never
///     calls `AudioEngine::init()`, so the only branch a spec can reach is "no voices, no tick
///     square", which asserts nothing. The scene does not port it -- see `slicer_scene.h`.
///   * **`Slicer::redraw`**, which is empty: a 7SEG-only hook with no body.
///   * **`Slicer::padAction`'s "do slice" branch** -- the voice walk, which is
///     `graphicsRoutine`'s walk again, needs a live voice for the same reason and is unreachable for
///     the same reason. A sound's voices (`Sound::voicePool()`, `processing/sound/sound.h`) come
///     only from `AudioEngine`'s voice pool, and nothing
///     in a spec process boots one. The *arithmetic* it feeds is ported as
///     `SlicerScene::add_slice_at`, which the examples drive; only the source of the number is uncovered.
///   * **The slice body, `SliceCore::do_slice` (`model/instrument/slice_core.cpp`).** It reads the sound it
///     slices, recolours the clip view and ends the slice in the sample browser -- `gui/` globals
///     `src/ui/scenes/**` may never name, and a card read. So the commit's *body* is behind
///     `SliceOps::commit` and the spec drives a fake; what IS checked is everything around it: the snapshot, the gate,
///     the dispatch and the release.
///
/// @note The spec may include `gui/`; the library may not. Same rule `marker_scene_spec.cpp` runs under.

#include "base/notify/notice_queue.h"
#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "fake_slice_ops.h"
#include "fakes.h"
#include "libdeluge/board.h"
#include "ports/host_ports.h"
#include "ports/shell_slice_ops.h"
#include "ports/waveforms.h"
#include "project/device_settings.h"
#include "storage/flash_storage.h"
#include "ui/scenes/bind/ports/error_code.h"
#include "ui/scenes/bind/ports/waveforms.h"
#include "ui/scenes/browser/browser_kind.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/slicing/slicer_scene.h"

#include "model/sample/sample.h"
#include "storage/cluster/cluster.h"

#include "support/fake_ports.h"
#include "support/slicer_scene_fixtures.h"

// NOT `support/card_access.h`; the omission is deliberate. Nothing here drives a listing, and the
// card-touching half of `SliceCore::do_slice` is behind `SliceOps::commit`, whose fake performs no
// I/O. `SdRoot` would assert a card touch that does not happen, as `QuietAudio` would a hold on the
// audio routine nothing here needs.

#include "support/mocks/fake_surfaces.h"
#include "support/printers/color_printer.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "board_layout.hpp"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/waveforms.h"
#include <span>
#include <utility>

#include "support/popup_capture.h"

#include "cppspec.hpp"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"

import deluge.ui.gfx.grid.pad_grid;
import deluge.base.containers.fixed_vector;
import deluge.ui.widgets.core.input;
import deluge.ui.widgets.core.style;
import deluge.ui.widgets.grid.columns;
import deluge.ui.shell.profile;
import deluge.ui.shell.profiles.deluge;
import deluge.ui.shell.scene;
import deluge.ui.shell.shell;

using deluge::ui::gfx::Color;

using namespace deluge::ui::scenes;
using deluge::ui::scenes::slicing::kSlicerSceneKind;
using deluge::ui::scenes::slicing::Mode;
using deluge::ui::scenes::slicing::slicer_scene;
using deluge::ui::scenes::slicing::SlicerScene;
using deluge::ui::shell::BoardProfile;
using deluge::ui::shell::SceneId;
using deluge::ui::shell::SceneKind;
using deluge::ui::shell::Shell;
using deluge::ui::shell::ShellConfig;
namespace sf = deluge::ui::scenes::spec::slicer_fx;
using sf::FakeOps;
using sf::kNumClusters;
using sf::kSampleLength;
using sf::Rig;
using sf::seed_port;

namespace {

// --- the second geometry ----------------------------------------------------------------------

/// @brief A 128x64 single-panel board, so the same scene can be recorded at the other shipped panel
///        geometry. Main's own `renderOLED` draws at a compile-time 48 rows, so the 64-row coverage is a
///        golden, exactly as `marker_scene_spec`'s is.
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

/// @brief Where the port's main pads first differ from a reference pad image, and how many differ.
///
/// Main columns only. Main's `renderMainPads` never writes the two sidebar columns and `Slicer` has no
/// `renderSidebar` at all, so the sidebar has no counterpart to compare -- exactly
/// `marker_scene_spec`'s situation. A missing image differs everywhere.
struct PadDiff {
	int32_t count = 0;
	int32_t first_x = -1;
	int32_t first_y = -1;
};

} // namespace

// clang-format off
describe slicer_scene_spec_body("scenes/slicer SlicerScene", $ {

	// --- composition --------------------------------------------------------------------------

	it("draws the main pads only, leaving the sidebar to the view beneath", _ {
		// `Slicer` overrides `renderMainPads` but not `renderSidebar`, nor `getGreyoutColsAndRows`.
		const deluge::ui::shell::Scene& s = slicer_scene();
		expect(s.pad_regions()).to_equal(deluge::ui::shell::PadRegions::Main);
		expect(static_cast<uint64_t>(s.greyout_mask().cols)).to_equal(uint64_t{0});
		expect(static_cast<uint64_t>(s.greyout_mask().rows)).to_equal(uint64_t{0});
	});

	// --- opening ------------------------------------------------------------------------------

	// --- the OLED page, against main ---------------------------------------------------------

	// --- the select encoder, against main ----------------------------------------------------

	// --- the horizontal encoder, against main ------------------------------------------------

	// --- the vertical encoder, against main --------------------------------------------------

	// --- the pads, against main --------------------------------------------------------------

	it("keeps its waveform when reopened on the same sample, as legacy's navigator does", _ {
		// Legacy's slicer reads `waveformBasicNavigator`, which nothing resets between two opens on the same file, so
		// the second open draws the first open's peaks. Ours reads the sample's peak index, which outlives both opens.
		Rig r;
		r.open();
		r.tick(0);
		const deluge::ui::gfx::grid::PadGrid first = r.fake.grid().grid();

		r.shell.stack().pop(SceneKind::Null);
		r.open();
		r.tick(10);

		int32_t differ = 0;
		for (int32_t x = 0; x < kDisplayWidth; x++) {
			for (int32_t y = 0; y < kDisplayHeight; y++) {
				const auto at = [&](const deluge::ui::gfx::grid::PadGrid& g) {
					return g.at(static_cast<uint8_t>(x), static_cast<uint8_t>(y));
				};
				differ += at(first) == at(r.fake.grid().grid()) ? 0 : 1;
			}
		}
		expect(differ).to_equal(0);
	});

	it("opens on the file the host bound: the sample's identity and its path", _ {
		// The host takes the preview drum's file here, as the browser's held-preview door does; the open a card load
		// binds needs the loader, which a spec process does not run, and is checked in the sample-claim scenario's
		// slicer legs (`tests/integration/scenarios/sample_claim_scenario.cpp`).
		Rig r;
		slicer_scene().open(std::nullopt);
		r.open();
		const std::optional<deluge::ui::scenes::slicing::SliceFile>& file = slicer_scene().file();
		expect(file.has_value()).to_be_true();
		if (file) {
			expect(file->path).to_equal(r.sample->filePath);
			expect(file->identity).to_equal(deluge::ports::waveform_identity(*r.sample));
		}
		// A guest close releases the host, and the scene holds no file the host has let go.
		deluge::gui::ui::releaseShellSlicerBeforeClose();
		expect(slicer_scene().has_sample()).to_be_false();
	});

	it("names nothing at SLICE once BACK closes it on the app's host, and keeps its file for a reopen", _ {
		Rig r;
		deluge::gui::ui::wireShellSliceOps();
		r.open();
		r.tick(0);
		const bind::WaveformAddress slice{.kind = bind::WaveformAddress::Kind::SLICE};
		expect(deluge::ports::host_ports().waveforms->info(slice).has_value()).to_be_true();
		r.back(true, 10);
		r.settle(10);
		expect(r.on_stack()).to_be_false();
		expect(deluge::ports::host_ports().waveforms->info(slice).has_value()).to_be_false();
		expect(slicer_scene().has_sample()).to_be_true();
	});

	// --- the slice table, against main -------------------------------------------------------

	it("refuses a slice at or past the end of the sample, as legacy does", _ {
		// Main's `Slicer::padAction` (`origin/main:src/deluge/gui/ui/slicer.cpp`):
		// `samplePos < waveformBasicNavigator.sample->lengthInSamples`.
		Rig r;
		r.open();
		slicer_scene().set_mode(Mode::Manual);
		r.tick(0);
		const int64_t length = static_cast<int64_t>(kSampleLength);
		expect(slicer_scene().add_slice_at(static_cast<int32_t>(length) - 1)).to_be_true();
		expect(slicer_scene().add_slice_at(static_cast<int32_t>(length))).to_be_false();
		expect(slicer_scene().num_manual_slices()).to_equal(2);
	});

	it("stops placing slices at the 64-slot ceiling, as legacy does", _ {
		// The other half of that test in `Slicer::padAction`: `numManualSlice < MAX_MANUAL_SLICES`. `focusRegained`
		// leaves one slice, so 63 taps fill the table and the 64th is refused.
		Rig r;
		r.open();
		slicer_scene().set_mode(Mode::Manual);
		r.tick(0);
		for (int32_t i = 0; i < 63; i++) {
			expect(slicer_scene().add_slice_at(1000 + i)).to_be_true();
		}
		expect(slicer_scene().num_manual_slices()).to_equal(deluge::ui::scenes::slicing::kMaxManualSlices);
		expect(slicer_scene().add_slice_at(99999)).to_be_false();
		expect(slicer_scene().num_manual_slices()).to_equal(deluge::ui::scenes::slicing::kMaxManualSlices);
	});

	// --- the pads, against main's padAction ---------------------------------------------------

	it("auditions the slice under the pad, from its start to the next slice's start", _ {
		// `Slicer::padAction`'s interior arm (`origin/main:src/deluge/gui/ui/slicer.cpp`).
		Rig r;
		FakeOps ops;
		slicer_scene().set_ops(&ops);
		r.open();
		slicer_scene().set_mode(Mode::Manual);
		r.tick(0);
		seed_port({100000, 200000});
		// Pad (1, 0) is slot 1 -- the middle slice, whose end is slot 2's start.
		r.pad(1, 0, 64, 10);
		r.settle(10);
		expect(static_cast<int32_t>(ops.auditions.size())).to_equal(1);
		expect(static_cast<int32_t>(ops.audition_at(0).start_point)).to_equal(100000);
		expect(static_cast<int32_t>(ops.audition_at(0).end_point)).to_equal(200000);
		expect(ops.audition_at(0).on).to_equal(64);
	});

	it("auditions the last slice to the end of the sample", _ {
		// `Slicer::padAction`'s tail arm (`origin/main:src/deluge/gui/ui/slicer.cpp`).
		Rig r;
		FakeOps ops;
		slicer_scene().set_ops(&ops);
		r.open();
		slicer_scene().set_mode(Mode::Manual);
		r.tick(0);
		seed_port({100000});
		r.pad(1, 0, 64, 10); // slot 1, the last slice
		r.settle(10);
		expect(static_cast<int32_t>(ops.auditions.size())).to_equal(1);
		expect(static_cast<int32_t>(ops.audition_at(0).start_point)).to_equal(100000);
		expect(static_cast<int64_t>(ops.audition_at(0).end_point)).to_equal(static_cast<int64_t>(kSampleLength));
	});

	it("silences the audition when the pad is released", _ {
		// `Slicer::padAction` (`origin/main:src/deluge/gui/ui/slicer.cpp`): a release inside the window is
		// `preview(0, 0, 0, 0)`.
		Rig r;
		FakeOps ops;
		slicer_scene().set_ops(&ops);
		r.open();
		slicer_scene().set_mode(Mode::Manual);
		r.tick(0);
		r.pad(0, 0, 64, 10);
		r.settle(10);
		r.pad(0, 0, 0, 20);
		r.settle(20);
		expect(static_cast<int32_t>(ops.auditions.size())).to_equal(2);
		expect(ops.audition_at(1).on).to_equal(0);
		expect(static_cast<int32_t>(ops.audition_at(1).start_point)).to_equal(0);
	});

	it("keeps its slice table when a popup it raised itself expires", _ {
		// `on_resume()` must not re-run `focusRegained`: a popup is a scene in the shell
		// (`SceneKind::Popup`), so the removal `Notices` performs 800 ms later calls `on_resume()`. Forty hand-placed slices vanished because the
		// user tapped a pad. See `SlicerScene::on_resume` for the whole argument.
		//
		// The popup here is raised by the scene's own Y_ENC arm (`Slicer::buttonAction`), and the 800 ms
		// is `kPopupTimeoutMs` (`ui/shell/notices.cpp`), returned by `Notices::timeout_for`; the push is
		// `Notices::show_popup_with_timeout` and the removal `Notices::tick`.
		Rig r;
		FakeOps ops;
		slicer_scene().set_ops(&ops);
		r.open();
		slicer_scene().set_mode(Mode::Manual);
		r.tick(0);
		seed_port({100000, 200000, 300000});
		expect(slicer_scene().num_manual_slices()).to_equal(4);

		r.y_enc(true, 10);
		r.settle(10);
		expect(r.popup()).to_equal(std::string("Transpose: 0"));
		// Past the popup's own timeout, so `Notices::tick` removes the scene.
		r.tick(1200);
		r.tick(1210);

		expect(slicer_scene().num_manual_slices()).to_equal(4);
		expect(slicer_scene().slice(3).start_pos).to_equal(300000);
	});

	it("resets its state when a real scene above it closes", _ {
		// The other half of the pair above, and the half `SlicerScene::on_resume`'s empty-body
		// placeholder could not make: main's `closeUI` calls `focusRegained()` on whatever it leaves on
		// top (`origin/main:src/deluge/gui/ui/ui.cpp`), so an opaque scene closing over the slicer DOES reset it.
		// `ContextMenuScene` is the stand-in for the context menus and MIDI-learn overlays wiring
		// will put here; unlike a popup it is not `input_transparent()`, so it really does take the
		// input top and really does hand it back.
		Rig r;
		FakeOps ops;
		slicer_scene().set_ops(&ops);
		r.open();
		slicer_scene().set_mode(Mode::Manual);
		r.tick(0);
		seed_port({100000, 200000, 300000});
		expect(slicer_scene().num_manual_slices()).to_equal(4);

		const SceneId menu{deluge::ui::scenes::context_menu::kContextMenuSceneKind,
		                   static_cast<uint16_t>(deluge::ui::scenes::context_menu::DescriptorId::ResetFlash)};
		expect(r.shell.stack().push(menu)).to_be_true();
		expect(&r.shell.stack().input_top()).not_().to_equal(&slicer_scene());
		r.shell.stack().pop();
		expect(&r.shell.stack().input_top()).to_equal(&slicer_scene());

		// `Slicer::focusRegained` (`origin/main:src/deluge/gui/ui/slicer.cpp`) again: one slice, slot 0, REGION.
		expect(slicer_scene().num_manual_slices()).to_equal(1);
		expect(slicer_scene().current_slice()).to_equal(0);
		expect(slicer_scene().mode()).to_equal(Mode::Region);
	});

	it("keeps the history as it opens and as it resets on a scene above closing", _ {
		Rig r;
		FakeOps ops;
		slicer_scene().set_ops(&ops);
		bind::test::RecordingDeviceActions device;
		bind::Ports ports = deluge::ports::host_ports();
		ports.device_actions = &device;
		slicer_scene().set_ports(&ports);
		r.open();
		r.tick(0);
		const SceneId menu{deluge::ui::scenes::context_menu::kContextMenuSceneKind,
		                   static_cast<uint16_t>(deluge::ui::scenes::context_menu::DescriptorId::ResetFlash)};
		expect(r.shell.stack().push(menu)).to_be_true();
		r.shell.stack().pop();
		slicer_scene().set_ports(&deluge::ports::host_ports());
		expect(device.calls).to_equal(std::vector<bind::test::RecordingDeviceActions::Kind>{});
	});

	it("swallows a REGION main pad, which main hands to the sample browser beneath", _ {
		// Main's `Slicer::padAction` hands it to `SampleBrowser::padAction`, whose keyboard would move the file under a
		// slicer that is slicing another: swallowed here (accepted for the main pads).
		Rig r;
		FakeOps ops;
		slicer_scene().set_ops(&ops);
		r.open();
		r.tick(0);
		const uint32_t dropped = r.shell.router().dropped_events();
		r.pad(3, 2, 64, 10);
		r.settle(10);
		expect(r.shell.router().dropped_events()).to_equal(dropped);
		expect(static_cast<int32_t>(ops.auditions.size())).to_equal(0);
		expect(slicer_scene().current_slice()).to_equal(0);
		expect(r.on_stack()).to_be_true();
	});

	it("leaves the audition column to the view beneath in REGION mode, as SampleBrowser::padAction does", _ {
		// `SampleBrowser::padAction`'s audition arm hands x = 17 to the instrument clip view; MANUAL deals with it.
		Rig r;
		r.open();
		expect(slicer_scene().grid_pad_claim()).to_equal(deluge::ui::shell::GridPadClaim::AllButAudition);
		slicer_scene().set_mode(Mode::Manual);
		expect(slicer_scene().grid_pad_claim()).to_equal(deluge::ui::shell::GridPadClaim::All);
	});

	it("exits the slicer and the browser beneath on a REGION mute-column press, as SampleBrowser::padAction does", _ {
		// `possiblyExit`: a press with no UI mode stops the preview and runs `exitAction`, which closes the browser and
		// the slicer over it. A release does nothing.
		Rig r;
		FakeOps ops;
		slicer_scene().set_ops(&ops);
		r.open();
		r.tick(0);
		const auto pad = [&](int16_t velocity) {
			deluge::ui::shell::ButtonSet held{};
			deluge::ui::widgets::core::PadMask pads{};
			const deluge::ui::shell::UiContext ctx{held, pads, false, false, 0, r.profile};
			deluge::ui::shell::UiEvent e{deluge::ui::shell::UiEvent::Kind::Pad};
			e.x = kDisplayWidth;
			e.y = 3;
			e.velocity = velocity;
			e.on = velocity != 0;
			return slicer_scene().handle(e, ctx);
		};
		const deluge::ui::shell::Result released = pad(0);
		expect(released.handled).to_be_true();
		expect(released.actions.empty()).to_be_true();
		const deluge::ui::shell::Result pressed = pad(64);
		expect(pressed.handled).to_be_true();
		const auto removes = [&](deluge::ui::shell::SceneKind kind) {
			return std::ranges::any_of(pressed.actions, [&](const deluge::ui::shell::Action& a) {
				return a.kind == deluge::ui::shell::Action::Kind::Remove && a.pop_to == kind;
			});
		};
		expect(removes(deluge::ui::scenes::slicing::kSlicerSceneKind)).to_be_true();
		expect(removes(deluge::ui::scenes::browser::kBrowserSceneKind)).to_be_true();
		expect(ops.stop_previewing_calls).to_equal(1);
		// Through the shell: the slicer leaves.
		r.pad(kDisplayWidth, 3, 64, 10);
		r.settle(10);
		expect(r.on_stack()).to_be_false();
	});

	it("keeps a REGION mute-column press while an audition is held, with no UI mode, as main's SampleBrowser::padAction", _ {
		Rig r;
		FakeOps ops;
		slicer_scene().set_ops(&ops);
		deluge::ui::scenes::spec::HeldPorts auditioning;
		auditioning.ui.auditioning_now = true;
		const bind::Ports held = auditioning.ports();
		slicer_scene().set_ports(&held);
		r.open();
		r.tick(0);
		r.pad(kDisplayWidth, 3, 64, 10);
		r.settle(10);
		slicer_scene().set_ports(&deluge::ports::host_ports());
		expect(r.on_stack()).to_be_true();
		expect(ops.stop_previewing_calls).to_equal(0);
	});

	it("keeps a MANUAL mute-column press, as main's MANUAL arm deals with every pad", _ {
		Rig r;
		FakeOps ops;
		slicer_scene().set_ops(&ops);
		r.open();
		slicer_scene().set_mode(Mode::Manual);
		r.tick(0);
		r.pad(kDisplayWidth, 3, 64, 10);
		r.settle(10);
		expect(r.on_stack()).to_be_true();
		expect(ops.stop_previewing_calls).to_equal(0);
	});

	it("swallows a MANUAL pad outside the slot grid, as legacy does", _ {
		// `Slicer::padAction` (`origin/main:src/deluge/gui/ui/slicer.cpp`): in MANUAL every pad is DEALT_WITH -- the
		// bottom half and the sidebar included.
		Rig r;
		FakeOps ops;
		slicer_scene().set_ops(&ops);
		r.open();
		slicer_scene().set_mode(Mode::Manual);
		r.tick(0);
		r.pad(3, 6, 64, 10); // bottom half: outside `y < kDisplayHeight / 2`
		r.settle(10);
		r.pad(kDisplayWidth, 0, 64, 20); // the sidebar
		r.settle(20);
		expect(static_cast<int32_t>(ops.auditions.size())).to_equal(0);
		expect(slicer_scene().current_slice()).to_equal(0);
	});

	// --- the buttons, against main's buttonAction ----------------------------------------------

	// --- the commit -----------------------------------------------------------------------------

	it("begins a commit with the REGION count the select encoder left, and stays committing until the host ends it", _ {
		Rig r;
		FakeOps ops;
		slicer_scene().set_ops(&ops);
		r.open();
		r.tick(0);
		r.turn_select(4, 10);
		r.settle(10);
		r.select_enc(true, 20);
		r.settle(20);
		expect(static_cast<int32_t>(ops.commits.size())).to_equal(1);
		expect(ops.commit_at(0).is_manual).to_be_false();
		expect(ops.commit_at(0).slice_count).to_equal(20);
		expect(ops.kill_voices_calls).to_equal(0); // REGION kills no voices
		expect(slicer_scene().committing()).to_be_true();
		expect(r.on_stack()).to_be_true();
	});

	it("commits the manual slice table, killing the drum's voices first", _ {
		Rig r;
		FakeOps ops;
		slicer_scene().set_ops(&ops);
		r.open();
		slicer_scene().set_mode(Mode::Manual);
		r.tick(0);
		seed_port({100000, 200000});
		r.select_enc(true, 20);
		r.settle(20);
		expect(static_cast<int32_t>(ops.commits.size())).to_equal(1);
		expect(ops.commit_at(0).is_manual).to_be_true();
		expect(ops.commit_at(0).slice_count).to_equal(3);
		expect(ops.kill_voices_calls).to_equal(1);
		// By value: the snapshot carries the table, not a pointer into it.
		expect(ops.commit_at(0).points[1].start_pos).to_equal(100000);
		expect(ops.commit_at(0).points[2].start_pos).to_equal(200000);
	});

	it("leaves the REGION count as it was after a manual commit", _ {
		// Main's MANUAL Select writes `numClips = numManualSlice`: not copied.
		Rig r;
		FakeOps ops;
		slicer_scene().set_ops(&ops);
		r.open();
		r.tick(0);
		r.turn_select(4, 10);
		r.settle(10);
		r.x_enc(true, 20);
		r.settle(20);
		seed_port({100000});
		r.select_enc(true, 30);
		r.settle(30);
		expect(ops.commit_at(0).slice_count).to_equal(2);
		expect(slicer_scene().num_clips()).to_equal(20);
	});

	it("removes itself on the after_render after a landed commit", _ {
		Rig r;
		FakeOps ops;
		slicer_scene().set_ops(&ops);
		r.open();
		r.tick(0);
		r.select_enc(true, 10);
		r.settle(10);
		slicer_scene().commit_done(true);
		expect(slicer_scene().next_timer()).to_equal(std::optional<uint32_t>{0});
		r.settle(20);
		expect(r.on_stack()).to_be_false();
		expect(slicer_scene().committing()).to_be_false();
	});

	it("stays open and takes input again after a failed commit", _ {
		Rig r;
		FakeOps ops;
		slicer_scene().set_ops(&ops);
		r.open();
		r.tick(0);
		r.select_enc(true, 10);
		r.settle(10);
		slicer_scene().commit_done(false);
		r.settle(20);
		expect(r.on_stack()).to_be_true();
		expect(slicer_scene().committing()).to_be_false();
		r.x_enc(true, 30);
		r.settle(30);
		expect(slicer_scene().mode()).to_equal(Mode::Manual);
	});

	it("says the error that stopped a failed commit", _ {
		Rig r;
		FakeOps ops;
		slicer_scene().set_ops(&ops);
		r.open();
		r.tick(0);
		r.select_enc(true, 10);
		r.settle(10);
		deluge::ui::scenes::spec::PopupCapture popups;
		slicer_scene().commit_done(false, deluge::ui::scenes::bind::ErrorCode{static_cast<int16_t>(Error::INSUFFICIENT_RAM)});
		expect(popups.events().empty() ? std::string{} : popups.events().back().text)
		    .to_equal(std::to_string(static_cast<int>(Error::INSUFFICIENT_RAM)));
		deluge::base::notify::Notice n;
		while (deluge::base::notify::notices().pop(n)) {}
	});

	it("refuses buttons and pads while a commit is out", _ {
		Rig r;
		FakeOps ops;
		slicer_scene().set_ops(&ops);
		r.open();
		slicer_scene().set_mode(Mode::Manual);
		r.tick(0);
		seed_port({100000});
		r.select_enc(true, 10);
		r.settle(10);
		r.back(true, 20);
		r.settle(20);
		r.x_enc(true, 30);
		r.settle(30);
		r.pad(1, 0, 64, 40); // the second slot
		r.settle(40);
		expect(r.on_stack()).to_be_true();
		expect(slicer_scene().mode()).to_equal(Mode::Manual);
		expect(static_cast<int32_t>(ops.auditions.size())).to_equal(0);
		expect(slicer_scene().current_slice()).to_equal(0);
		expect(static_cast<int32_t>(ops.commits.size())).to_equal(1);
	});

	it("keeps the committed count when the select encoder turns while the commit is out", _ {
		Rig r;
		FakeOps ops;
		slicer_scene().set_ops(&ops);
		r.open();
		r.tick(0);
		r.select_enc(true, 10);
		r.settle(10);
		r.turn_select(3, 20);
		r.settle(20);
		expect(ops.commit_at(0).slice_count).to_equal(16);
		expect(static_cast<int32_t>(ops.commits.size())).to_equal(1);
	});

	it("ignores a commit_done with no commit out", _ {
		Rig r;
		FakeOps ops;
		slicer_scene().set_ops(&ops);
		r.open();
		r.tick(0);
		slicer_scene().commit_done(true);
		r.settle(10);
		expect(r.on_stack()).to_be_true();
	});

	it("does not commit when the host refuses", _ {
		Rig r;
		FakeOps ops;
		ops.accept_commit = false;
		slicer_scene().set_ops(&ops);
		r.open();
		r.tick(0);
		r.select_enc(true, 10);
		r.settle(10);
		expect(slicer_scene().committing()).to_be_false();
	});

	it("cancels the held audition on enter, X_ENC, Select and BACK", _ {
		Rig r;
		FakeOps ops;
		slicer_scene().set_ops(&ops);
		r.open();
		r.tick(0);
		expect(ops.cancel_audition_calls).to_equal(1); // the enter
		r.x_enc(true, 10);
		r.settle(10);
		expect(ops.cancel_audition_calls).to_equal(2);
		ops.accept_commit = false;
		r.select_enc(true, 20);
		r.settle(20);
		expect(ops.cancel_audition_calls).to_equal(3);
		r.back(true, 30);
		r.settle(30);
		expect(ops.cancel_audition_calls).to_equal(4);
	});

	it("draws the playhead on rows 7 to 4 at the playing column, in both modes", _ {
		Rig r;
		FakeOps ops;
		slicer_scene().set_ops(&ops);
		r.open();
		ops.next_play_position =
		    static_cast<int32_t>(slicer_scene().x_scroll() + 5 * slicer_scene().x_zoom());
		const Color tick = deluge::ui::widgets::grid::tick_colour(deluge::ui::widgets::grid::TickColour::Normal, Color{});
		uint32_t at = 0;
		for (const Mode mode : {Mode::Region, Mode::Manual}) {
			slicer_scene().set_mode(mode);
			r.settle(at);
			at += 10;
			const deluge::ui::gfx::grid::PadGrid& g = r.fake.grid().grid();
			for (int32_t y = 4; y < 8; y++) {
				expect(g.at(5, y)).to_equal(tick);
			}
			expect(g.at(5, 3)).not_().to_equal(tick);
		}
	});

	it("draws the playhead only with the flash cursor Slow and flashes it Fast, the setting the host answers", _ {
		// `FlashStorage::flashCursor`: Off draws none, Fast only flashes the pad (no pixel), Slow substitutes one.
		Rig r;
		FakeOps ops;
		slicer_scene().set_ops(&ops);
		r.open();
		ops.next_play_position = static_cast<int32_t>(slicer_scene().x_scroll() + 5 * slicer_scene().x_zoom());
		const Color tick = deluge::ui::widgets::grid::tick_colour(deluge::ui::widgets::grid::TickColour::Normal, Color{});
		const uint8_t saved = FlashStorage::flashCursor;
		slicer_scene().set_mode(Mode::Region);
		// Each leg waits out the 15 ms playhead tick, so each reads a frame drawn under its own setting.
		uint32_t at = 0;
		for (const auto [setting, drawn] : {std::pair{std::to_underlying(deluge::project::FlashCursor::SLOW), true},
		                                    std::pair{std::to_underlying(deluge::project::FlashCursor::FAST), false},
		                                    std::pair{std::to_underlying(deluge::project::FlashCursor::SLOW), true},
		                                    std::pair{std::to_underlying(deluge::project::FlashCursor::OFF), false}}) {
			FlashStorage::flashCursor = setting;
			r.settle(at);
			at += 20;
			expect(r.fake.grid().grid().at(5, 7) == tick).to_equal(drawn);
		}
		// Fast: the PIC flashes rows 7 to 4 when the square moves, and paints nothing.
		FlashStorage::flashCursor = std::to_underlying(deluge::project::FlashCursor::FAST);
		ops.next_play_position = static_cast<int32_t>(slicer_scene().x_scroll() + 9 * slicer_scene().x_zoom());
		const size_t from = r.fake.flashes_sent.size();
		r.settle(at);
		std::vector<int32_t> rows;
		for (size_t i = from; i < r.fake.flashes_sent.size(); i++) {
			if (r.fake.flashes_sent[i].x == 9) {
				rows.push_back(r.fake.flashes_sent[i].y);
			}
		}
		expect(rows).to_equal(std::vector<int32_t>{4, 5, 6, 7});
		expect(r.fake.grid().grid().at(9, 7)).not_().to_equal(tick);
		FlashStorage::flashCursor = saved;
	});

	it("asks for a tick every 15 ms while something plays, and for none when nothing does", _ {
		Rig r;
		FakeOps ops;
		slicer_scene().set_ops(&ops);
		r.open();
		r.tick(0);
		expect(slicer_scene().next_timer().has_value()).to_be_false();
		ops.next_play_position = 1000;
		expect(slicer_scene().next_timer()).to_equal(std::optional<uint32_t>{15});
		r.settle(20);
		r.settle(40);
		// The voice ends: one more frame, the one that clears the playhead it left, and then none.
		ops.next_play_position.reset();
		expect(slicer_scene().next_timer().value_or(999)).to_equal(15u);
		r.settle(60);
		expect(slicer_scene().next_timer().value_or(999)).to_equal(999u);
	});

	// --- BACK -----------------------------------------------------------------------------------

	it("closes on BACK, as legacy's buttonAction does", _ {
		// `Slicer::buttonAction`'s BACK arm (`origin/main:src/deluge/gui/ui/slicer.cpp`). `close()` is
		// `Action::Kind::Remove` here, not `Pop` -- see the note at the definition.
		Rig r;
		FakeOps ops;
		slicer_scene().set_ops(&ops);
		r.open();
		r.tick(0);
		expect(r.on_stack()).to_be_true();
		r.back(true, 10);
		r.settle(10);
		expect(r.on_stack()).to_be_false();
		// REGION mode restores nothing (`Slicer::buttonAction`'s BACK arm).
		expect(ops.restore_calls).to_equal(0);
		expect(ops.kill_voices_calls).to_equal(0);
	});

	it("puts the drum's range back to the whole sample before closing, in MANUAL mode", _ {
		// `Slicer::buttonAction`'s MANUAL arm (`origin/main:src/deluge/gui/ui/slicer.cpp`).
		Rig r;
		FakeOps ops;
		slicer_scene().set_ops(&ops);
		r.open();
		slicer_scene().set_mode(Mode::Manual);
		r.tick(0);
		r.back(true, 10);
		r.settle(10);
		expect(ops.kill_voices_calls).to_equal(1);
		expect(ops.restore_calls).to_equal(1);
		expect(r.on_stack()).to_be_false();
	});

	it("does nothing on a button RELEASE, as legacy's !on guard does", _ {
		// The other half of `Slicer::buttonAction`'s `!on` guard (`origin/main:src/deluge/gui/ui/slicer.cpp`).
		Rig r;
		FakeOps ops;
		slicer_scene().set_ops(&ops);
		r.open();
		r.tick(0);
		r.back(false, 10);
		r.settle(10);
		r.x_enc(false, 20);
		r.settle(20);
		expect(r.on_stack()).to_be_true();
		expect(slicer_scene().mode()).to_equal(Mode::Region);
	});

	// --- goldens, both geometries -------------------------------------------------------------

	it("draws the REGION page on a 48-row panel", _ {
			Rig r;
			r.open();
			r.tick(0);
			expect_golden(self, "ui/scenes/slicer_region_48.pbm", r.fake.pbm(0));
		});
	it("draws the REGION page on a 64-row panel", _ {
			Rig r64{board_64(), profile_64()};
			r64.open();
			r64.tick(0);
			expect_golden(self, "ui/scenes/slicer_region_64.pbm", r64.fake.pbm(0));
		});
	it("draws the MANUAL page on a 48-row panel", _ {
			Rig r;
			r.open();
			slicer_scene().set_mode(Mode::Manual);
			r.tick(0);
			expect_golden(self, "ui/scenes/slicer_manual_48.pbm", r.fake.pbm(0));
		});
	it("draws the MANUAL page on a 64-row panel", _ {
			Rig r64{board_64(), profile_64()};
			r64.open();
			slicer_scene().set_mode(Mode::Manual);
			r64.tick(0);
			expect_golden(self, "ui/scenes/slicer_manual_64.pbm", r64.fake.pbm(0));
		});

	it("draws the REGION waveform on the pads", _ {
		Rig r;
		r.open();
		r.tick(0);
		expect_golden(self, "ui/scenes/slicer_region_pads.state", r.fake.state());
	});
	it("draws the MANUAL waveform and slot grid on the pads", _ {
		Rig r;
		r.open();
		slicer_scene().set_mode(Mode::Manual);
		r.tick(0);
		expect_golden(self, "ui/scenes/slicer_manual_pads.state", r.fake.state());
	});
});

// clang-format on
DELUGE_SPEC(slicer_scene_spec, slicer_scene_spec_body)
