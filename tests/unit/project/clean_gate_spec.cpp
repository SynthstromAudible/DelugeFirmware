#include "clean/clean_check.h"
#include "project/document.h"

#include <cstdlib>

#include <fstream>
#include <ios>
#include <sstream>
#include <string>
#include <string_view>

#include "support/test_paths.h"

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::project;

namespace {
/// The model records the clean gate checks (tests/unit/project/equality).
std::filesystem::path model_records() {
	return deluge::test::tests_root() / "unit/project/equality/model_records.XML";
}
std::string read(const std::filesystem::path& path) {
	std::ifstream in(path, std::ios::binary);
	std::stringstream text;
	text << in.rdbuf();
	return text.str();
}
/// A song whose sound's arp holds a value outside its row's range: the legacy decode stores it, the clean load clamps
/// it.
constexpr std::string_view kClampedArp = R"(<song><instruments><sound id="1" presetName="A"><osc1 type="square"/>
    <arpeggiator arpMode="arp" numOctaves="0"/></sound></instruments></song>)";
} // namespace

// clang-format off
describe clean_gate("the clean-roundtrip gate", ${
	it("passes the document holding every record the model decodes", _ {
		const auto checked = check_clean(read(model_records()), false);
		expect(checked.has_value() ? std::string{} : checked.error()).to_equal(std::string{});
		expect(checked->presets).to_be_greater_than(std::size_t{0});
	});

	it("passes a value the clean load clamped, and names it", _ {
		const auto checked = check_clean(kClampedArp, false);
		expect(checked).to_have_value();
		expect(checked->clamped).to_contain(std::string{"song/outputs/0/arp/numOctaves"});
	});

	it("catches a field the clean save loses", _ {
		const auto checked = check_clean(read(model_records()), false, CleanFaults{.on_encoded = [](auto& document) {
			(void)document.find_mut("song")->erase("outputs");
		}});
		expect(checked).not_().to_have_value();
	});

	it("catches a record the clean load changes", _ {
		const auto checked = check_clean(read(model_records()), false,
		    CleanFaults{.on_decoded = [](SongDocument& song) { song.mod_knob_mode = 7; }});
		expect(checked).not_().to_have_value();
	});
	it("catches a stream encode that differs from the tree's", _ {
		const auto checked = check_clean(read(model_records()), false,
		    CleanFaults{.on_stream_written = [](std::string& text) { text[text.size() / 2] ^= 1; }});
		expect(checked).not_().to_have_value();
		expect(checked.has_value() ? std::string{} : checked.error()).to_contain(std::string{"stream"});
	});

	it("reports the stream reader's peak memory", _ {
		const auto checked = check_clean(read(model_records()), false);
		expect(checked).to_have_value();
		expect(checked.has_value() ? checked->peak_bytes : std::size_t{0}).not_().to_equal(std::size_t{0});
	});
});
// clang-format on

DELUGE_SPEC(clean_gate_spec, clean_gate)
