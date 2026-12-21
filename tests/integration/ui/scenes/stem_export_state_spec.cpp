/// @file
/// @brief What a stem export says about itself: `StemExport::running()` is on from its start until it is cancelled or
///        finished, which `processStarted` alone does not tell (it stays up until the teardown has run).

#include "definitions_cxx.hpp"
#include "processing/stem_export/stem_export.h"
#include "project/lane_write_scope.h"
#include "support/song_fixture.h"

#include <cstdint>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

/// @brief What an export reports, named so an expectation reads as a state.
enum class State : uint8_t { Idle, Running };

[[nodiscard]] State state_of(const StemExport& e) {
	return e.running() ? State::Running : State::Idle;
}

/// @brief Runs the export's job until its teardown has finished, so the song's mutes are put back.
void drain(StemExport& e) {
	for (int pass = 0; pass < 64 && e.isExportInFlight(); ++pass) {
		e.exportRoutine();
	}
}

/// @brief Puts back the settings an example moves and ends any export it left.
struct ExportGuard {
	/// The export mutes and unmutes outputs as it starts and ends: writes no undo step holds.
	deluge::project::LaneWriteScope runtime{deluge::project::LaneWrite::Runtime};
	bool mixdown = stemExport.exportMixdown;
	bool offline = stemExport.renderOffline;
	ExportGuard() = default;
	ExportGuard(const ExportGuard&) = delete;
	ExportGuard& operator=(const ExportGuard&) = delete;
	~ExportGuard() {
		drain(stemExport);
		stemExport.exportMixdown = mixdown;
		stemExport.renderOffline = offline;
	}
};

} // namespace

// clang-format off
describe stem_export_state("a stem export's running state", $ {
		it("is idle before an export starts", _ {
			expect(state_of(stemExport)).to_equal(State::Idle);
		});

		it("runs from the start and ends when the export is cancelled", _ {
			static deluge::ui::scenes::spec::SongFixture fixture = deluge::ui::scenes::spec::make_synth_song();
			const ExportGuard guard;
			stemExport.renderOffline = true;
			stemExport.exportMixdown = true;
			stemExport.startStemExportProcess(StemExportType::MIXDOWN);
			expect(state_of(stemExport)).to_equal(State::Running);
			stemExport.stopStemExportProcess();
			expect(state_of(stemExport)).to_equal(State::Idle, "cancelled");
			drain(stemExport);
			expect(state_of(stemExport)).to_equal(State::Idle, "torn down");
		});

		it("ends when the export finishes", _ {
			static deluge::ui::scenes::spec::SongFixture fixture = deluge::ui::scenes::spec::make_synth_song();
			const ExportGuard guard;
			stemExport.renderOffline = true;
			stemExport.exportMixdown = true;
			stemExport.startStemExportProcess(StemExportType::MIXDOWN);
			expect(state_of(stemExport)).to_equal(State::Running);
			stemExport.finishStemExportProcess(StemExportType::MIXDOWN, 0);
			expect(state_of(stemExport)).to_equal(State::Idle);
			drain(stemExport);
		});
});
// clang-format on

DELUGE_SPEC(stem_export_state_spec, stem_export_state)
