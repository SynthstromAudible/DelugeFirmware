module;

#include "serialization/semver.h"

module deluge.serialization.display_version;

import std.compat;

import deluge.base.text.number_format;

namespace deluge::serialization {

namespace {

constexpr std::size_t kMaxCommit = 40;

void append_number(DisplayVersion& out, uint8_t value) noexcept {
	std::array<char, 4> digits{};
	out.append(base::text::format_int(digits, value));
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
