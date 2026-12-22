#pragma once

// Every menu item's param, by node id over nodes::kAllRoots, as the menu's kind tables named it: recorded from the
// tables before they named params by table and id (menu_param_ids_spec). The DX7 page's level, amp mod and transpose,
// which those tables never had, are the DX7's own level, amplitude modulation and pitch adjust.

#include <cstdint>

namespace deluge::ui::scenes::menu::reference {

/// @brief One menu item's param: its node, the table its id is in (0 the sound's, 1 the chain's), the id, and
///        whether it is a patched param.
struct MenuParamCell {
	uint16_t node{0};
	uint16_t name{0};
	uint8_t table{0};
	uint32_t id{0};
	bool patched{false};
};

inline constexpr MenuParamCell kMenuParamIds[] = {
    {18, 316, 0, 45, true},    {23, 678, 0, 23, true},    {24, 429, 0, 25, true},    {34, 626, 0, 101, false},
    {36, 606, 0, 54, true},    {44, 328, 0, 102, false},  {46, 341, 0, 103, false},  {53, 349, 0, 113, false},
    {55, 350, 0, 114, false},  {57, 348, 0, 115, false},  {59, 333, 0, 105, false},  {61, 339, 0, 112, false},
    {63, 337, 0, 104, false},  {65, 338, 0, 111, false},  {67, 332, 0, 106, false},  {69, 335, 0, 109, false},
    {71, 334, 0, 108, false},  {73, 336, 0, 110, false},  {75, 340, 0, 107, false},  {77, 616, 0, 100, false},
    {86, 588, 0, 24, true},    {87, 590, 0, 11, true},    {88, 495, 0, 17, true},    {91, 588, 0, 30, true},
    {92, 590, 0, 12, true},    {93, 500, 0, 18, true},    {97, 553, 0, 91, false},   {98, 354, 0, 93, false},
    {99, 355, 0, 94, false},   {100, 555, 0, 92, false},  {102, 609, 0, 49, true},   {105, 606, 0, 50, true},
    {108, 609, 0, 47, true},   {123, 606, 0, 90, false},  {128, 596, 0, 48, true},   {129, 606, 0, 51, true},
    {130, 546, 0, 98, false},  {131, 550, 0, 97, false},  {134, 359, 0, 96, false},  {135, 575, 0, 95, false},
    {136, 835, 0, 6, true},    {137, 428, 0, 3, true},    {141, 351, 0, 99, false},  {148, 622, 0, 26, true},
    {149, 505, 0, 21, true},   {150, 514, 0, 19, true},   {151, 546, 0, 9, true},    {161, 622, 0, 57, true},
    {162, 514, 0, 56, true},   {164, 316, 0, 55, true},   {168, 622, 0, 27, true},   {169, 505, 0, 22, true},
    {170, 514, 0, 20, true},   {171, 546, 0, 10, true},   {181, 622, 0, 28, true},   {182, 546, 0, 7, true},
    {185, 622, 0, 29, true},   {186, 546, 0, 8, true},    {190, 698, 0, 0, true},    {191, 698, 0, 1, true},
    {192, 738, 0, 4, true},    {193, 738, 0, 5, true},    {196, 618, 0, 33, true},   {197, 503, 0, 37, true},
    {198, 504, 0, 13, true},   {199, 567, 0, 41, true},   {204, 618, 0, 34, true},   {205, 503, 0, 38, true},
    {206, 504, 0, 14, true},   {207, 567, 0, 42, true},   {212, 618, 0, 35, true},   {213, 503, 0, 39, true},
    {214, 504, 0, 15, true},   {215, 567, 0, 43, true},   {220, 618, 0, 36, true},   {221, 503, 0, 40, true},
    {222, 504, 0, 16, true},   {223, 567, 0, 44, true},   {230, 606, 0, 52, true},   {234, 606, 0, 31, true},
    {238, 606, 0, 53, true},   {242, 606, 0, 32, true},   {247, 524, 0, 116, false}, {290, 316, 1, 129, false},
    {291, 678, 1, 121, false}, {294, 588, 1, 122, false}, {295, 590, 1, 123, false}, {296, 498, 1, 124, false},
    {298, 588, 1, 125, false}, {299, 590, 1, 126, false}, {300, 498, 1, 127, false}, {303, 609, 1, 119, false},
    {304, 606, 1, 118, false}, {306, 609, 1, 128, false}, {308, 596, 1, 117, false}, {309, 606, 1, 116, false},
    {312, 613, 1, 130, false}, {314, 622, 1, 131, false}, {346, 861, 1, 131, false}, {349, 606, 1, 120, false},
};

} // namespace deluge::ui::scenes::menu::reference
