#include "support/test_paths.h"

namespace deluge::test {

std::filesystem::path repo_root() {
	return ".";
}

std::filesystem::path got_dir() {
	return ".robin/out/got";
}

} // namespace deluge::test
