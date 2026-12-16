module;

#include "serialization/semver.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <string_view>
#include <system_error>

module deluge.serialization.display_version;

namespace deluge::serialization {

namespace {

constexpr std::size_t kMaxCommit = 40;

void append_number(DisplayVersion& out, unsigned value) noexcept {
	std::array<char, 4> digits{};
	const auto [end, ec] = std::to_chars(digits.data(), digits.data() + digits.size(), value);
	if (ec == std::errc{}) {
		out.append({digits.data(), static_cast<std::size_t>(end - digits.data())});
	}
}

} // namespace

void DisplayVersion::append(std::string_view text) noexcept {
	const std::size_t count = std::min(text.size(), kCapacity - size_);
	std::ranges::copy(text.substr(0, count), chars_.begin() + static_cast<std::ptrdiff_t>(size_));
	size_ += count;
}

DisplayVersion display_version(SemVer version, std::string_view prerelease, bool is_release, std::string_view commit,
                               bool dirty) noexcept {
	DisplayVersion out;
	if (is_release) {
		out.append("c");
	}
	append_number(out, version.major);
	out.append(".");
	append_number(out, version.minor);
	out.append(".");
	append_number(out, version.patch);
	if (is_release) {
		return out;
	}
	out.append(prerelease);
	out.append("-");
	out.append(commit.substr(0, kMaxCommit));
	if (dirty) {
		out.append("-dirty");
	}
	return out;
}

} // namespace deluge::serialization
