/// @file
/// @brief What a running stem export or a record count-in closes: main's export and count-in each held their own UI
///        mode, which every place that asked for "no UI mode" read as busy
///        (`origin/main:src/deluge/processing/stem_export/stem_export.cpp` enters the export's from the start to the
///        cancel or finish; `origin/main:src/deluge/playback/playback_handler.cpp` sets the count-in's). Their running
///        states close the same places: MIDI transpose's exit from scale mode, an output swap, the pattern and preset
///        browsers' "a mode is set", and the mod buttons.

#include "gui/ui/shell_host/engine_host.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/knob_focus.h"
#include "processing/stem_export/stem_export.h"
#include "support/clip_note_rig.h"
#include "support/note_edit_rig.h"
#include "support/scene_steps.h"
#include "support/stem_export_run.h"

#include "definitions_cxx.hpp"
#include "gui/ui/ui.h"
#include "gui/views/automation_root.h"
#include "gui/views/instrument_clip_root.h"
#include "gui/views/keyboard_root.h"
#include "io/midi/midi_transpose.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/non_audio_instrument.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "project/lane_write_scope.h"
#include "ui/scenes/bind/ports/pattern_load.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/preset_load.h"
#include "ui/shell/profile.h"

#include <cstdint>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace ne = deluge::ui::test::note_edit;
namespace cn = deluge::ui::test::clip_note;
namespace diff = deluge::ui::test::differential;
using deluge::ui::shell::ButtonId;

namespace {

/// @brief A flag as the integer an expectation compares.
[[nodiscard]] int as_int(bool v) {
	return v ? 1 : 0;
}

/// @brief A MIDI clip on the transpose channel, in scale mode, with MIDI transpose chromatic: the case the transpose
///        exit acts on. Restores the channel and method at its end.
struct TransposeClip {
	ne::Rig rig{ne::SongKind::MIDI};
	cn::LiveSide live{rig};
	InstrumentClip* clip = nullptr;
	NonAudioInstrument* midi = nullptr;
	int32_t channel = 0;
	MIDITransposeControlMethod method = MIDITranspose::controlMethod;

	TransposeClip() {
		live.enter();
		clip = static_cast<InstrumentClip*>(currentSong->getCurrentClip());
		midi = static_cast<NonAudioInstrument*>(clip->output);
		channel = midi->getChannel();
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			midi->setChannel(MIDI_CHANNEL_TRANSPOSE);
		}
		MIDITranspose::controlMethod = MIDITransposeControlMethod::CHROMATIC;
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			clip->set_in_scale_mode(true);
		}
	}
	TransposeClip(const TransposeClip&) = delete;
	TransposeClip& operator=(const TransposeClip&) = delete;
	~TransposeClip() {
		MIDITranspose::controlMethod = method;
		const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
		midi->setChannel(channel);
	}
};

/// @brief A UI mode on beside the others for a scope: the root is then not idle.
struct ModeHeld {
	uint32_t saved = currentUIMode;
	explicit ModeHeld(uint32_t mode) { currentUIMode = mode; }
	ModeHeld(const ModeHeld&) = delete;
	ModeHeld& operator=(const ModeHeld&) = delete;
	~ModeHeld() { currentUIMode = saved; }
};

/// @brief The song's count-in, in bars, for a scope; recording off again at its end.
struct CountIn {
	uint8_t saved = playbackHandler.countInBars;
	explicit CountIn(uint8_t bars) { playbackHandler.countInBars = bars; }
	CountIn(const CountIn&) = delete;
	CountIn& operator=(const CountIn&) = delete;
	~CountIn() {
		playbackHandler.countInBars = saved;
		playbackHandler.recording = RecordingMode::OFF;
	}
};

} // namespace

