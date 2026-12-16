module;

#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>
#include <variant>

export module deluge.music:scales;

import :pitch;
import :pitch_class_set;

/// @file
/// @brief Scales as data: each scale a definition (id, name, tuning, steps) in a registry, named at run time by a
///        ScaleId; the choices a song and the default-scale setting make between them; and the flash codes the default
///        scale is stored as.

export namespace deluge::music {

/// @brief The tuning every built-in scale is in: twelve equal steps to the octave.
inline constexpr std::string_view kTwelveEdo = "12-edo";

/// @brief A scale: its stable id (what files store), its display name, its tuning and its steps above the root.
struct ScaleDef {
	std::string_view id;     ///< stable, camelCase; what a song file names the scale by
	std::string_view name;   ///< what the display shows
	std::string_view tuning; ///< the tuning its steps count in: kTwelveEdo for every built-in
	PitchClassSet steps;     ///< its steps above the root, the root (0) included
};

/// @brief The most scales a registry holds: a ScaleSet's size.
inline constexpr std::size_t kMaxScales = 64;

class ScaleRegistry;
class ScaleSet;

/// @brief A scale in a registry. Only the registry makes one from a position, or reads its position back.
class ScaleId {
public:
	/// @brief The registry's first scale.
	constexpr ScaleId() = default;
	constexpr bool operator==(const ScaleId&) const = default;

private:
	friend class ScaleRegistry;
	friend class ScaleSet;
	friend struct std::hash<ScaleId>;
	constexpr explicit ScaleId(uint8_t index) : index_{index} {}
	uint8_t index_ = 0;
};

/// @brief A set of scales, such as the ones a song has disabled.
class ScaleSet {
public:
	constexpr void add(ScaleId id) { bits_.set(id.index_); }
	constexpr void remove(ScaleId id) { bits_.reset(id.index_); }
	[[nodiscard]] constexpr bool contains(ScaleId id) const { return bits_.test(id.index_); }
	[[nodiscard]] constexpr bool empty() const { return bits_.none(); }
	constexpr bool operator==(const ScaleSet&) const = default;

private:
	std::bitset<kMaxScales> bits_;
};

/// @brief The scales a firmware knows, in menu order.
class ScaleRegistry {
public:
	/// @param defs The scales, in menu order; at most kMaxScales, each id unique.
	constexpr explicit ScaleRegistry(std::span<const ScaleDef> defs) : defs_{defs} {}

	/// @brief Scale @p id's definition.
	[[nodiscard]] constexpr const ScaleDef& get(ScaleId id) const { return defs_[id.index_]; }
	/// @brief The scale whose stable id is @p id, or none.
	[[nodiscard]] constexpr std::optional<ScaleId> find(std::string_view id) const {
		for (std::size_t i = 0; i < defs_.size(); ++i) {
			if (defs_[i].id == id) {
				return ScaleId{static_cast<uint8_t>(i)};
			}
		}
		return std::nullopt;
	}
	/// @brief The scale whose steps are @p steps, or none (a user scale).
	[[nodiscard]] constexpr std::optional<ScaleId> match(PitchClassSet steps) const {
		for (std::size_t i = 0; i < defs_.size(); ++i) {
			if (defs_[i].steps == steps) {
				return ScaleId{static_cast<uint8_t>(i)};
			}
		}
		return std::nullopt;
	}
	/// @brief How many scales it holds.
	[[nodiscard]] constexpr std::size_t size() const { return defs_.size(); }
	/// @brief Its first scale in menu order.
	[[nodiscard]] static constexpr ScaleId first() { return ScaleId{0}; }
	/// @brief Every scale, in menu order.
	[[nodiscard]] constexpr auto ids() const {
		return std::views::iota(std::size_t{0}, defs_.size())
		       | std::views::transform([](std::size_t i) { return ScaleId{static_cast<uint8_t>(i)}; });
	}
	/// @brief @p id's place in menu order: a settings path's or a stored bit's index.
	[[nodiscard]] static constexpr std::size_t index_of(ScaleId id) { return id.index_; }
	/// @brief The scale at place @p index in menu order, or none past the end.
	[[nodiscard]] constexpr std::optional<ScaleId> at(std::size_t index) const {
		return index < defs_.size() ? std::optional{ScaleId{static_cast<uint8_t>(index)}} : std::nullopt;
	}

