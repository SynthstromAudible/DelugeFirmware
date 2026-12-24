#pragma once
/// @file
/// @brief A stem export an example runs: started for real on the current song and torn down at the example's end.

#include "definitions_cxx.hpp"
#include "processing/stem_export/stem_export.h"
#include "project/lane_write_scope.h"
#include <cstdio>
#include <cstdlib>

namespace deluge::ui::test {

/// @brief Runs the export's job until its teardown has finished, so the song's mutes are put back.
inline void drain_stem_export(StemExport& e) {
	for (int pass = 0; pass < 64 && e.isExportInFlight(); ++pass) {
		e.exportRoutine();
	}
}

/// @brief Puts back the settings an example moves and ends any export it left.
struct StemExportGuard {
	/// The export mutes and unmutes outputs as it starts and ends: writes no undo step holds.
	deluge::project::LaneWriteScope runtime{deluge::project::LaneWrite::Runtime};
	bool mixdown = stemExport.exportMixdown;
	bool offline = stemExport.renderOffline;
	StemExportGuard() = default;
	StemExportGuard(const StemExportGuard&) = delete;
	StemExportGuard& operator=(const StemExportGuard&) = delete;
	~StemExportGuard() {
		// Cancelled, so the teardown restores the mutes without recording an element.
		if (stemExport.running()) {
			stemExport.stopStemExportProcess();
		}
		drain_stem_export(stemExport);
		// An export still in flight here keeps its recorder, and the next example's export would start a second one.
		if (stemExport.isExportInFlight()) {
			std::fputs("StemExportGuard: the export is still in flight after its teardown\n", stderr);
			std::abort();
		}
		stemExport.exportMixdown = mixdown;
		stemExport.renderOffline = offline;
	}
	/// @brief Starts a mixdown export on the current song.
	void start_mixdown() const {
		stemExport.renderOffline = true;
		stemExport.exportMixdown = true;
		stemExport.startStemExportProcess(StemExportType::MIXDOWN);
	}
};

} // namespace deluge::ui::test
