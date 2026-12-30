/// @file
/// @brief The firmware version string the UI shows, held without the heap.
export module deluge.serialization.version:display;

import std.compat;
import :semver;

export namespace deluge::serialization::version {

/// @brief A firmware version string, held without the heap.
class DisplayVersion {
public:
	/// The longest string: "255.255.255", "-nightly", "-", a 40-hex commit and "-dirty", with room to spare.
	static constexpr std::size_t kCapacity = 72;

	/// @brief Appends @p text, as much of it as fits.
	void append(std::string_view text) noexcept;

	[[nodiscard]] constexpr std::string_view view() const noexcept { return {chars_.data(), size_}; }

private:
	std::array<char, kCapacity> chars_{};
	std::size_t size_ = 0;
};

/// @brief The firmware version string the UI shows.
///
/// A release build shows c<version>; any other shows <version><prerelease>-<commit>, with -dirty appended when the
/// work tree had changes. A commit longer than 40 characters is cut at 40.
/// @param version The release version.
/// @param prerelease "-<RELEASE_TYPE>", or empty.
/// @param is_release Whether this is a release build.
/// @param commit The commit the build was made from.
/// @param dirty Whether the work tree had uncommitted changes.
[[nodiscard]] DisplayVersion display_version(SemVer version, std::string_view prerelease, bool is_release,
                                             std::string_view commit, bool dirty) noexcept;

} // namespace deluge::serialization::version
