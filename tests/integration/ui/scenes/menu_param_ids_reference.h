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
    {18, 341, 0, 45, true},    {23, 723, 0, 23, true},    {24, 459, 0, 25, true},    {34, 670, 0, 101, false},
    {36, 650, 0, 54, true},    {44, 356, 0, 102, false},  {46, 369, 0, 103, false},  {53, 377, 0, 113, false},
    {55, 378, 0, 114, false},  {57, 376, 0, 115, false},  {59, 361, 0, 105, false},  {61, 367, 0, 112, false},
    {63, 365, 0, 104, false},  {65, 366, 0, 111, false},  {67, 360, 0, 106, false},  {69, 363, 0, 109, false},
    {71, 362, 0, 108, false},  {73, 364, 0, 110, false},  {75, 368, 0, 107, false},  {77, 660, 0, 100, false},
    {86, 631, 0, 24, true},    {87, 633, 0, 11, true},    {88, 533, 0, 17, true},    {91, 631, 0, 30, true},
    {92, 633, 0, 12, true},    {93, 538, 0, 18, true},    {97, 595, 0, 91, false},   {98, 382, 0, 93, false},
    {99, 383, 0, 94, false},   {100, 597, 0, 92, false},  {102, 653, 0, 49, true},   {105, 650, 0, 50, true},
    {108, 653, 0, 47, true},   {123, 650, 0, 90, false},  {128, 640, 0, 48, true},   {129, 650, 0, 51, true},
    {130, 588, 0, 98, false},  {131, 592, 0, 97, false},  {134, 387, 0, 96, false},  {135, 618, 0, 95, false},
    {136, 885, 0, 6, true},    {137, 458, 0, 3, true},    {141, 379, 0, 99, false},  {148, 666, 0, 26, true},
    {149, 545, 0, 21, true},   {150, 555, 0, 19, true},   {151, 588, 0, 9, true},    {161, 666, 0, 57, true},
    {162, 555, 0, 56, true},   {164, 341, 0, 55, true},   {168, 666, 0, 27, true},   {169, 545, 0, 22, true},
    {170, 555, 0, 20, true},   {171, 588, 0, 10, true},   {181, 666, 0, 28, true},   {182, 588, 0, 7, true},
    {185, 666, 0, 29, true},   {186, 588, 0, 8, true},    {190, 744, 0, 0, true},    {191, 744, 0, 1, true},
    {192, 785, 0, 4, true},    {193, 785, 0, 5, true},    {196, 662, 0, 33, true},   {197, 541, 0, 37, true},
    {198, 543, 0, 13, true},   {199, 609, 0, 41, true},   {204, 662, 0, 34, true},   {205, 541, 0, 38, true},
    {206, 543, 0, 14, true},   {207, 609, 0, 42, true},   {212, 662, 0, 35, true},   {213, 541, 0, 39, true},
    {214, 543, 0, 15, true},   {215, 609, 0, 43, true},   {220, 662, 0, 36, true},   {221, 541, 0, 40, true},
    {222, 543, 0, 16, true},   {223, 609, 0, 44, true},   {230, 650, 0, 52, true},   {234, 650, 0, 31, true},
    {238, 650, 0, 53, true},   {242, 650, 0, 32, true},   {247, 566, 0, 116, false}, {290, 341, 1, 129, false},
    {291, 723, 1, 121, false}, {294, 631, 1, 122, false}, {295, 633, 1, 123, false}, {296, 536, 1, 124, false},
    {298, 631, 1, 125, false}, {299, 633, 1, 126, false}, {300, 536, 1, 127, false}, {303, 653, 1, 119, false},
    {304, 650, 1, 118, false}, {306, 653, 1, 128, false}, {308, 640, 1, 117, false}, {309, 650, 1, 116, false},
    {312, 657, 1, 130, false}, {314, 666, 1, 131, false}, {346, 916, 1, 131, false}, {349, 650, 1, 120, false},
};

} // namespace deluge::ui::scenes::menu::reference
