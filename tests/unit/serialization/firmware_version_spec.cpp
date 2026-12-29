
#include <string_view>

#include <cppspec.hpp>

import deluge.serialization.version;

// clang-format off
describe firmware_version("a document's firmware version", ${
	it("orders official releases by version, pre-releases first", _ {
		auto older = deluge::serialization::version::FirmwareVersion::parse("3.1.0-alpha");
		auto newer = deluge::serialization::version::FirmwareVersion::parse("3.1.0-alpha2");
		auto release = deluge::serialization::version::FirmwareVersion::parse("3.1.0");
		expect(older).to_be_less_than(newer);
		expect(newer).to_be_less_than(release);
	});

	it("counts every community version as newer than every official one", _ {
		expect(deluge::serialization::version::FirmwareVersion::parse("c1.0.0"))
		    .to_be_greater_than(deluge::serialization::version::FirmwareVersion::parse("4.1.4"));
	});

	it("reads an unparseable string as an unknown version", _ {
		expect(static_cast<int>(deluge::serialization::version::FirmwareVersion::parse("banana").type()))
		    .to_equal(static_cast<int>(deluge::serialization::version::FirmwareVersion::Type::Unknown));
	});

	it("reads an empty string as an unknown version, not the byte after it", _ {
		const std::string_view empty{"c1.0.0", 0};
		expect(static_cast<int>(deluge::serialization::version::FirmwareVersion::parse(empty).type()))
		    .to_equal(static_cast<int>(deluge::serialization::version::FirmwareVersion::Type::Unknown));
	});
});

CPPSPEC_SPEC(firmware_version)
