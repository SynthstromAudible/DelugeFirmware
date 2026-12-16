#include "argparse.hpp"
#include "project/automation_codec.h"
#include "project/param_automation.h"
#include "project/param_layers.h"
#include "project/timeline_limits.h"
#include "serialization/value.h"

#include <cstdint>
#include <cstdlib>
#include <string>
#include <utility>

#include <cppspec.hpp>

using namespace deluge::project;

// clang-format off
describe automation_codec("one automation value as a file writes it", ${
	it("reads a decimal base with no nodes, as the firmware's reader does", _ {
		expect(base_value(0, decode_automation("-1234", kMaxSequenceLength).value())).to_equal(-1234);
		expect(decode_automation("-1234", kMaxSequenceLength).value().nodes().size()).to_equal(std::size_t{0});
		expect(base_value(0, decode_automation("77x9", kMaxSequenceLength).value())).to_equal(77);
		expect(base_value(0, decode_automation("-2147483648", kMaxSequenceLength).value())).to_equal(INT32_MIN);
	});

	it("reads a hex base and its nodes, the interpolation flag in the position's top bit", _ {
		const DocAutoParam lane = decode_automation("0x40000000" "20000000" "00000000" "10000000" "80000060", 384).value();
		expect(base_value(0, lane)).to_equal(0x40000000);
		expect(lane.nodes().size()).to_equal(std::size_t{2});
		expect(node_value(0, lane, lane.nodes()[0])).to_equal(0x20000000);
		expect(lane.nodes()[1].pos).to_equal(0x60);
		expect(lane.nodes()[1].interpolated()).to_be_true();
	});

	it("reads no nodes with a bound of 0, and none at or past the bound", _ {
		expect(decode_automation("0x00000001" "00000005" "00000010", 0).value().nodes().size()).to_equal(std::size_t{0});
		const DocAutoParam bounded =
		    decode_automation("0x00000001" "00000005" "00000010" "00000006" "00000200", 0x100).value();
		expect(bounded.nodes().size()).to_equal(std::size_t{1});
	});

	it("reads a node on the bound as a node at 0 when there is none there", _ {
		const DocAutoParam lane = decode_automation("0x00000000" "00000003" "00000040" "00000007" "00000100", 0x100).value();
		expect(lane.nodes().size()).to_equal(std::size_t{2});
		expect(lane.nodes()[0].pos).to_equal(0);
		expect(node_value(0, lane, lane.nodes()[0])).to_equal(7);
		expect(lane.nodes()[1].pos).to_equal(0x40);
	});

	it("drops a node at or before the one before it, and a short tail", _ {
		expect(decode_automation("0x00000000" "00000001" "00000010" "00000002" "00000010", 384).value().nodes().size())
		    .to_equal(std::size_t{1});
		expect(decode_automation("0x00000000" "0000000100", 384).value().nodes().size()).to_equal(std::size_t{0});
	});

	it("reads lower-case hex as the firmware does", _ {
		expect(base_value(0, decode_automation("0x0000000a", 384).value())).to_equal(('a' - 55));
	});

	it("reads a one-character decimal, and says when there is no value or its nodes do not fit", _ {
		expect(base_value(0, decode_automation("7", kMaxSequenceLength).value())).to_equal(7);
		expect(decode_automation("", kMaxSequenceLength).error()).to_equal(AutomationError::NoValue);
		expect(decode_automation("0x123", kMaxSequenceLength).error()).to_equal(AutomationError::NoValue);
	});

	it("writes what it reads, the nodes only when asked, and a given base in the lane's place", _ {
		const std::string text = "0x40000000" "20000000" "00000000" "10000000" "80000060";
		const DocAutoParam lane = decode_automation(text, 384).value();
		expect(encode_automation(LaneFrame{}, lane, true)).to_equal(text);
		expect(encode_automation(LaneFrame{}, lane, false)).to_equal(std::string{"0x40000000"});
		expect(encode_automation(LaneFrame{}, lane, false, -1)).to_equal(std::string{"0xFFFFFFFF"});
	});

	it("writes a layered lane as its clip offset and its nodes' positions, interpolation and offsets", _ {
		DocAutoParam lane = decode_automation("0x40000000" "20000000" "80000060", 384).value();
		lane.clip_offset = int64_t{1} << 40;
		const deluge::serialization::Value written = encode_layered_lane(lane, true);
		expect(written.find("clipOffset")->str()).to_equal(std::string{"1099511627776"});
		const deluge::serialization::Value& nodes = *written.find("nodes");
		expect(nodes.items().size()).to_equal(std::size_t{1});
		expect(nodes.items()[0].items()[0].str()).to_equal(std::string{"96"});
		expect(nodes.items()[0].items()[1].str()).to_equal(std::string{"1"});
		expect(nodes.items()[0].items()[2].str()).to_equal(std::string{"-536870912"});
		expect(encode_layered_lane(lane, false).find("nodes")).to_be_null();
	});

	it("reads a layered lane back as it was written", _ {
		DocAutoParam lane = decode_automation("0x40000000" "20000000" "80000060" "10000000" "00000100", 384).value();
		lane.clip_offset = -(int64_t{1} << 33);
		const DocAutoParam read = decode_layered_lane(encode_layered_lane(lane, true), 384).value();
		expect(read.clip_offset).to_equal(lane.clip_offset);
		expect(read.nodes().size()).to_equal(std::size_t{2});
		for (std::size_t i = 0; i < 2; i++) {
			expect(read.nodes()[i].pos).to_equal(lane.nodes()[i].pos);
			expect(read.nodes()[i].interpolated()).to_equal(lane.nodes()[i].interpolated());
			expect(read.nodes()[i].offset()).to_equal(lane.nodes()[i].offset());
		}
		expect(decode_layered_lane(encode_layered_lane(lane, true), 0x100).value().nodes().size()).to_equal(std::size_t{1});
	});

	it("writes an absolute lane's nodes as offsets from its clip value, as every lane's", _ {
		// Tempo's nodes are held absolute; the file names a node by its offset from the clip value whatever the lane
		DocAutoParam lane = decode_automation("0x00002EE0" "00003A98" "80000000", 384).value();
		set_absolute_nodes(lane, 0, true);
		expect(lane.nodes()[0].offset()).to_equal(int64_t{15000});
		const deluge::serialization::Value written = encode_layered_lane(lane, true);
		expect(written.find("clipOffset")->str()).to_equal(std::string{"12000"});
		expect(written.find("nodes")->items()[0].items()[2].str()).to_equal(std::string{"3000"});
	});

	it("rejects a layered value beyond 2^52", _ {
		deluge::serialization::Value over = deluge::serialization::Value::makeMap();
		over.set("clipOffset", deluge::serialization::Value::makeNumber((int64_t{1} << 52) + 1));
		expect(decode_layered_lane(over, 384).error()).to_equal(AutomationError::OutOfRange);
		deluge::serialization::Value node_over = deluge::serialization::Value::makeMap();
		node_over.set("clipOffset", deluge::serialization::Value::makeNumber(5));
		deluge::serialization::Value nodes = deluge::serialization::Value::makeArray();
		deluge::serialization::Value node = deluge::serialization::Value::makeArray();
		node.append(deluge::serialization::Value::makeNumber(0));
		node.append(deluge::serialization::Value::makeNumber(0));
		node.append(deluge::serialization::Value::makeNumber(-(int64_t{1} << 53)));
		nodes.append(std::move(node));
		node_over.set("nodes", std::move(nodes));
		expect(decode_layered_lane(node_over, 384).error()).to_equal(AutomationError::OutOfRange);
	});
});
// clang-format on

int automation_codec_spec(int argc, char** const argv) {
	return CppSpec::parse(argc, argv).add_specs(automation_codec).exec().is_success() ? EXIT_SUCCESS : EXIT_FAILURE;
}
