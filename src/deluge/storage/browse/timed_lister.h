#pragma once

/// @file
/// @brief A lister whose job out gives up on the card by a deadline, for the engines that wake the app loop for it.

#include "ui/scenes/bind/ports/lister.h"

#include <cstdint>

namespace deluge::storage {

/// @brief A `Lister` whose job out gives up on the card by a deadline: an engine that lists through one asks the app
///        loop to run it again by then, so a listing that never answers is still seen to end.
class TimedLister : public deluge::ui::scenes::bind::Lister {
public:
	/// @return When the job out gives up on the card, on the app loop's clock; `runtime::kNever` with no job out.
	[[nodiscard]] virtual uint64_t waitDeadlineUs() const = 0;
};

} // namespace deluge::storage
