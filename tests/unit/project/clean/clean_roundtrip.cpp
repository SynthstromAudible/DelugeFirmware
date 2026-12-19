// clean_roundtrip <song or directory>... — the clean-roundtrip gate over songs on disk, built from the model and
// serialization libraries only. Prints one line per song (one per field its clean load clamped, and its stream loads'
// peak); exits 0 when every song passes (files that hold no song are skipped), 1 when one does not, 77 when there are
// no songs.
#include "clean/clean_check.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <ios>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {
std::string extension_of(const fs::path& path) {
	std::string extension = path.extension().string();
	std::ranges::transform(extension, extension.begin(), [](unsigned char c) { return std::tolower(c); });
	return extension;
}
/// Whether @p path is a preset: a file under a SYNTHS or KITS folder.
bool is_preset(const fs::path& path) {
	return std::ranges::any_of(path.parent_path(),
	                           [](const fs::path& part) { return part == "SYNTHS" || part == "KITS"; });
}
std::string read(const fs::path& path) {
	std::ifstream in(path, std::ios::binary);
	std::stringstream text;
	text << in.rdbuf();
	return text.str();
}
} // namespace

int main(int argc, char** argv) {
	std::vector<fs::path> songs;
	for (int i = 1; i < argc; i++) {
		const fs::path root = argv[i];
		if (fs::is_directory(root)) {
			for (const auto& entry : fs::recursive_directory_iterator(root)) {
				const std::string extension = extension_of(entry.path());
				if (entry.is_regular_file() && (extension == ".xml" || extension == ".json")) {
					songs.push_back(entry.path());
				}
			}
		}
		else {
			songs.push_back(root);
		}
	}
	std::ranges::sort(songs);
	int checked = 0;
	int failed = 0;
	std::size_t largest_peak = 0;
	fs::path largest;
	for (const fs::path& song : songs) {
		const bool json = extension_of(song) == ".json";
		auto result = is_preset(song) ? deluge::project::check_clean_preset(read(song), json)
		                              : deluge::project::check_clean(read(song), json);
		// A preset the parser refuses is one the firmware cannot load either: there is nothing to check.
		if (!result
		    && (result.error() == "has no song" || result.error() == "has no preset"
		        || (is_preset(song) && result.error() == "does not parse"))) {
			std::printf("SKIP    %s (%s)\n", song.c_str(), result.error().c_str());
			continue;
		}
		++checked;
		if (!result) {
			++failed;
			std::printf("FAIL    %s: %s\n", song.c_str(), result.error().c_str());
			continue;
		}
		std::printf("OK      %s (%zu presets, %zu clamped)\n", song.c_str(), result->presets, result->clamped.size());
		for (const std::string& path : result->clamped) {
			std::printf("CLAMPED %s: %s\n", song.c_str(), path.c_str());
		}
		std::printf("PEAK    %s %zu\n", song.c_str(), result->peak_bytes);
		if (result->peak_bytes > largest_peak) {
			largest_peak = result->peak_bytes;
			largest = song;
		}
	}
	std::printf("%s\nOK=%d FAIL=%d\n", std::string(60, '=').c_str(), checked - failed, failed);
	std::printf("PEAK-LARGEST %zu bytes (%s)\n", largest_peak, largest.c_str());
	if (checked == 0) {
		return 77;
	}
	return failed == 0 ? 0 : 1;
}
