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
    {17, 341, 0, 45, true},    {22, 723, 0, 23, true},    {23, 459, 0, 25, true},    {33, 670, 0, 101, false},
    {35, 650, 0, 54, true},    {43, 356, 0, 102, false},  {45, 369, 0, 103, false},  {52, 377, 0, 113, false},
    {54, 378, 0, 114, false},  {56, 376, 0, 115, false},  {58, 361, 0, 105, false},  {60, 367, 0, 112, false},
    {62, 365, 0, 104, false},  {64, 366, 0, 111, false},  {66, 360, 0, 106, false},  {68, 363, 0, 109, false},
    {70, 362, 0, 108, false},  {72, 364, 0, 110, false},  {74, 368, 0, 107, false},  {76, 660, 0, 100, false},
    {85, 631, 0, 24, true},    {86, 633, 0, 11, true},    {87, 533, 0, 17, true},    {90, 631, 0, 30, true},
    {91, 633, 0, 12, true},    {92, 538, 0, 18, true},    {96, 595, 0, 91, false},   {97, 382, 0, 93, false},
    {98, 383, 0, 94, false},   {99, 597, 0, 92, false},   {101, 653, 0, 49, true},   {104, 650, 0, 50, true},
    {107, 653, 0, 47, true},   {122, 650, 0, 90, false},  {127, 640, 0, 48, true},   {128, 650, 0, 51, true},
    {129, 588, 0, 98, false},  {130, 592, 0, 97, false},  {133, 387, 0, 96, false},  {134, 618, 0, 95, false},
    {135, 885, 0, 6, true},    {136, 458, 0, 3, true},    {140, 379, 0, 99, false},  {147, 666, 0, 26, true},
    {148, 545, 0, 21, true},   {149, 555, 0, 19, true},   {150, 588, 0, 9, true},    {160, 666, 0, 57, true},
    {161, 555, 0, 56, true},   {163, 341, 0, 55, true},   {167, 666, 0, 27, true},   {168, 545, 0, 22, true},
    {169, 555, 0, 20, true},   {170, 588, 0, 10, true},   {180, 666, 0, 28, true},   {181, 588, 0, 7, true},
    {184, 666, 0, 29, true},   {185, 588, 0, 8, true},    {189, 744, 0, 0, true},    {190, 744, 0, 1, true},
    {191, 785, 0, 4, true},    {192, 785, 0, 5, true},    {195, 662, 0, 33, true},   {196, 541, 0, 37, true},
    {197, 543, 0, 13, true},   {198, 609, 0, 41, true},   {203, 662, 0, 34, true},   {204, 541, 0, 38, true},
    {205, 543, 0, 14, true},   {206, 609, 0, 42, true},   {211, 662, 0, 35, true},   {212, 541, 0, 39, true},
    {213, 543, 0, 15, true},   {214, 609, 0, 43, true},   {219, 662, 0, 36, true},   {220, 541, 0, 40, true},
    {221, 543, 0, 16, true},   {222, 609, 0, 44, true},   {229, 650, 0, 52, true},   {233, 650, 0, 31, true},
    {237, 650, 0, 53, true},   {241, 650, 0, 32, true},   {246, 566, 0, 116, false}, {289, 341, 1, 129, false},
    {290, 723, 1, 121, false}, {293, 631, 1, 122, false}, {294, 633, 1, 123, false}, {295, 536, 1, 124, false},
    {297, 631, 1, 125, false}, {298, 633, 1, 126, false}, {299, 536, 1, 127, false}, {302, 653, 1, 119, false},
    {303, 650, 1, 118, false}, {305, 653, 1, 128, false}, {307, 640, 1, 117, false}, {308, 650, 1, 116, false},
    {311, 657, 1, 130, false}, {313, 666, 1, 131, false}, {345, 916, 1, 131, false}, {348, 650, 1, 120, false},
};

} // namespace deluge::ui::scenes::menu::reference
