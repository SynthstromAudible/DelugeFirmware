module deluge.ui.gfx.oled.icons;
import std.compat;

import deluge.ui.gfx.oled.canvas;

namespace deluge::ui::gfx::oled::icons {

namespace {
/// @brief An icon over @p data, @p num_bytes_tall bytes per column.
/// @param data The icon's columns, column-major, @p num_bytes_tall bytes each.
/// @param num_bytes_tall Bytes per column.
/// @return The icon, @p data's size / @p num_bytes_tall columns wide and 8 * @p num_bytes_tall rows tall.
template <std::size_t N>
consteval Icon make_icon(const std::array<uint8_t, N>& data, uint8_t num_bytes_tall) noexcept {
	return Icon{.data = data.data(),
	            .width = static_cast<uint8_t>(N / num_bytes_tall),
	            .height = static_cast<uint8_t>(num_bytes_tall * 8),
	            .num_bytes_tall = num_bytes_tall};
}
} // namespace

// Each icon's bytes are a `constexpr` array: a const variable in a module implementation unit has internal linkage,
// so each is emitted once, here, and only its `Icon` is visible to importers.

constexpr std::array<uint8_t, 36> kSyncTypeTripletsData{
    0b00000000, 0b00001000, //
    0b00000000, 0b00011100, //
    0b00000000, 0b00011100, //
    0b11111100, 0b00001111, //
    0b00001100, 0b00000000, //
    0b00001100, 0b00000000, //
    0b00001100, 0b00000000, //
    0b00001100, 0b00001000, //
    0b00001100, 0b00011100, //
    0b00001100, 0b00011100, //
    0b11111100, 0b00001111, //
    0b00001100, 0b00000000, //
    0b00001100, 0b00000000, //
    0b00001100, 0b00000000, //
    0b00001100, 0b00001000, //
    0b00001100, 0b00011100, //
    0b00001100, 0b00011100, //
    0b11111100, 0b00001111, //
};
const Icon sync_type_triplets = make_icon(kSyncTypeTripletsData, 2);

constexpr std::array<uint8_t, 26> kSyncTypeDottedData{
    0b00000000, 0b00000000, //
    0b00000000, 0b00000000, //
    0b00000000, 0b00000000, //
    0b00000000, 0b00001100, //
    0b00000000, 0b00011110, //
    0b00000000, 0b00011110, //
    0b00000000, 0b00011110, //
    0b00000000, 0b00001110, //
    0b11111100, 0b00000111, //
    0b00000000, 0b00000000, //
    0b00000000, 0b00000000, //
    0b00000000, 0b00000110, //
    0b00000000, 0b00000110, //
};
const Icon sync_type_dotted = make_icon(kSyncTypeDottedData, 2);

constexpr std::array<uint8_t, 12> kSyncTypeEvenData{
    0b00000000, 0b00001100, //
    0b00000000, 0b00011110, //
    0b00000000, 0b00011110, //
    0b00000000, 0b00011110, //
    0b00000000, 0b00001110, //
    0b11111100, 0b00000111, //
};
const Icon sync_type_even = make_icon(kSyncTypeEvenData, 2);

constexpr std::array<uint8_t, 42> kSwitcherOffData{
    0b11100000, 0b00000011, //
    0b11110000, 0b00000111, //
    0b11111000, 0b00001111, //
    0b11111000, 0b00001111, //
    0b11111000, 0b00001111, //
    0b11111000, 0b00001111, //
    0b11111000, 0b00001111, //
    0b11110000, 0b00000111, //
    0b11100000, 0b00000011, //
    0b00000000, 0b00000000, //
    0b00001000, 0b00001000, //
    0b00001000, 0b00001000, //
    0b00001000, 0b00001000, //
    0b00001000, 0b00001000, //
    0b00001000, 0b00001000, //
    0b00001000, 0b00001000, //
    0b00001000, 0b00001000, //
    0b00001000, 0b00001000, //
    0b00001000, 0b00001000, //
    0b00010000, 0b00000100, //
    0b11100000, 0b00000011, //
};
const Icon switcher_off = make_icon(kSwitcherOffData, 2);

constexpr std::array<uint8_t, 42> kSwitcherOnData{
    0b10100000, 0b00000010, //
    0b01010000, 0b00000101, //
    0b10101000, 0b00001010, //
    0b01010000, 0b00000101, //
    0b10101000, 0b00001010, //
    0b01010000, 0b00000101, //
    0b10101000, 0b00001010, //
    0b01010000, 0b00000101, //
    0b10101000, 0b00001010, //
    0b01010000, 0b00000101, //
    0b00001000, 0b00001000, //
    0b00000000, 0b00000000, //
    0b11100000, 0b00000011, //
    0b11110000, 0b00000111, //
    0b11111000, 0b00001111, //
    0b11111000, 0b00001111, //
    0b11111000, 0b00001111, //
    0b11111000, 0b00001111, //
    0b11111000, 0b00001111, //
    0b11110000, 0b00000111, //
    0b11100000, 0b00000011, //
};
const Icon switcher_on = make_icon(kSwitcherOnData, 2);

constexpr std::array<uint8_t, 42> kArpModeUpData{
    0b00000000, 0b11100000, //
    0b00000000, 0b11100000, //
    0b00000000, 0b11100000, //
    0b00000000, 0b11100000, //
    0b00000000, 0b11111100, //
    0b00000000, 0b01111100, //
    0b00000000, 0b00111100, //
    0b00000000, 0b00011100, //
    0b10000000, 0b00011111, //
    0b10000000, 0b00001111, //
    0b10000000, 0b00000111, //
    0b10000000, 0b00000011, //
    0b11110000, 0b00000001, //
    0b11110000, 0b00000001, //
    0b11110000, 0b00000000, //
    0b01110000, 0b00000000, //
    0b00111110, 0b00000000, //
    0b00011110, 0b00000000, //
    0b00011110, 0b00000000, //
    0b00001110, 0b00000000, //
    0b00000110, 0b00000000, //
};
const Icon arp_mode_up = make_icon(kArpModeUpData, 2);

constexpr std::array<uint8_t, 46> kArpModeUpDownData{
    0b00000000, 0b00111100, //
    0b00000000, 0b00111100, //
    0b00000000, 0b00111100, //
    0b10000000, 0b00011111, //
    0b10000000, 0b00001111, //
    0b10000000, 0b00000111, //
    0b11110000, 0b00000011, //
    0b11110000, 0b00000001, //
    0b11110000, 0b00000000, //
    0b01111100, 0b00000000, //
    0b00111100, 0b00000000, //
    0b00000000, 0b00000000, //
    0b00111100, 0b00000000, //
    0b01111100, 0b00000000, //
    0b11110000, 0b00000000, //
    0b11110000, 0b00000001, //
    0b11110000, 0b00000011, //
    0b10000000, 0b00000111, //
    0b10000000, 0b00001111, //
    0b10000000, 0b00011111, //
    0b00000000, 0b00111100, //
    0b00000000, 0b00111100, //
    0b00000000, 0b00111100, //
};
const Icon arp_mode_up_down = make_icon(kArpModeUpDownData, 2);

constexpr std::array<uint8_t, 42> kArpModeWalkData{
    0b00000000, 0b01110000, //
    0b00000000, 0b01110000, //
    0b00000000, 0b01110000, //
    0b00000000, 0b01110000, //
    0b00000000, 0b01110000, //
    0b00000000, 0b00000111, //
    0b00000000, 0b00000111, //
    0b00000000, 0b00000111, //
    0b00000000, 0b00000111, //
    0b00000000, 0b00000111, //
    0b00011100, 0b00000000, //
    0b00011100, 0b00000000, //
    0b00011100, 0b00000000, //
    0b00011100, 0b00000000, //
    0b00011100, 0b00000000, //
    0b00011100, 0b00000000, //
    0b11000000, 0b00000001, //
    0b11000000, 0b00000001, //
    0b11000000, 0b00000001, //
    0b11000000, 0b00000001, //
    0b11000000, 0b00000001, //
};
const Icon arp_mode_walk = make_icon(kArpModeWalkData, 2);

constexpr std::array<uint8_t, 28> kArpModeCustomData{
    0b00000000, 0b00011110, //
    0b00000000, 0b00010010, //
    0b11111100, 0b11110011, //
    0b11111100, 0b11110011, //
    0b00000000, 0b00010010, //
    0b00000000, 0b00011110, //
    0b00000000, 0b00000000, //
    0b00000000, 0b00000000, //
    0b11100000, 0b00000001, //
    0b00100000, 0b00000001, //
    0b00111100, 0b11111111, //
    0b00111100, 0b11111111, //
    0b00100000, 0b00000001, //
    0b11100000, 0b00000001, //
};
const Icon arp_mode_custom = make_icon(kArpModeCustomData, 2);

constexpr std::array<uint8_t, 26> kLockedBigData{
    0b11000000, 0b00011111, //
    0b01000000, 0b00010000, //
    0b01111100, 0b00010000, //
    0b01000010, 0b00010000, //
    0b01000010, 0b00010000, //
    0b01000010, 0b00010000, //
    0b01000010, 0b00010111, //
    0b01000010, 0b00010000, //
    0b01000010, 0b00010000, //
    0b01000010, 0b00010000, //
    0b01111100, 0b00010000, //
    0b01000000, 0b00010000, //
    0b11000000, 0b00011111, //
};
const Icon locked_big = make_icon(kLockedBigData, 2);

constexpr std::array<uint8_t, 38> kUnlockedBigData{
    0b11000000, 0b00011111, //
    0b01000000, 0b00010000, //
    0b01000000, 0b00010000, //
    0b01000000, 0b00010000, //
    0b01000000, 0b00010000, //
    0b01000000, 0b00010000, //
    0b01000000, 0b00010111, //
    0b01000000, 0b00010000, //
    0b01000000, 0b00010000, //
    0b01000000, 0b00010000, //
    0b01111100, 0b00010000, //
    0b01000010, 0b00010000, //
    0b11000010, 0b00011111, //
    0b00000010, 0b00000000, //
    0b00000010, 0b00000000, //
    0b00000010, 0b00000000, //
    0b00000010, 0b00000000, //
    0b00000010, 0b00000000, //
    0b01111100, 0b00000000, //
};
const Icon unlocked_big = make_icon(kUnlockedBigData, 2);

constexpr std::array<uint8_t, 40> kDiceData{
    0b11110000, 0b00000000, //
    0b10011000, 0b00000001, //
    0b10011100, 0b00000011, //
    0b11111110, 0b00000111, //
    0b11111111, 0b00001111, //
    0b10011001, 0b00001001, //
    0b10011001, 0b00001001, //
    0b11111111, 0b00001111, //
    0b00011110, 0b00000000, //
    0b11001100, 0b01111111, //
    0b11101000, 0b11111111, //
    0b01100000, 0b11111110, //
    0b01100000, 0b11111110, //
    0b11100000, 0b11111111, //
    0b11100000, 0b11111111, //
    0b11100000, 0b11111111, //
    0b11100000, 0b11001111, //
    0b11100000, 0b11001111, //
    0b11100000, 0b11111111, //
    0b11000000, 0b01111111, //
};
const Icon dice = make_icon(kDiceData, 2);

constexpr std::array<uint8_t, 50> kSineData{
    0b11000000, 0b00000001, //
    0b11110000, 0b00000001, //
    0b01111100, 0b00000000, //
    0b00011110, 0b00000000, //
    0b00000111, 0b00000000, //
    0b00000011, 0b00000000, //
    0b00000011, 0b00000000, //
    0b00000011, 0b00000000, //
    0b00000111, 0b00000000, //
    0b00011110, 0b00000000, //
    0b01111100, 0b00000000, //
    0b11110000, 0b00000001, //
    0b11000000, 0b00000111, //
    0b00000000, 0b00011111, //
    0b00000000, 0b00111100, //
    0b00000000, 0b01110000, //
    0b00000000, 0b11100000, //
    0b00000000, 0b11000000, //
    0b00000000, 0b11000000, //
    0b00000000, 0b11000000, //
    0b00000000, 0b11100000, //
    0b00000000, 0b01110000, //
    0b00000000, 0b00111100, //
    0b00000000, 0b00011111, //
    0b00000000, 0b00000111, //
};
const Icon sine = make_icon(kSineData, 2);

constexpr std::array<uint8_t, 50> kTriangleData{
    0b11100000, 0b00000000, //
    0b01110000, 0b00000000, //
    0b00111000, 0b00000000, //
    0b00011100, 0b00000000, //
    0b00001110, 0b00000000, //
    0b00000111, 0b00000000, //
    0b00001110, 0b00000000, //
    0b00011100, 0b00000000, //
    0b00111000, 0b00000000, //
    0b01110000, 0b00000000, //
    0b11100000, 0b00000000, //
    0b11000000, 0b00000001, //
    0b10000000, 0b00000011, //
    0b00000000, 0b00000111, //
    0b00000000, 0b00001110, //
    0b00000000, 0b00011100, //
    0b00000000, 0b00111000, //
    0b00000000, 0b01110000, //
    0b00000000, 0b11100000, //
    0b00000000, 0b01110000, //
    0b00000000, 0b00111000, //
    0b00000000, 0b00011100, //
    0b00000000, 0b00001110, //
    0b00000000, 0b00000111, //
    0b10000000, 0b00000011, //

};
const Icon triangle = make_icon(kTriangleData, 2);

constexpr std::array<uint8_t, 46> kSquareData{
    0b11111111, 0b00000001, //
    0b11111111, 0b00000001, //
    0b00000011, 0b00000000, //
    0b00000011, 0b00000000, //
    0b00000011, 0b00000000, //
    0b00000011, 0b00000000, //
    0b00000011, 0b00000000, //
    0b00000011, 0b00000000, //
    0b00000011, 0b00000000, //
    0b00000011, 0b00000000, //
    0b00000011, 0b00000000, //
    0b11111111, 0b11111111, //
    0b11111111, 0b11111111, //
    0b00000000, 0b11000000, //
    0b00000000, 0b11000000, //
    0b00000000, 0b11000000, //
    0b00000000, 0b11000000, //
    0b00000000, 0b11000000, //
    0b00000000, 0b11000000, //
    0b00000000, 0b11000000, //
    0b00000000, 0b11000000, //
    0b00000000, 0b11111111, //
    0b00000000, 0b11111111, //
};
const Icon square = make_icon(kSquareData, 2);

constexpr std::array<uint8_t, 50> kSawData{
    0b00000000, 0b00000011, //
    0b10000000, 0b00000001, //
    0b10000000, 0b00000001, //
    0b11000000, 0b00000000, //
    0b01100000, 0b00000000, //
    0b01100000, 0b00000000, //
    0b00110000, 0b00000000, //
    0b00011000, 0b00000000, //
    0b00011000, 0b00000000, //
    0b00001100, 0b00000000, //
    0b00000110, 0b00000000, //
    0b00000110, 0b00000000, //
    0b11111111, 0b11111111, //
    0b11111111, 0b11111111, //
    0b00000000, 0b11000000, //
    0b00000000, 0b01100000, //
    0b00000000, 0b01100000, //
    0b00000000, 0b00110000, //
    0b00000000, 0b00011000, //
    0b00000000, 0b00011000, //
    0b00000000, 0b00001100, //
    0b00000000, 0b00000110, //
    0b00000000, 0b00000110, //
    0b00000000, 0b00000011, //
    0b10000000, 0b00000001, //
};
const Icon saw = make_icon(kSawData, 2);

constexpr std::array<uint8_t, 50> kSampleHoldData{
    0b00000000, 0b00000011, //
    0b00000000, 0b00000011, //
    0b00000000, 0b00000011, //
    0b00000000, 0b00000011, //
    0b11111111, 0b00000011, //
    0b11111111, 0b00000011, //
    0b00000011, 0b00000000, //
    0b00000011, 0b00000000, //
    0b00000011, 0b00000000, //
    0b11111111, 0b00011111, //
    0b11111111, 0b00011111, //
    0b00000000, 0b00011000, //
    0b00000000, 0b00011000, //
    0b00000000, 0b00011000, //
    0b00000000, 0b11111000, //
    0b00000000, 0b11111000, //
    0b00000000, 0b11000000, //
    0b00000000, 0b11000000, //
    0b00000000, 0b11000000, //
    0b11100000, 0b11111111, //
    0b11100000, 0b11111111, //
    0b01100000, 0b00000000, //
    0b01100000, 0b00000000, //
    0b01100000, 0b00000000, //
    0b01100000, 0b00000000, //
};
const Icon sample_hold = make_icon(kSampleHoldData, 2);

constexpr std::array<uint8_t, 50> kRandomWalkData{
    0b00000000, 0b00000110, //
    0b00000000, 0b00000110, //
    0b00000000, 0b00000110, //
    0b00000000, 0b00000110, //
    0b00000000, 0b00000110, //
    0b00000000, 0b00000011, //
    0b00000000, 0b00000011, //
    0b00000000, 0b00000011, //
    0b11000000, 0b00000000, //
    0b11000000, 0b00000000, //
    0b11000000, 0b00000000, //
    0b11000000, 0b00000000, //
    0b11000000, 0b00000000, //
    0b11000000, 0b00000000, //
    0b00000000, 0b00000011, //
    0b00000000, 0b00000011, //
    0b10000000, 0b00000001, //
    0b10000000, 0b00000001, //
    0b10000000, 0b00000001, //
    0b10000000, 0b00000001, //
    0b10000000, 0b00000001, //
    0b10000000, 0b00000001, //
    0b10000000, 0b00000001, //
    0b01100000, 0b00000000, //
    0b01100000, 0b00000000, //
};
const Icon random_walk = make_icon(kRandomWalkData, 2);

constexpr std::array<uint8_t, 50> kWarblerData{
    0b10000000, 0b00000001, //
    0b10000000, 0b00000001, //
    0b10000000, 0b00000001, //
    0b10000000, 0b00000001, //
    0b00000000, 0b00000011, //
    0b10000000, 0b00000001, //
    0b10000000, 0b00000001, //
    0b10000000, 0b00000001, //
    0b10000000, 0b00000001, //
    0b10000000, 0b00000001, //
    0b00000000, 0b00000011, //
    0b00000000, 0b00000011, //
    0b10000000, 0b00000001, //
    0b10000000, 0b00000001, //
    0b10000000, 0b00000001, //
    0b10000000, 0b00000001, //
    0b00000000, 0b00000011, //
    0b00000000, 0b00000011, //
    0b00000000, 0b00000011, //
    0b00000000, 0b00000110, //
    0b00000000, 0b00000011, //
    0b00000000, 0b00000011, //
    0b10000000, 0b00000001, //
    0b10000000, 0b00000001, //
    0b10000000, 0b00000001, //
};
const Icon warbler = make_icon(kWarblerData, 2);

constexpr std::array<uint8_t, 19> kDirectionData{
    0b00011000, //
    0b00011000, //
    0b00011000, //
    0b00011000, //
    0b00011000, //
    0b00011000, //
    0b00011000, //
    0b00011000, //
    0b00011000, //
    0b00011000, //
    0b00011000, //
    0b00011000, //
    0b00011000, //
    0b00011000, //
    0b10011001, //
    0b11011011, //
    0b01111110, //
    0b00111100, //
    0b00011000, //
};
const Icon direction = make_icon(kDirectionData, 1);

constexpr std::array<uint8_t, 42> kKnobArcData{
    0b00000000, 0b00111111, //
    0b11000000, 0b00000000, //
    0b00100000, 0b00000000, //
    0b00010000, 0b00000000, //
    0b00001000, 0b00000000, //
    0b00000100, 0b00000000, //
    0b00000100, 0b00000000, //
    0b00000010, 0b00000000, //
    0b00000010, 0b00000000, //
    0b00000010, 0b00000000, //
    0b00000010, 0b00000000, //
    0b00000010, 0b00000000, //
    0b00000010, 0b00000000, //
    0b00000010, 0b00000000, //
    0b00000100, 0b00000000, //
    0b00000100, 0b00000000, //
    0b00001000, 0b00000000, //
    0b00010000, 0b00000000, //
    0b00100000, 0b00000000, //
    0b11000000, 0b00000000, //
    0b00000000, 0b00111111, //
};
const Icon knob_arc = make_icon(kKnobArcData, 2);

constexpr std::array<uint8_t, 17> kInfinityData{
    0b00011100, //
    0b00100010, //
    0b01000001, //
    0b01000001, //
    0b01000001, //
    0b00100011, //
    0b00000110, //
    0b00001100, //
    0b00001100, //
    0b00011000, //
    0b00110000, //
    0b01100010, //
    0b01000001, //
    0b01000001, //
    0b01000001, //
    0b00100010, //
    0b00011100, //
};
const Icon infinity = make_icon(kInfinityData, 1);

constexpr std::array<uint8_t, 50> kSampleData{
    0b00000000, 0b00000000, //
    0b00000000, 0b00000000, //
    0b11100000, 0b00000011, //
    0b11100000, 0b00000011, //
    0b11100000, 0b00000011, //
    0b00000000, 0b00000000, //
    0b00000000, 0b00000000, //
    0b00000000, 0b00000000, //
    0b11111100, 0b00011111, //
    0b11111100, 0b00011111, //
    0b11111100, 0b00011111, //
    0b00000000, 0b00000000, //
    0b00000000, 0b00000000, //
    0b00000000, 0b00000000, //
    0b11111111, 0b01111111, //
    0b11111111, 0b01111111, //
    0b11111111, 0b01111111, //
    0b00000000, 0b00000000, //
    0b00000000, 0b00000000, //
    0b00000000, 0b00000000, //
    0b11110000, 0b00000111, //
    0b11110000, 0b00000111, //
    0b11110000, 0b00000111, //
    0b00000000, 0b00000000, //
    0b00000000, 0b00000000, //
};
const Icon sample = make_icon(kSampleData, 2);

constexpr std::array<uint8_t, 50> kWavetableData{
    0b00000000, 0b00000000, //
    0b00000000, 0b00000000, //
    0b00000000, 0b00001110, //
    0b00000000, 0b00000111, //
    0b10000000, 0b00000011, //
    0b11000000, 0b00000001, //
    0b11100000, 0b00000000, //
    0b11100000, 0b00000000, //
    0b11000000, 0b00000001, //
    0b10000000, 0b00000011, //
    0b00001111, 0b00000111, //
    0b00001111, 0b00001110, //
    0b00000011, 0b00011100, //
    0b00000011, 0b00111000, //
    0b00000011, 0b01110000, //
    0b01111111, 0b11100000, //
    0b01111111, 0b11000000, //
    0b01100000, 0b11100000, //
    0b01100000, 0b01110000, //
    0b01100000, 0b00111000, //
    0b01111000, 0b00011100, //
    0b01111000, 0b00001100, //
    0b00000000, 0b00000100, //
    0b00000000, 0b00000000, //
    0b00000000, 0b00000000, //
};
const Icon wavetable = make_icon(kWavetableData, 2);

constexpr std::array<uint8_t, 50> kInputData{
    0b00000000, 0b00000000, //
    0b00000000, 0b00000000, //
    0b10100000, 0b00000011, //
    0b10100000, 0b00000111, //
    0b10111101, 0b00110111, //
    0b10111101, 0b01110111, //
    0b10100000, 0b11100111, //
    0b10100000, 0b11000011, //
    0b00000000, 0b11000000, //
    0b00000000, 0b11000000, //
    0b00000000, 0b11000000, //
    0b00000000, 0b11000000, //
    0b00000000, 0b11100000, //
    0b11111100, 0b01111111, //
    0b11111110, 0b00111111, //
    0b00000111, 0b00000000, //
    0b00000011, 0b00000000, //
    0b00000011, 0b00000000, //
    0b00000011, 0b00000000, //
    0b00000011, 0b00000000, //
    0b00000111, 0b00000000, //
    0b11111110, 0b00000111, //
    0b11111100, 0b00000111, //
    0b00000000, 0b00000000, //
    0b00000000, 0b00000000, //
};
const Icon input = make_icon(kInputData, 2);

constexpr std::array<uint8_t, 30> kMicData{
    0b10000000, 0b00000111, //
    0b10000000, 0b00001111, //
    0b00000000, 0b00011000, //
    0b00000000, 0b00011000, //
    0b11111110, 0b00011000, //
    0b11111111, 0b00011001, //
    0b11111111, 0b11111001, //
    0b11111111, 0b11111001, //
    0b11111111, 0b11111001, //
    0b11111111, 0b00011001, //
    0b11111110, 0b00011000, //
    0b00000000, 0b00011000, //
    0b00000000, 0b00011000, //
    0b10000000, 0b00001111, //
    0b10000000, 0b00000111, //
};
const Icon mic = make_icon(kMicData, 2);

constexpr std::array<uint8_t, 38> kFolderBigData{
    0b11110000, 0b00011111, //
    0b00010000, 0b00100000, //
    0b00010000, 0b00100000, //
    0b00010000, 0b00100000, //
    0b00010000, 0b00100000, //
    0b00010000, 0b00100000, //
    0b00010000, 0b00100000, //
    0b00010000, 0b00100000, //
    0b00011000, 0b00100000, //
    0b00010100, 0b00100000, //
    0b00010100, 0b00100000, //
    0b00010100, 0b00100000, //
    0b00001100, 0b00100000, //
    0b00000100, 0b00100000, //
    0b00000100, 0b00100000, //
    0b00000100, 0b00100000, //
    0b00000100, 0b00100000, //
    0b00000100, 0b00100000, //
    0b11111000, 0b00011111, //
};
const Icon folder_big = make_icon(kFolderBigData, 2);

constexpr std::array<uint8_t, 18> kLoopPointData{
    0b00010000, //
    0b00111000, //
    0b01111100, //
    0b11010110, //
    0b10010010, //
    0b00010000, //
    0b00010000, //
    0b00010000, //
    0b00010000, //
    0b00010000, //
    0b00010000, //
    0b00010000, //
    0b00010000, //
    0b00010000, //
    0b00010000, //
    0b00010000, //
    0b00010000, //
    0b00010000, //
};
const Icon loop_point = make_icon(kLoopPointData, 1);

constexpr std::array<uint8_t, 46> kSampleModeLoopData{
    0b11000000, 0b00000111, //
    0b00100000, 0b00001000, //
    0b00000000, 0b00001000, //
    0b00000000, 0b00001000, //
    0b00100000, 0b00001000, //
    0b01110000, 0b00001000, //
    0b11111000, 0b00001000, //
    0b11111100, 0b00001001, //
    0b00100000, 0b00001000, //
    0b00100000, 0b00001000, //
    0b00100000, 0b00001000, //
    0b00100000, 0b00001000, //
    0b00100000, 0b00001000, //
    0b00100000, 0b00001000, //
    0b00100000, 0b00001000, //
    0b00100000, 0b01111111, //
    0b00100000, 0b00111110, //
    0b00100000, 0b00011100, //
    0b00100000, 0b00001000, //
    0b00100000, 0b00000000, //
    0b00100000, 0b00000000, //
    0b00100000, 0b00001000, //
    0b11000000, 0b00000111, //
};
const Icon sample_mode_loop = make_icon(kSampleModeLoopData, 2);

constexpr std::array<uint8_t, 46> kSampleModeOnceData{
    0b11110000, 0b00011111, //
    0b10000000, 0b00000011, //
    0b10000000, 0b00000011, //
    0b10000000, 0b00000011, //
    0b10000000, 0b00000011, //
    0b10000000, 0b00000011, //
    0b10000000, 0b00000011, //
    0b10000000, 0b00000011, //
    0b10000000, 0b00000011, //
    0b10000000, 0b00000011, //
    0b10000000, 0b00000011, //
    0b10000000, 0b00000011, //
    0b10000000, 0b00000011, //
    0b10000000, 0b00000011, //
    0b10000000, 0b00000011, //
    0b10000000, 0b00000011, //
    0b11110000, 0b00011111, //
    0b11100000, 0b00001111, //
    0b11000000, 0b00000111, //
    0b10000000, 0b00000011, //
    0b00000000, 0b00000001, //
    0b00000000, 0b00000000, //
    0b01010000, 0b00010101, //
};
const Icon sample_mode_once = make_icon(kSampleModeOnceData, 2);

constexpr std::array<uint8_t, 46> kSampleModeCutData{
    0b11110000, 0b00011111, //
    0b10000000, 0b00000011, //
    0b10000000, 0b00000011, //
    0b10000000, 0b00000011, //
    0b10000000, 0b00000011, //
    0b10000000, 0b00000011, //
    0b10000000, 0b00000011, //
    0b10000000, 0b00000011, //
    0b10000000, 0b00000011, //
    0b11110000, 0b00011111, //
    0b11100000, 0b00001111, //
    0b11000000, 0b00000111, //
    0b10000000, 0b00000011, //
    0b00000000, 0b00000001, //
    0b00000000, 0b00000000, //
    0b00000000, 0b00000001, //
    0b00000000, 0b00000000, //
    0b00000000, 0b00000001, //
    0b00000000, 0b00000000, //
    0b00000000, 0b00000001, //
    0b00000000, 0b00000000, //
    0b00000000, 0b00000001, //
    0b01010000, 0b00010101, //
};
const Icon sample_mode_cut = make_icon(kSampleModeCutData, 2);

constexpr std::array<uint8_t, 46> kSampleModeStretchData{
    0b01010000, 0b00010101, //
    0b00000000, 0b00000000, //
    0b00000000, 0b00000001, //
    0b10000000, 0b00000011, //
    0b11000000, 0b00000111, //
    0b11100000, 0b00001111, //
    0b11110000, 0b00011111, //
    0b10000000, 0b00000011, //
    0b10000000, 0b00000011, //
    0b10000000, 0b00000011, //
    0b10000000, 0b00000011, //
    0b10000000, 0b00000011, //
    0b10000000, 0b00000011, //
    0b10000000, 0b00000011, //
    0b10000000, 0b00000011, //
    0b10000000, 0b00000011, //
    0b11110000, 0b00011111, //
    0b11100000, 0b00001111, //
    0b11000000, 0b00000111, //
    0b10000000, 0b00000011, //
    0b00000000, 0b00000001, //
    0b00000000, 0b00000000, //
    0b01010000, 0b00010101, //
};
const Icon sample_mode_stretch = make_icon(kSampleModeStretchData, 2);

constexpr std::array<uint8_t, 42> kKeyboardData{
    0b11111000, 0b00001111, //
    0b11111000, 0b00001111, //
    0b11111000, 0b00001111, //
    0b11111000, 0b00001111, //
    0b11111000, 0b00001111, //
    0b00000000, 0b00001111, //
    0b00000000, 0b00000000, //
    0b00000000, 0b00001111, //
    0b00000000, 0b00001111, //
    0b11111000, 0b00001111, //
    0b11111000, 0b00001111, //
    0b11111000, 0b00001111, //
    0b00000000, 0b00001111, //
    0b00000000, 0b00001111, //
    0b00000000, 0b00000000, //
    0b00000000, 0b00001111, //
    0b11111000, 0b00001111, //
    0b11111000, 0b00001111, //
    0b11111000, 0b00001111, //
    0b11111000, 0b00001111, //
    0b11111000, 0b00001111, //
};
const Icon keyboard = make_icon(kKeyboardData, 2);

constexpr std::array<uint8_t, 46> kCrossedOutKeyboardData{
    0b00000000, 0b00010000, //
    0b11111000, 0b00010011, //
    0b11111000, 0b00001011, //
    0b11111000, 0b00001001, //
    0b11111000, 0b00000101, //
    0b11111000, 0b00000100, //
    0b00000000, 0b00000010, //
    0b00000000, 0b00000010, //
    0b00000000, 0b00001001, //
    0b00000000, 0b00001001, //
    0b10111000, 0b00001100, //
    0b10011000, 0b00001100, //
    0b10011000, 0b00001100, //
    0b01000000, 0b00001110, //
    0b01000000, 0b00001110, //
    0b00100000, 0b00000000, //
    0b00100000, 0b00001111, //
    0b00010000, 0b00001111, //
    0b10010000, 0b00001111, //
    0b10001000, 0b00001111, //
    0b11001000, 0b00001111, //
    0b11000100, 0b00001111, //
    0b00000100, 0b00000000, //
};
const Icon crossed_out_keyboard = make_icon(kCrossedOutKeyboardData, 2);

// Menu-row icons: checked_box, unchecked_box, submenu_arrow. The submenu renderers blit these
// at kSubmenuIconSpacingX == 7 columns.
constexpr std::array<uint8_t, 7> kCheckedBoxData{
    0b11111110, //
    0b10000010, //
    0b10011010, //
    0b10110010, //
    0b10011010, //
    0b10001100, //
    0b11100110, //
};
const Icon checked_box = make_icon(kCheckedBoxData, 1);

constexpr std::array<uint8_t, 7> kUncheckedBoxData{
    0b11111110, //
    0b10000010, //
    0b10000010, //
    0b10000010, //
    0b10000010, //
    0b10000010, //
    0b11111110, //
};
const Icon unchecked_box = make_icon(kUncheckedBoxData, 1);

constexpr std::array<uint8_t, 7> kSubmenuArrowData{
    0b00000000, //
    0b00000000, //
    0b01000100, //
    0b00101000, //
    0b00010000, //
    0b00000000, //
    0b00000000, //
};
const Icon submenu_arrow = make_icon(kSubmenuArrowData, 1);

// The horizontal menu's own submenu arrow: a heavier chevron than the menu-row arrow above.
// `Submenu::renderInHorizontalMenu` blits it with drawGraphicMultiLine(..., kSubmenuIconSpacingX),
// i.e. 7 columns of one byte -- exactly what an Icon of this shape draws.
constexpr std::array<uint8_t, 7> kSubmenuArrowBoldData{
    0b00000000, //
    0b00000000, //
    0b11000110, //
    0b01101100, //
    0b00111000, //
    0b00010000, //
    0b00000000, //
};
const Icon submenu_arrow_bold = make_icon(kSubmenuArrowBoldData, 1);

/// @{
/// @name Routing-diagram arrowheads
///
/// The two arrowheads `PatchCableStrength::renderOLED` draws between the stages of its
/// source -> destination diagram (`origin/main:src/deluge/gui/menu_item/patch_cable_strength.cpp`), where they
/// are `OLED::downArrowIcon` / `OLED::rightArrowIcon` (`origin/main:src/deluge/hid/display/oled_icons.cpp`) blitted
/// with `drawGraphicMultiLine(icon, x, y, width)` at width 5 and 3 -- which is exactly their own
/// column count, so an `Icon` of this shape draws the same pixels.
constexpr std::array<uint8_t, 5> kArrowDownData{
    0b00010000, //
    0b00100000, //
    0b01111111, //
    0b00100000, //
    0b00010000, //
};
const Icon arrow_down = make_icon(kArrowDownData, 1);

constexpr std::array<uint8_t, 3> kArrowRightData{
    0b00010101, //
    0b00001110, //
    0b00000100, //
};
const Icon arrow_right = make_icon(kArrowRightData, 1);
/// @}

/// @{
/// @name File-browser row icons
///
/// The four bitmaps `Browser::renderOLED` blits at the left of every row
/// (`origin/main:src/deluge/gui/ui/browser/browser.cpp`), where they are `OLED::folderIcon` / `OLED::waveIcon` /
/// `OLED::midiIcon` / `OLED::midiIconPt2` (`origin/main:src/deluge/hid/display/oled_icons.cpp`) drawn with
/// `drawGraphicMultiLine(graphic, x, y, iconWidth)` at width 8 -- which is exactly their own column
/// count, so an `Icon` of this shape draws the same pixels.
constexpr std::array<uint8_t, 8> kBrowserFolderData{
    0b11111000, //
    0b10001000, //
    0b10001100, //
    0b10001010, //
    0b10000110, //
    0b10000010, //
    0b10000010, //
    0b11111100, //
};
const Icon browser_folder = make_icon(kBrowserFolderData, 1);

constexpr std::array<uint8_t, 8> kBrowserWaveData{
    0b00010000, //
    0b11111110, //
    0b00111000, //
    0b00010000, //
    0b00111000, //
    0b01111100, //
    0b00111000, //
    0b00010000, //
};
const Icon browser_wave = make_icon(kBrowserWaveData, 1);

constexpr std::array<uint8_t, 8> kBrowserSongData{
    0b00000000, //
    0b01100000, //
    0b11110000, //
    0b11110000, //
    0b01111110, //
    0b00000110, //
    0b00000110, //
    0b00000011, //
};
const Icon browser_song = make_icon(kBrowserSongData, 1);

constexpr std::array<uint8_t, 8> kBrowserSynthData{
    0b11111110, //
    0b11100000, //
    0b00000000, //
    0b11111110, //
    0b00000000, //
    0b11100000, //
    0b11111110, //
    0b00000000, //
};
const Icon browser_synth = make_icon(kBrowserSynthData, 1);

constexpr std::array<uint8_t, 8> kBrowserKitData{
    0b00111100, //
    0b01001010, //
    0b11110001, //
    0b10010001, //
    0b10010001, //
    0b11110001, //
    0b01001010, //
    0b00111100, //
};
const Icon browser_kit = make_icon(kBrowserKitData, 1);

constexpr std::array<uint8_t, 8> kBrowserMidiData{
    0b01111100, //
    0b10000010, //
    0b00101001, //
    0b10000001, //
    0b10000101, //
    0b10000001, //
    0b00101001, //
    0b10000010, //
};
const Icon browser_midi = make_icon(kBrowserMidiData, 1);

/// The MIDI icon's ninth column. Legacy keeps it as a whole second 8-byte bitmap and blits only its first column
/// (`fileIconPt2Width = 1` in `LoadMidiDeviceDefinitionUI::setupForLoadingMidiDeviceDefinition`,
/// `origin/main:src/deluge/gui/ui/load/load_midi_device_definition_ui.cpp`), because the browser's icon slot is eight
/// wide and the DIN plug is nine; the other seven bytes of `OLED::midiIconPt2` are zero and were never drawn. One
/// column here, so the `Icon`'s own width is the truth rather than a caller-supplied override.
constexpr std::array<uint8_t, 1> kBrowserMidiEdgeData{
    0b01111100, //
};
const Icon browser_midi_edge = make_icon(kBrowserMidiEdgeData, 1);
/// @}

/// @{
/// @name Sample-marker editor
/// Legacy `OLED::lockIcon`. Only eight of its nine rows fit in a byte; `ui::widgets::oled::title_badge`
/// draws the ninth.
constexpr std::array<uint8_t, 7> kMarkerLockData{
    0b11111000, //
    0b11111110, //
    0b00001001, //
    0b01111001, //
    0b01111001, //
    0b11111110, //
    0b11111000, //
};
const Icon marker_lock = make_icon(kMarkerLockData, 1);
/// @}

} // namespace deluge::ui::gfx::oled::icons
