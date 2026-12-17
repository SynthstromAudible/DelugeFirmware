// How a song file names each track element's baselines: #5425's tags, and a CC's key.
#include "project/baseline_names.h"

#include "support/printers/optional_printer.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <cppspec.hpp>

using deluge::project::baseline_tags;
using deluge::project::BaselineHolder;
using deluge::project::cc_key;
using deluge::project::cc_of_key;
using deluge::project::is_baseline_tag;

namespace {

std::vector<std::string_view> tags_of(BaselineHolder holder) {
	const auto tags = baseline_tags(holder);
	return {tags.begin(), tags.end()};
}

} // namespace

// clang-format off
describe baseline_names("how a song file names a track element's baselines", ${
	it("gives a sound its params' and routes' tags, in the order a save writes them", _ {
		expect(tags_of(BaselineHolder::Sound))
		    .to_equal(std::vector<std::string_view>{"presetPatchedParams", "presetUnpatchedParams", "presetPatchCables",
		                                            "presetPatchCablePolarities"});
	});

	it("gives a kit and an audio track their unpatched params, and a MIDI track its CCs", _ {
		expect(tags_of(BaselineHolder::Kit)).to_equal(std::vector<std::string_view>{"presetUnpatchedParams"});
		expect(tags_of(BaselineHolder::AudioTrack)).to_equal(std::vector<std::string_view>{"presetUnpatchedParams"});
		expect(tags_of(BaselineHolder::Midi)).to_equal(std::vector<std::string_view>{"presetMidiValues"});
	});

	it("knows a tag only for the holder that holds it", _ {
		expect(is_baseline_tag("presetPatchCables", BaselineHolder::Sound)).to_be_true();
		expect(is_baseline_tag("presetPatchCables", BaselineHolder::Kit)).to_be_false();
		expect(is_baseline_tag("presetMidiValues", BaselineHolder::Sound)).to_be_false();
		expect(is_baseline_tag("presetMidiValues", BaselineHolder::Midi)).to_be_true();
		expect(is_baseline_tag("volume", BaselineHolder::Sound)).to_be_false();
	});

	it("keys a CC as p and its number, and reads each key back", _ {
		expect(cc_key(0)).to_equal(std::string{"p0"});
		expect(cc_key(74)).to_equal(std::string{"p74"});
		for (uint8_t cc = 0; cc < 128; ++cc) {
			expect(cc_of_key(cc_key(cc))).to_equal(std::optional<uint8_t>{cc});
		}
	});

	it("reads no CC from a key with no number, a sign, a number from 128 or another letter", _ {
		for (const char* key : {"p", "p-1", "p+1", "p128", "p255", "p4294967296", "q1", "1", "p1x", ""}) {
			expect(cc_of_key(key)).to_equal(std::optional<uint8_t>{});
		}
	});
});
// clang-format on

CPPSPEC_SPEC(baseline_names)
