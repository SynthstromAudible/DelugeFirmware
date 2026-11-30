// The action logger and clip code compare the current UI, and refer to playback and MIDI follow objects, by address.
// The tests show no UI and run no playback, so nothing reads these; their real definitions need the whole interface.
// This file deliberately sees only their names, giving each a placeholder of the same symbol.
#include <cstddef>

// The production names and types are fixed by the firmware headers this file doesn't include.
// NOLINTBEGIN(cppcoreguidelines-avoid-c-arrays,cppcoreguidelines-avoid-non-const-global-variables,readability-identifier-naming)
#ifdef PARAMETER_TESTS_VPTR_TYPEINFO
// UBSan's vptr check reads an object's vptr before a member call or access, to check its dynamic type, so a
// placeholder the firmware calls a member of, e.g. soundEditor.inNoteEditor(), must be big enough to hold one, and
// it must name the object's class. Each of these points at the start of a vtable which holds only what the check
// reads: the offset to the top of the object, and the class's typeinfo, which mocks/sanitizer_typeinfo.cpp has the
// compiler emit. It has no virtual functions, as the tests call none.
// In a named namespace: a variable whose type is local to this file would be local to it too.
namespace parameter_test {
struct VtableStart {
	std::ptrdiff_t offset_to_top;
	const void* type_info;
	// Where an object's vptr points: its first virtual function's slot.
	const void* first_function;
};
struct Placeholder {
	const void* vptr;
};
} // namespace parameter_test
// NOLINTBEGIN(cppcoreguidelines-macro-usage,bugprone-macro-parentheses)
// name's placeholder, of the class whose typeinfo has this mangled name. The label is the symbol as the object file
// spells it, so it takes the prefix the platform gives C symbols, e.g. an underscore on macOS.
#define PLACEHOLDER_STRING_(text) #text
#define PLACEHOLDER_STRING(text) PLACEHOLDER_STRING_(text)
#define TYPED_PLACEHOLDER(name, type_info_symbol)                                                                      \
	extern const char name##_type_info __asm__(PLACEHOLDER_STRING(__USER_LABEL_PREFIX__) type_info_symbol);            \
	namespace {                                                                                                        \
	const parameter_test::VtableStart name##_vtable{0, &name##_type_info, nullptr};                                    \
	}                                                                                                                  \
	alignas(std::max_align_t) parameter_test::Placeholder name {                                                       \
		&name##_vtable.first_function                                                                                  \
	}
// NOLINTEND(cppcoreguidelines-macro-usage,bugprone-macro-parentheses)
namespace deluge::gui {
TYPED_PLACEHOLDER(arrangerView, "_ZTIN6deluge3gui12ArrangerViewE");
TYPED_PLACEHOLDER(automationView, "_ZTIN6deluge3gui14AutomationViewE");
TYPED_PLACEHOLDER(instrumentClipView, "_ZTIN6deluge3gui18InstrumentClipViewE");
TYPED_PLACEHOLDER(performanceView, "_ZTIN6deluge3gui15PerformanceViewE");
TYPED_PLACEHOLDER(sessionView, "_ZTIN6deluge3gui11SessionViewE");
TYPED_PLACEHOLDER(soundEditor, "_ZTIN6deluge3gui11SoundEditorE");
// No code the tests build checks these classes' types, so they have no typeinfo to name.
alignas(std::max_align_t) unsigned char audioClipView[1];
alignas(std::max_align_t) unsigned char keyboardScreen[1];
alignas(std::max_align_t) unsigned char loadPatternUI[1];
alignas(std::max_align_t) unsigned char saveSongUI[1];
} // namespace deluge::gui
TYPED_PLACEHOLDER(session, "_ZTI7Session");
TYPED_PLACEHOLDER(arrangement, "_ZTI11Arrangement");
#else
namespace deluge::gui {
alignas(std::max_align_t) unsigned char arrangerView[1];
alignas(std::max_align_t) unsigned char audioClipView[1];
alignas(std::max_align_t) unsigned char automationView[1];
alignas(std::max_align_t) unsigned char instrumentClipView[1];
alignas(std::max_align_t) unsigned char keyboardScreen[1];
alignas(std::max_align_t) unsigned char loadPatternUI[1];
alignas(std::max_align_t) unsigned char performanceView[1];
alignas(std::max_align_t) unsigned char saveSongUI[1];
alignas(std::max_align_t) unsigned char sessionView[1];
alignas(std::max_align_t) unsigned char soundEditor[1];
} // namespace deluge::gui
alignas(std::max_align_t) unsigned char session[1];
alignas(std::max_align_t) unsigned char arrangement[1];
#endif
// NOLINTEND(cppcoreguidelines-avoid-c-arrays,cppcoreguidelines-avoid-non-const-global-variables,readability-identifier-naming)
