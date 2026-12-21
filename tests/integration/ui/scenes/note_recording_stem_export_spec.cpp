/// @file
/// @brief MIDI notes do not record while a stem export runs: main held `UI_MODE_STEM_EXPORT` for the whole export, and
///        that mode is not one `noteRecordingUIModes` lists.

#include "playback/playback_handler.h"
#include "processing/stem_export/stem_export.h"
#include "support/song_fixture.h"
#include "support/stem_export_run.h"

#include <cstdint>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

/// @brief A song recording on its internal clock, as a PLAY with RECORD armed leaves it; undone when the scope ends.
struct Recording {
	Recording() {
		playbackHandler.playbackState = PLAYBACK_SWITCHED_ON | PLAYBACK_CLOCK_INTERNAL_ACTIVE;
		playbackHandler.recording = RecordingMode::NORMAL;
	}
	Recording(const Recording&) = delete;
	Recording& operator=(const Recording&) = delete;
	~Recording() {
		playbackHandler.recording = RecordingMode::OFF;
		playbackHandler.playbackState = 0;
	}
};

[[nodiscard]] int as_int(bool v) {
	return v ? 1 : 0;
}

} // namespace

// clang-format off
describe note_recording_stem_export("notes recording while a stem export runs", $ {
	it("records a note when no export runs", _ {
		const Recording recording;
		expect(as_int(playbackHandler.shouldRecordNotesNow())).to_equal(1);
	});

	it("records no note from the export's start until it is cancelled", _ {
		static deluge::ui::scenes::spec::SongFixture fixture = deluge::ui::scenes::spec::make_synth_song();
		const deluge::ui::test::StemExportGuard guard;
		guard.start_mixdown();
		const Recording recording;
		expect(as_int(playbackHandler.shouldRecordNotesNow())).to_equal(0);
		stemExport.stopStemExportProcess();
		const Recording again; // the cancel stops the song
		expect(as_int(playbackHandler.shouldRecordNotesNow())).to_equal(1);
		deluge::ui::test::drain_stem_export(stemExport);
	});
});
// clang-format on

DELUGE_SPEC(note_recording_stem_export_spec, note_recording_stem_export)
