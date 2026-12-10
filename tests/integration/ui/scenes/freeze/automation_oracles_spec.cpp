/// @file
/// @brief The automation view's frozen frames: every case of the automation differential, stopped and playing,
///        recorded from its reference side (`automation_ledger::frozen_reference`) when `AUTOMATION_ORACLE_OUT` names a
///        directory.
///
/// With the variable unset the spec does nothing; the differential's legs read the files from
/// `tests/golden/ui/automation_oracle/cases/`. Only a case with no file yet in the directory is recorded, so a run
/// into an empty directory records every case, and the reference file is written beside them.

#include "support/automation_ledger.h"
#include "support/automation_rig.h"
#include "support/differential/differential.h"
#include "support/differential/frozen.h"

#include "cppspec.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "support/spec_main.h"

using namespace deluge::ui::test::automation_ledger;

// clang-format off
describe automation_oracles("scenes/automation the frozen frames of every case, from its reference side", $ {
	it("records every case's frames from its reference side, for each case with no file yet, when asked to", _ {
		const char* const out = std::getenv("AUTOMATION_ORACLE_OUT");
		if (out == nullptr || *out == '\0') {
			return; // `AUTOMATION_ORACLE_OUT=<dir>` writes the files
		}
		const std::filesystem::path dir{out};
		const std::vector<LedgerCase> cases = all_cases();
		std::set<std::string> files;
		for (const LedgerCase& lc : cases) {
			expect(files.insert(diff::frozen_file_name(lc.c.name)).second).to_be_true(lc.c.name + " has a file of its own");
		}
		// The reference file a directory already holds: a file kept must keep its line, so the reference file cannot
		// drift from the frames it names.
		std::map<std::string, std::string> held;
		if (const std::optional<std::string> text = diff::read_file(dir / kReferenceFile)) {
			size_t at = 0;
			while (at < text->size()) {
				const size_t end = std::min(text->find('\n', at), text->size());
				const std::string line = text->substr(at, end - at);
				held[line.substr(0, line.find('\t'))] = line;
				at = end + 1;
			}
		}
		const std::string reference = reference_text(cases);
		std::map<std::string, std::string> wanted;
		for (size_t at = 0; at < reference.size();) {
			const size_t end = reference.find('\n', at);
			const std::string line = reference.substr(at, end - at);
			wanted[line.substr(0, line.find('\t'))] = line;
			at = end + 1;
		}
		for (const auto& [file, line] : wanted) {
			if (std::filesystem::exists(dir / file)) {
				const auto was = held.find(file);
				expect(was != held.end() ? was->second : std::string{"(no line)"})
				    .to_equal(line, file + " is kept, so its reference line must not change: delete it to record it again");
			}
		}
		am::Rig rig{K::SYNTH};
		am::ShimSide shim{rig};
		// Made after the root view's side, so its capture is the one in force, shared by every side.
		am::LegacySide legacy{rig, false, true};
		shim.share_popups(legacy.popups());
		am::SceneSide scene{rig, legacy.popups()};
		// One side at a time, each over every case it records, as each leg runs its side alone.
		for (const FrozenFrom from : {FrozenFrom::Legacy, FrozenFrom::Scene, FrozenFrom::RootView}) {
			diff::Side& side = from == FrozenFrom::Legacy ? static_cast<diff::Side&>(legacy)
			                   : from == FrozenFrom::Scene ? static_cast<diff::Side&>(scene)
			                                               : static_cast<diff::Side&>(shim);
			for (const bool playing : {false, true}) {
				for (const LedgerCase& lc : cases) {
					if (frozen_reference(lc).from != from) {
						continue;
					}
					const diff::Case c{.name = run_name(lc.c.name, playing), .steps = lc.c.steps};
					const std::filesystem::path path = dir / diff::frozen_file_name(c.name);
					if (std::filesystem::exists(path)) {
						continue;
					}
					rig.kind = lc.song;
					rig.playing = playing;
					rig.prepare = lc.prepare;
					const CaseDigest digest{lc};
					std::vector<diff::Frame> frames = diff::record(c, side);
					if (frozen_reference(lc).sidebar_from_legacy) {
						// The instrument clip's sidebar columns are legacy's: its run of the same case lends them.
						frames = with_legacy_sidebar(lc, std::move(frames), diff::record(c, legacy));
					}
					const std::string text = diff::frozen_encode(frames);
					std::ofstream{path, std::ios::binary} << text;
					// Read back as the legs read it: every frame decodes to what was recorded.
					const std::optional<std::vector<diff::Frame>> read = diff::frozen_decode(text);
					expect(read.has_value()).to_be_true(c.name + " decodes");
					if (read) {
						expect(read->size()).to_equal(frames.size());
						for (size_t i = 0; i < std::min(read->size(), frames.size()); ++i) {
							expect(std::string{diff::first_difference((*read)[i], frames[i], {})})
							    .to_equal(std::string{}, std::format("{} frame {} decodes as recorded", c.name, i));
						}
					}
				}
			}
		}
		rig.playing = false;
		rig.prepare = nullptr;
		std::ofstream{dir / kReferenceFile, std::ios::binary} << reference;
	});
});
// clang-format on

DELUGE_SPEC(freeze_automation_oracles_spec, automation_oracles)
