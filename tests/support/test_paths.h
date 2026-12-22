#pragma once
// The paths the specs read and write. Their absolute values live in one generated source per tree
// (tests/support/cmake/test_paths.cmake), never in a compile's flags: a flag naming the checkout would make every
// compile it reaches differ between two checkouts of one commit, and neither could reuse the other's cached objects.
// The paths below the checkout's root are the same in every checkout, so they are spelled here.
#include <filesystem>

namespace deluge::test {

/// @brief The checkout's root directory.
std::filesystem::path repo_root();

/// @brief The tree's scratch directory, where the UI runners write their snapshots before diffing them.
std::filesystem::path got_dir();

/// @brief Where the host app library's objects are, for the specs that check what a host file links against. Defined
///        only in the host-app tree (tests/integration/ui/scenes).
std::filesystem::path app_object_dir();

/// @brief The golden root: everything a spec compares with lives under tests/golden/<consumer>/, and a spec names a
///        golden by its path under this root ("ui/gfx/oled/icons.pbm", "render/wavetable_pins/WTP_S8.WAV").
inline std::filesystem::path golden_root() {
	return repo_root() / "tests" / "golden";
}

/// @brief The tests directory.
inline std::filesystem::path tests_root() {
	return repo_root() / "tests";
}

/// @brief The level-2 UI scripts the shell runner plays.
inline std::filesystem::path ui_scripts_dir() {
	return repo_root() / "tests" / "ui-scripts" / "shell";
}

/// @brief The checked-in fixtures shared by several spec directories.
inline std::filesystem::path fixtures_root() {
	return repo_root() / "tests" / "fixtures";
}

} // namespace deluge::test