// clang-format off
describe stem_export_ui_gates("what a running stem export closes", $ {
		it("leaves scale mode on a MIDI transpose clip when no export runs", _ {
			TransposeClip t;
			InstrumentClipRootHooks::focus_regained();
			expect(as_int(t.clip->in_scale_mode())).to_equal(0, "the control: chromatic transpose leaves scale mode");
		});

		it("keeps a MIDI transpose clip in scale mode while an export runs", _ {
			TransposeClip t;
			const deluge::ui::test::StemExportGuard guard;
			guard.start_mixdown();
			InstrumentClipRootHooks::focus_regained();
			expect(as_int(t.clip->in_scale_mode())).to_equal(1, "the export's mode closed it in main");
		});

		it("leaves scale mode from the exit itself whatever UI mode is set: the callers decide when it runs", _ {
			TransposeClip t;
			const ModeHeld held{UI_MODE_AUDITIONING};
			MIDITranspose::exitScaleModeForMIDITransposeClips();
			expect(as_int(t.clip->in_scale_mode())).to_equal(0);
		});

		it("keeps a MIDI transpose clip in scale mode while a UI mode is set, from each root that regains focus", _ {
			TransposeClip t;
			const ModeHeld held{UI_MODE_AUDITIONING};
			InstrumentClipRootHooks::focus_regained();
			expect(as_int(t.clip->in_scale_mode())).to_equal(1, "the instrument clip's root");
			KeyboardRootHooks::focus_regained();
			expect(as_int(t.clip->in_scale_mode())).to_equal(1, "the keyboard's root");
			AutomationRootHooks::focus_regained();
			expect(as_int(t.clip->in_scale_mode())).to_equal(1, "the automation view's root");
		});

		it("keeps a MIDI transpose clip in scale mode while an export runs, from the keyboard's and the automation view's roots", _ {
			TransposeClip t;
			const deluge::ui::test::StemExportGuard guard;
			guard.start_mixdown();
			KeyboardRootHooks::focus_regained();
			expect(as_int(t.clip->in_scale_mode())).to_equal(1, "the keyboard's root");
			AutomationRootHooks::focus_regained();
			expect(as_int(t.clip->in_scale_mode())).to_equal(1, "the automation view's root");
		});

		it("leaves scale mode on a MIDI transpose clip with no mode and no export, from the keyboard's and the automation view's roots", _ {
			{
				TransposeClip t;
				KeyboardRootHooks::focus_regained();
				expect(as_int(t.clip->in_scale_mode())).to_equal(0, "the keyboard's root");
			}
			{
				TransposeClip t;
				AutomationRootHooks::focus_regained();
				expect(as_int(t.clip->in_scale_mode())).to_equal(0, "the automation view's root");
			}
		});

		it("runs an output swap when no export runs, and refuses one while it does", _ {
			ne::Rig rig{ne::SongKind::SYNTH};
			expect(as_int(deluge::gui::shell_host::swap_context().ui_idle)).to_equal(1, "idle");
			expect(as_int(deluge::gui::shell_host::swap_context().from_song_view)).to_equal(0, "a clip screen is not the song view");
			const deluge::ui::test::StemExportGuard guard;
			guard.start_mixdown();
			expect(as_int(deluge::gui::shell_host::swap_context().ui_idle)).to_equal(0, "busy while exporting");
		});

		it("counts in a PLAY from the clip's idle root when the song asks for a count-in", _ {
			ne::Rig rig{ne::SongKind::SYNTH};
			cn::LiveSide live{rig};
			live.enter();
			const CountIn count_in{1};
			playbackHandler.recording = RecordingMode::NORMAL;
			playbackHandler.playButtonPressed(kInternalButtonPressLatency);
			expect(as_int(playbackHandler.count_in_active())).to_equal(1, "the control: the count-in starts");
			playbackHandler.endPlayback();
			expect(as_int(playbackHandler.count_in_active())).to_equal(0, "a stop ends the count-in");
		});

		it("starts an export's playback with no count-in, whatever count-in the song asks for", _ {
			ne::Rig rig{ne::SongKind::SYNTH};
			cn::LiveSide live{rig};
			live.enter();
			const CountIn count_in{1};
			const deluge::ui::test::StemExportGuard guard;
			guard.start_mixdown();
			for (int pass = 0; pass < 64 && playbackHandler.playbackState == 0 && stemExport.isExportInFlight(); ++pass) {
				stemExport.exportRoutine();
			}
			expect(as_int(playbackHandler.playbackState != 0)).to_equal(1, "the export plays");
			expect(as_int(playbackHandler.count_in_active())).to_equal(0, "the export's mode closed the count-in in main");
		});

		it("leaves the knobs' section alone on a mod button during a record count-in", _ {
			ne::Rig rig{ne::SongKind::SYNTH};
			cn::LiveSide live{rig};
			live.enter();
			uint32_t at = diff::kFirstFrameMs;
			const auto press = [&](ButtonId b) {
				live.feed(diff::Step::press(b, true), ++at);
				live.feed(diff::Step::press(b, false), ++at);
			};
			press(ButtonId::Mod2);
			expect(deluge::gui::shell_host::knob_mode()).to_equal(2, "the control: a mod button picks its section");
			const CountIn count_in{1};
			playbackHandler.recording = RecordingMode::NORMAL;
			playbackHandler.playButtonPressed(kInternalButtonPressLatency);
			expect(as_int(playbackHandler.count_in_active())).to_equal(1, "the control: the count-in runs");
			press(ButtonId::Mod3);
			const int32_t during = deluge::gui::shell_host::knob_mode();
			playbackHandler.endPlayback();
			expect(during).to_equal(2, "the count-in's mode was outside the mod buttons' in main");
		});

		it("reads a UI mode as set in the pattern and preset browsers while an export runs", _ {
			ne::Rig rig{ne::SongKind::SYNTH};
			const deluge::ui::scenes::bind::Ports ports = deluge::gui::shell_host::host_ports();
			expect(as_int(ports.pattern_load->ui_mode_set())).to_equal(0, "pattern, idle");
			expect(as_int(ports.preset_load->ui_mode_set())).to_equal(0, "preset, idle");
			const deluge::ui::test::StemExportGuard guard;
			guard.start_mixdown();
			expect(as_int(ports.pattern_load->ui_mode_set())).to_equal(1, "pattern, exporting");
			expect(as_int(ports.preset_load->ui_mode_set())).to_equal(1, "preset, exporting");
		});
});
// clang-format on

DELUGE_SPEC(stem_export_ui_gates_spec, stem_export_ui_gates)
