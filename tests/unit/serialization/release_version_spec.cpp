#include "serialization/release_version.h"

#include <string>

#include <cppspec.hpp>

import deluge.serialization.version;

using namespace deluge::serialization;

// The spec tree configures no project version and no RELEASE_TYPE, so this is what such a tree reports.
// clang-format off
describe release_version("the release version this build was configured with", ${
	it("is 0.0.0 in a tree with no project version", _ {
		expect(static_cast<int>(kReleaseVersion.major)).to_equal(0);
		expect(static_cast<int>(kReleaseVersion.minor)).to_equal(0);
		expect(static_cast<int>(kReleaseVersion.patch)).to_equal(0);
	});

	it("has no prerelease and is not a release with RELEASE_TYPE unset", _ {
		expect(std::string{kPrerelease}).to_equal(std::string{});
		expect(kIsRelease).to_equal(false);
	});

	it("spells the short string c<version>", _ {
		expect(std::string{kReleaseShortString}).to_equal(std::string{"c0.0.0"});
	});

	it("is the community firmware version", _ {
		const version::FirmwareVersion current = current_firmware_version();
		expect(static_cast<int>(current.type())).to_equal(static_cast<int>(version::FirmwareVersion::Type::Community));
		expect(static_cast<int>(current.version().major)).to_equal(0);
		expect(static_cast<int>(current.version().minor)).to_equal(0);
		expect(static_cast<int>(current.version().patch)).to_equal(0);
	});
});

CPPSPEC_SPEC(release_version)