	/// @brief @p set as a number whose bit i is the scale at place i: the form a stored set of scales takes.
	[[nodiscard]] constexpr uint64_t bits_of(ScaleSet set) const;
	/// @brief The set whose scales are @p bits' set bits, by place; bits past the registry's size are ignored.
	[[nodiscard]] constexpr ScaleSet set_from_bits(uint64_t bits) const;

private:
	std::span<const ScaleDef> defs_;
};

constexpr uint64_t ScaleRegistry::bits_of(ScaleSet set) const {
	uint64_t bits = 0;
	for (std::size_t i = 0; i < defs_.size(); ++i) {
		if (set.contains(ScaleId{static_cast<uint8_t>(i)})) {
			bits |= uint64_t{1} << i;
		}
	}
	return bits;
}

constexpr ScaleSet ScaleRegistry::set_from_bits(uint64_t bits) const {
	ScaleSet set;
	for (std::size_t i = 0; i < defs_.size(); ++i) {
		if (((bits >> i) & 1U) != 0) {
			set.add(ScaleId{static_cast<uint8_t>(i)});
		}
	}
	return set;
}

/// @brief The built-in presets, in today's order.
inline constexpr std::array<ScaleDef, 16> kBuiltInScaleDefs{{
    // 7-note scales. The modes of the major scale, the original Deluge scales:
    {.id = "major", .name = "MAJOR", .tuning = kTwelveEdo, .steps = {0, 2, 4, 5, 7, 9, 11}},
    {.id = "minor", .name = "MINOR", .tuning = kTwelveEdo, .steps = {0, 2, 3, 5, 7, 8, 10}},
    {.id = "dorian", .name = "DORIAN", .tuning = kTwelveEdo, .steps = {0, 2, 3, 5, 7, 9, 10}},
    {.id = "phrygian", .name = "PHRYGIAN", .tuning = kTwelveEdo, .steps = {0, 1, 3, 5, 7, 8, 10}},
    {.id = "lydian", .name = "LYDIAN", .tuning = kTwelveEdo, .steps = {0, 2, 4, 6, 7, 9, 11}},
    {.id = "mixolydian", .name = "MIXOLYDIAN", .tuning = kTwelveEdo, .steps = {0, 2, 4, 5, 7, 9, 10}},
    {.id = "locrian", .name = "LOCRIAN", .tuning = kTwelveEdo, .steps = {0, 1, 3, 5, 6, 8, 10}},
    // Interval values from https://www.apassion4jazz.net/scales2.html; Launchpad and Lumi share several.
    {.id = "melodicMinor", .name = "MELODIC MINOR", .tuning = kTwelveEdo, .steps = {0, 2, 3, 5, 7, 9, 11}},
    {.id = "harmonicMinor", .name = "HARMONIC MINOR", .tuning = kTwelveEdo, .steps = {0, 2, 3, 5, 7, 8, 11}},
    {.id = "hungarianMinor", .name = "HUNGARIAN MINOR", .tuning = kTwelveEdo, .steps = {0, 2, 3, 6, 7, 8, 11}},
    {.id = "marva", .name = "MARVA", .tuning = kTwelveEdo, .steps = {0, 1, 4, 6, 7, 9, 11}},
    {.id = "arabian", .name = "ARABIAN", .tuning = kTwelveEdo, .steps = {0, 2, 4, 5, 6, 8, 10}},
    // 6-note scales:
    {.id = "wholeTone", .name = "WHOLE TONE", .tuning = kTwelveEdo, .steps = {0, 2, 4, 6, 8, 10}},
    {.id = "blues", .name = "BLUES", .tuning = kTwelveEdo, .steps = {0, 3, 5, 6, 7, 10}},
    // 5-note scales:
    {.id = "pentatonicMinor", .name = "PENTATONIC MINOR", .tuning = kTwelveEdo, .steps = {0, 3, 5, 7, 10}},
    {.id = "hirajoshi", .name = "HIRAJOSHI", .tuning = kTwelveEdo, .steps = {0, 2, 3, 7, 8}},
}};
static_assert(kBuiltInScaleDefs.size() <= kMaxScales);

/// @brief The registry of the built-in presets.
inline constexpr ScaleRegistry kBuiltInScales{kBuiltInScaleDefs};

/// @brief The registry of the built-in presets.
[[nodiscard]] constexpr const ScaleRegistry& built_in_scales() {
	return kBuiltInScales;
}

/// @brief Never defined: built_in_scale() calls it for an id no built-in has, which stops the compile.
void no_built_in_scale_has_this_id();

/// @brief The built-in scale whose stable id is @p id, at compile time: a missing id does not compile.
[[nodiscard]] consteval ScaleId built_in_scale(std::string_view id) {
	const std::optional<ScaleId> found = kBuiltInScales.find(id);
	if (!found) {
		no_built_in_scale_has_this_id();
		return ScaleId{};
	}
	return *found;
}

/// @brief The song's user scale, as a choice.
struct UserScale {
	constexpr bool operator==(const UserScale&) const = default;
};
/// @brief A preset drawn at random when a song starts, as the default scale.
struct RandomScale {
	constexpr bool operator==(const RandomScale&) const = default;
};
/// @brief No scale mode, as the default scale.
struct NoScale {
	constexpr bool operator==(const NoScale&) const = default;
};

/// @brief A scale a song can be in: a preset, or its user scale.
using ScaleChoice = std::variant<ScaleId, UserScale>;
/// @brief What the default-scale setting can hold.
using DefaultScale = std::variant<ScaleId, UserScale, RandomScale, NoScale>;

/// @brief The choice after (Up) or before (Down) @p choice: the presets in order, then the user scale, wrapping.
[[nodiscard]] ScaleChoice step_choice(const ScaleRegistry& registry, ScaleChoice choice, Direction direction);

/// @brief What the display shows for @p choice: a preset's name, or "USER", "RANDOM", "NONE".
[[nodiscard]] std::string_view choice_name(const ScaleRegistry& registry, const DefaultScale& choice);
/// @brief What the display shows for @p choice: a preset's name, or "USER".
[[nodiscard]] std::string_view choice_name(const ScaleRegistry& registry, const ScaleChoice& choice);

/// @brief @p disabled, with the registry's first scale enabled again if it disables every scale.
[[nodiscard]] ScaleSet with_one_enabled(const ScaleRegistry& registry, ScaleSet disabled);

/// @name The default scale's flash codes
/// Seven-note presets count from 0, six-note ones from 64 and five-note ones from 128, so a new scale of each size fits
/// in its range without moving a stored code.
/// @{
inline constexpr uint8_t kFlashCodeOffset6NoteScale = 64;
inline constexpr uint8_t kFlashCodeOffset5NoteScale = 128;
inline constexpr uint8_t kFlashCodeUserScale = 253;
inline constexpr uint8_t kFlashCodeRandomScale = 254;
inline constexpr uint8_t kFlashCodeNoScale = 255;
/// The official firmware's own codes for random and no scale, in its default-scale byte (flash_storage.cpp reads them).
inline constexpr uint8_t kOfficialFirmwareRandomScaleCode = 7;
inline constexpr uint8_t kOfficialFirmwareNoScaleCode = 8;
/// @}

/// @brief The flash code @p choice is stored as.
[[nodiscard]] uint8_t flash_code_of(const DefaultScale& choice);
/// @brief The default scale flash code @p code stands for; a code no scale has is no scale.
[[nodiscard]] DefaultScale default_scale_from_flash_code(uint8_t code);

} // namespace deluge::music

template <>
struct std::hash<deluge::music::ScaleId> {
	constexpr std::size_t operator()(deluge::music::ScaleId id) const noexcept { return id.index_; }
};
