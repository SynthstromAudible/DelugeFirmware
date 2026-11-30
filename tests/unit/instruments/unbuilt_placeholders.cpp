// Objects of classes the instrument tests don't build: the views and UIs, the audio file manager, the CV engine and
// stem export. Nothing can construct them, as their constructors aren't built, so each is its name and a block of
// zeroes: the firmware compares their addresses, and reads a few of their members, which read as zero (e.g. the
// view has no pad held, so no automation is being step-edited).
//
// This file sees only their names, not the firmware's headers: an object here can't have its real type without its
// constructor. unbuilt_objects.cpp checks that each class fits in kUnbuiltObjectBytes.
#include "unbuilt_objects.h"
#include <cstddef>

// The production names are fixed by the firmware headers this file doesn't include.
// NOLINTBEGIN(cppcoreguidelines-avoid-c-arrays,cppcoreguidelines-avoid-non-const-global-variables,readability-identifier-naming)
namespace deluge::gui {
alignas(std::max_align_t) unsigned char arrangerView[kUnbuiltObjectBytes];
alignas(std::max_align_t) unsigned char audioClipView[kUnbuiltObjectBytes];
alignas(std::max_align_t) unsigned char audioRecorder[kUnbuiltObjectBytes];
alignas(std::max_align_t) unsigned char automationView[kUnbuiltObjectBytes];
alignas(std::max_align_t) unsigned char instrumentClipView[kUnbuiltObjectBytes];
alignas(std::max_align_t) unsigned char keyboardScreen[kUnbuiltObjectBytes];
alignas(std::max_align_t) unsigned char loadPatternUI[kUnbuiltObjectBytes];
alignas(std::max_align_t) unsigned char loadSongUI[kUnbuiltObjectBytes];
alignas(std::max_align_t) unsigned char performanceView[kUnbuiltObjectBytes];
alignas(std::max_align_t) unsigned char sampleBrowser[kUnbuiltObjectBytes];
alignas(std::max_align_t) unsigned char sessionView[kUnbuiltObjectBytes];
alignas(std::max_align_t) unsigned char soundEditor[kUnbuiltObjectBytes];
alignas(std::max_align_t) unsigned char view[kUnbuiltObjectBytes];
alignas(std::max_align_t) unsigned char waveformRenderer[kUnbuiltObjectBytes];
namespace menu_item {
alignas(std::max_align_t) unsigned char dxParam[kUnbuiltObjectBytes];
} // namespace menu_item
} // namespace deluge::gui
namespace deluge::hid::encoders {
alignas(std::max_align_t) unsigned char select[kUnbuiltObjectBytes];
} // namespace deluge::hid::encoders
alignas(std::max_align_t) unsigned char audioFileManager[kUnbuiltObjectBytes];
alignas(std::max_align_t) unsigned char cvEngine[kUnbuiltObjectBytes];
alignas(std::max_align_t) unsigned char stemExport[kUnbuiltObjectBytes];
// NOLINTEND(cppcoreguidelines-avoid-c-arrays,cppcoreguidelines-avoid-non-const-global-variables,readability-identifier-naming)
