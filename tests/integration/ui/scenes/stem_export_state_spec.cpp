/// @file
/// @brief What a stem export says about itself: `StemExport::running()` is on from its start until it is cancelled or
///        finished, which `processStarted` alone does not tell (it stays up until the teardown has run).

#include "definitions_cxx.hpp"
#include "processing/stem_export/stem_export.h"
#include "support/popup_capture.h"
#include "support/song_fixture.h"
#include "support/stem_export_run.h"

#include <cstdint>

#include "cppspec.hpp"
#include "support/matchers/contract_matchers.h"
#include "support/spec_main.h"

using deluge::test::matchers::calling;

namespace {

/// @brief What an export reports, named so an expectation reads as a state.
enum class State : uint8_t { Idle, Running };

[[nodiscard]] State state_of(const StemExport& e) {
	return e.running() ? State::Running : State::Idle;
}

} // namespace

// clang-format off
describe stem_export_state("a stem export's running state", $ {
		it("is idle before an export starts", _ {
			expect(state_of(stemExport)).to_equal(State::Idle);
		});

		it("runs from the start and ends when the export is cancelled", _ {
			static deluge::ui::scenes::spec::SongFixture fixture = deluge::ui::scenes::spec::make_synth_song();
			const deluge::ui::test::StemExportGuard guard;
			guard.start_mixdown();
			expect(state_of(stemExport)).to_equal(State::Running);
			stemExport.stopStemExportProcess();
			expect(state_of(stemExport)).to_equal(State::Idle, "cancelled");
			deluge::ui::test::drain_stem_export(stemExport);
			expect(state_of(stemExport)).to_equal(State::Idle, "torn down");
		});

		it("says the export was cancelled when it is cancelled", _ {
			static deluge::ui::scenes::spec::SongFixture fixture = deluge::ui::scenes::spec::make_synth_song();
			const deluge::ui::test::StemExportGuard guard;
			guard.start_mixdown();
			deluge::ui::scenes::spec::PopupCapture popups;
			stemExport.stopStemExportProcess();
			expect(popups.seen_text()).to_equal(std::string{"popup: Export Cancelled\n"});
			deluge::ui::test::drain_stem_export(stemExport);
		});

		it("refuses a start while an export is in flight", _ {
			static deluge::ui::scenes::spec::SongFixture fixture = deluge::ui::scenes::spec::make_synth_song();
			const deluge::ui::test::StemExportGuard guard;
			guard.start_mixdown();
			// A second start would make a second recorder while the first's still exists
			to_violate_contract(expect(calling([] { stemExport.startStemExportProcess(StemExportType::MIXDOWN); })));
			expect(state_of(stemExport)).to_equal(State::Running, "the first export runs on");
		});

		it("ends when the export finishes", _ {
			static deluge::ui::scenes::spec::SongFixture fixture = deluge::ui::scenes::spec::make_synth_song();
			const deluge::ui::test::StemExportGuard guard;
			guard.start_mixdown();
			expect(state_of(stemExport)).to_equal(State::Running);
			stemExport.finishStemExportProcess(StemExportType::MIXDOWN, 0);
			expect(state_of(stemExport)).to_equal(State::Idle);
			deluge::ui::test::drain_stem_export(stemExport);
		});
});
// clang-format on

DELUGE_SPEC(stem_export_state_spec, stem_export_state)
