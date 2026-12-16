#include "storage/make_folder.h"

#include "base/error.h"
#include "io/file.hpp"
#include "util/functions.h"
#include <cstddef>
#include <string_view>

namespace deluge::storage {

Error makeFolders(std::string_view path) {
	if (path.empty()) {
		return Error::UNSPECIFIED;
	}
	// Each level from the root down: a level already there is passed over, the first one the card refuses ends it.
	for (std::size_t end = path.find('/');; end = path.find('/', end + 1)) {
		const std::string_view level = path.substr(0, end);
		if (!level.empty()) {
			auto made = deluge::io::mkdir(level);
			if (!made.has_value() && made.error() != deluge::io::Status::EXISTS) {
				return delugeStatusToError(deluge::io::to_deluge_status(made.error()));
			}
		}
		if (end == std::string_view::npos) {
			return Error::NONE;
		}
	}
}

} // namespace deluge::storage
