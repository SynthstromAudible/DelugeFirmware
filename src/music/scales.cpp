module;

#include "base/panic.h"

#include <algorithm>
#include <array>
#include <bit>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>
#include <utility>
#include <variant>

module deluge.music;

namespace deluge::music {

namespace {

/// @brief A built-in scale and the default-scale flash code it is stored as.
struct FlashCode {
	ScaleId id;
	uint8_t code;
};

/// The built-in presets in flash order, each with its code.
constexpr std::array<FlashCode, 16> kFlashCodes{{
    {.id = built_in_scale("major"), .code = 0},
    {.id = built_in_scale("minor"), .code = 1},
    {.id = built_in_scale("dorian"), .code = 2},
    {.id = built_in_scale("phrygian"), .code = 3},
    {.id = built_in_scale("lydian"), .code = 4},
    {.id = built_in_scale("mixolydian"), .code = 5},
    {.id = built_in_scale("locrian"), .code = 6},
    {.id = built_in_scale("melodicMinor"), .code = 7},
    {.id = built_in_scale("harmonicMinor"), .code = 8},
    {.id = built_in_scale("hungarianMinor"), .code = 9},
    {.id = built_in_scale("marva"), .code = 10},
    {.id = built_in_scale("arabian"), .code = 11},
    {.id = built_in_scale("wholeTone"), .code = kFlashCodeOffset6NoteScale},
    {.id = built_in_scale("blues"), .code = kFlashCodeOffset6NoteScale + 1},
    {.id = built_in_scale("pentatonicMinor"), .code = kFlashCodeOffset5NoteScale},
    {.id = built_in_scale("hirajoshi"), .code = kFlashCodeOffset5NoteScale + 1},
}};

/// @brief The place in the stepping order of @p choice: a preset's index, or the registry's size for the user scale.
std::size_t place_of(const ScaleRegistry& registry, ScaleChoice choice) {
	if (const ScaleId* id = std::get_if<ScaleId>(&choice)) {
		return ScaleRegistry::index_of(*id);
	}
	return registry.size();
}

} // namespace

ScaleChoice step_choice(const ScaleRegistry& registry, ScaleChoice choice, Direction direction) {
	const std::size_t places = registry.size() + 1;
	const std::size_t here = place_of(registry, choice);
	const std::size_t next = direction == Direction::Up ? (here + 1) % places : (here + places - 1) % places;
	if (const std::optional<ScaleId> id = registry.at(next)) {
		return *id;
	}
	return UserScale{};
}

std::string_view choice_name(const ScaleRegistry& registry, const DefaultScale& choice) {
	return std::visit(
	    [&registry]<typename T>(const T& c) -> std::string_view {
		    if constexpr (std::is_same_v<T, ScaleId>) {
			    return registry.get(c).name;
		    }
		    else if constexpr (std::is_same_v<T, UserScale>) {
			    return "USER";
		    }
		    else if constexpr (std::is_same_v<T, RandomScale>) {
			    return "RANDOM";
		    }
		    else {
			    return "NONE";
		    }
	    },
	    choice);
}

std::string_view choice_name(const ScaleRegistry& registry, const ScaleChoice& choice) {
	if (const ScaleId* id = std::get_if<ScaleId>(&choice)) {
		return registry.get(*id).name;
	}
	return "USER";
}

ScaleSet with_one_enabled(const ScaleRegistry& registry, ScaleSet disabled) {
	if (std::ranges::all_of(registry.ids(), [&disabled](ScaleId id) { return disabled.contains(id); })) {
		disabled.remove(ScaleRegistry::first());
	}
	return disabled;
}

uint8_t flash_code_of(const DefaultScale& choice) {
	if (const ScaleId* id = std::get_if<ScaleId>(&choice)) {
		const auto* found = std::ranges::find(kFlashCodes, *id, &FlashCode::id);
		return found != kFlashCodes.end() ? found->code : kFlashCodeNoScale;
	}
	if (std::holds_alternative<UserScale>(choice)) {
		return kFlashCodeUserScale;
	}
	if (std::holds_alternative<RandomScale>(choice)) {
		return kFlashCodeRandomScale;
	}
	return kFlashCodeNoScale;
}

DefaultScale default_scale_from_flash_code(uint8_t code) {
	if (const auto* found = std::ranges::find(kFlashCodes, code, &FlashCode::code); found != kFlashCodes.end()) {
		return found->id;
	}
	if (code == kFlashCodeUserScale) {
		return UserScale{};
	}
	if (code == kFlashCodeRandomScale) {
		return RandomScale{};
	}
	return NoScale{};
}

} // namespace deluge::music
