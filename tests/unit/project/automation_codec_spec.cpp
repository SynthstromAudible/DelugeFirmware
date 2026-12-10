#include "project/automation_codec.h"
#include "project/timeline_limits.h"

#include <cppspec.hpp>

#include <cstdint>
#include <cstdlib>
#include <string>

using namespace deluge::project;

// clang-format off
describe automation_codec("one automation value as a file writes it", ${
	it("reads a decimal base with no nodes, as the firmware's reader does", _ {
		expect(base_value(0, decode_automation("-1234", kMaxSequenceLength).value())).to_equal(-1234);
		expect(decode_automation("-1234", kMaxSequenceLength).value().nodes.size()).to_equal(std::size_t{0});
		expect(base_value(0, decode_automation("77x9", kMaxSequenceLength).value())).to_equal(77);
		expect(base_value(0, decode_automation("-2147483648", kMaxSequenceLength).value())).to_equal(INT32_MIN);
	});

	it("reads a hex base and its nodes, the interpolation flag in the position's top bit", _ {
		const DocAutoParam lane = decode_automation("0x40000000" "20000000" "00000000" "10000000" "80000060", 384).value();
		expect(base_value(0, lane)).to_equal(0x40000000);
		expect(lane.nodes.size()).to_equal(std::size_t{2});
		expect(node_value(0, lane, lane.nodes[0])).to_equal(0x20000000);
		expect(lane.nodes[1].pos).to_equal(0x60);
		expect(lane.nodes[1].interpolated()).to_be_true();
	});

	it("reads no nodes with a bound of 0, and none at or past the bound", _ {
		expect(decode_automation("0x00000001" "00000005" "00000010", 0).value().nodes.size()).to_equal(std::size_t{0});
		const DocAutoParam bounded =
		    decode_automation("0x00000001" "00000005" "00000010" "00000006" "00000200", 0x100).value();
		expect(bounded.nodes.size()).to_equal(std::size_t{1});
	});

	it("reads a node on the bound as a node at 0 when there is none there", _ {
		const DocAutoParam lane = decode_automation("0x00000000" "00000003" "00000040" "00000007" "00000100", 0x100).value();
		expect(lane.nodes.size()).to_equal(std::size_t{2});
		expect(lane.nodes[0].pos).to_equal(0);
		expect(node_value(0, lane, lane.nodes[0])).to_equal(7);
		expect(lane.nodes[1].pos).to_equal(0x40);
	});

	it("drops a node at or before the one before it, and a short tail", _ {
		expect(decode_automation("0x00000000" "00000001" "00000010" "00000002" "00000010", 384).value().nodes.size())
		    .to_equal(std::size_t{1});
		expect(decode_automation("0x00000000" "0000000100", 384).value().nodes.size()).to_equal(std::size_t{0});
	});

	it("reads lower-case hex as the firmware does", _ {
		expect(base_value(0, decode_automation("0x0000000a", 384).value())).to_equal(('a' - 55));
	});

	it("reads a one-character decimal, and says when there is no value or its nodes do not fit", _ {
		expect(base_value(0, decode_automation("7", kMaxSequenceLength).value())).to_equal(7);
		expect(decode_automation("", kMaxSequenceLength).error()).to_equal(AutomationError::NO_VALUE);
		expect(decode_automation("0x123", kMaxSequenceLength).error()).to_equal(AutomationError::NO_VALUE);
	});

	it("writes what it reads, the nodes only when asked, and a given base in the lane's place", _ {
		const std::string text = "0x40000000" "20000000" "00000000" "10000000" "80000060";
		const DocAutoParam lane = decode_automation(text, 384).value();
		expect(encode_automation(LaneFrame{}, lane, true)).to_equal(text);
		expect(encode_automation(LaneFrame{}, lane, false)).to_equal(std::string{"0x40000000"});
		expect(encode_automation(LaneFrame{}, lane, false, -1)).to_equal(std::string{"0xFFFFFFFF"});
	});
});
// clang-format on

int automation_codec_spec(int argc, char** const argv) {
	return CppSpec::parse(argc, argv).add_specs(automation_codec).exec().is_success() ? EXIT_SUCCESS : EXIT_FAILURE;
}
