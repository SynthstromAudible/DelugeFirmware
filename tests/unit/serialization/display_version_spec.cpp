#include <cppspec.hpp>

#include <string>

import deluge.serialization.display_version;

namespace ds = deluge::serialization;

namespace {
std::string shown(const deluge::serialization::DisplayVersion& version) {
	return std::string{version.view()};
}
} // namespace

// clang-format off
describe display_version("the firmware version string the UI shows", ${
	it("is c<version> on a release, dirty or not", _ {
		expect(shown(ds::display_version({1, 4, 0}, "", true, "abc1234", true))).to_equal(std::string{"c1.4.0"});
	});

	it("is <version><prerelease>-<commit> otherwise", _ {
		expect(shown(ds::display_version({1, 4, 0}, "-dev", false, "abc1234", false)))
		    .to_equal(std::string{"1.4.0-dev-abc1234"});
	});

	it("appends -dirty when the work tree had changes", _ {
		expect(shown(ds::display_version({1, 4, 0}, "-alpha", false, "530db0219", true)))
		    .to_equal(std::string{"1.4.0-alpha-530db0219-dirty"});
	});

	it("has no prerelease with RELEASE_TYPE unset (the host sim)", _ {
		expect(shown(ds::display_version({1, 4, 0}, "", false, "test", false))).to_equal(std::string{"1.4.0-test"});
	});

	it("fits the longest version, prerelease, a 40-hex commit and -dirty", _ {
		const std::string commit(40, 'f');
		expect(shown(ds::display_version({255, 255, 255}, "-nightly", false, commit, true)))
		    .to_equal("255.255.255-nightly-" + commit + "-dirty");
	});

	it("cuts a commit longer than 40 at 40", _ {
		expect(shown(ds::display_version({1, 0, 0}, "", false, std::string(45, 'a'), false)))
		    .to_equal("1.0.0-" + std::string(40, 'a'));
	});
});

CPPSPEC_SPEC(display_version)
