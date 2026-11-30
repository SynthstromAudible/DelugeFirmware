// Variables of firmware the instrument tests don't build, each with its firmware type and the value it has with no
// audio running, no card and nothing in flash: zero. The firmware's code reads and writes them as on the device.
// The FM core's header uses intptr_t without including it.
#include <cstdint>

#include "definitions_cxx.hpp"
#include "dsp/dx/fm_core.h"
#include "extern.h"
#include "gui/menu_item/dx/param.h"
#include "gui/ui/audio_recorder.h"
#include "gui/ui/browser/sample_browser.h"
#include "gui/ui/keyboard/keyboard_screen.h"
#include "gui/ui/load/load_pattern_ui.h"
#include "gui/ui/load/load_song_ui.h"
#include "gui/ui/qwerty_ui.h"
#include "gui/ui/sound_editor.h"
#include "gui/views/arranger_view.h"
#include "gui/views/audio_clip_view.h"
#include "gui/views/automation_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/performance_view.h"
#include "gui/views/session_view.h"
#include "gui/views/view.h"
#include "gui/waveform/waveform_renderer.h"
#include "hid/display/oled.h"
#include "hid/encoders.h"
#include "io/midi/midi_engine.h"
#include "model/song/song.h"
#include "processing/engines/audio_engine.h"
#include "processing/engines/cv_engine.h"
#include "processing/engines/voice_culling.h"
#include "processing/stem_export/stem_export.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/cluster/cluster.h"
#include "storage/flash_storage.h"
#include "unbuilt_objects.h"

extern "C" {
#include "RZA1/uart/sio_char.h"
#include "RZA1/usb/r_usb_basic/src/driver/inc/r_usb_basic_define.h"
#include "drivers/uart/uart.h"
}

// The objects of unbuilt classes are blocks of zeroes (unbuilt_placeholders.cpp). Each class fits its block.
static_assert(sizeof(deluge::gui::ArrangerView) <= kUnbuiltObjectBytes);
static_assert(sizeof(deluge::gui::AudioClipView) <= kUnbuiltObjectBytes);
static_assert(sizeof(deluge::gui::AudioRecorder) <= kUnbuiltObjectBytes);
static_assert(sizeof(deluge::gui::AutomationView) <= kUnbuiltObjectBytes);
static_assert(sizeof(deluge::gui::InstrumentClipView) <= kUnbuiltObjectBytes);
static_assert(sizeof(deluge::gui::ui::keyboard::KeyboardScreen) <= kUnbuiltObjectBytes);
static_assert(sizeof(deluge::gui::LoadPatternUI) <= kUnbuiltObjectBytes);
static_assert(sizeof(deluge::gui::LoadSongUI) <= kUnbuiltObjectBytes);
static_assert(sizeof(deluge::gui::PerformanceView) <= kUnbuiltObjectBytes);
static_assert(sizeof(deluge::gui::SampleBrowser) <= kUnbuiltObjectBytes);
static_assert(sizeof(deluge::gui::SessionView) <= kUnbuiltObjectBytes);
static_assert(sizeof(deluge::gui::SoundEditor) <= kUnbuiltObjectBytes);
static_assert(sizeof(deluge::gui::View) <= kUnbuiltObjectBytes);
static_assert(sizeof(deluge::gui::WaveformRenderer) <= kUnbuiltObjectBytes);
static_assert(sizeof(deluge::gui::menu_item::DxParam) <= kUnbuiltObjectBytes);
static_assert(sizeof(deluge::hid::encoders::select) <= kUnbuiltObjectBytes);
static_assert(sizeof(AudioFileManager) <= kUnbuiltObjectBytes);
static_assert(sizeof(CVEngine) <= kUnbuiltObjectBytes);
static_assert(sizeof(StemExport) <= kUnbuiltObjectBytes);

// NOLINTBEGIN(cppcoreguidelines-avoid-c-arrays,cppcoreguidelines-avoid-non-const-global-variables)
// The audio engine: nothing is rendering, no time has passed, and nothing is plugged in.
namespace AudioEngine {
bool audioRoutineLocked = false;
uint32_t audioSampleTimer = 0;
bool bypassCulling = false;
int32_t cpuDireness = 0;
uint32_t i2sRXBufferPos = 0;
bool inputMonitoringWarmedUp = false;
bool lineInPluggedIn = false;
bool micPluggedIn = false;
bool mustUpdateReverbParamsBeforeNextRender = false;
uint32_t nextVoiceState = 0;
uint8_t numHopsEndedThisRoutineCall = 0;
bool renderInStereo = false;
int32_t sizeLastSideChainHit = 0;
// Every Sound joins this list when it's made and leaves when it's destroyed.
deluge::fast_vector<Sound*> sounds;
uint32_t timeLastSideChainHit = 0;
uint32_t timeThereWasLastSomeReverb = 0;
uint8_t usbInputsMonitoredByTrack = 0;
} // namespace AudioEngine
int16_t zeroMPEValues[kNumExpressionDimensions] = {0, 0, 0};

// The settings kept in flash, which isn't read.
namespace FlashStorage {
bool accessibilityShortcuts = false;
bool audioClipRecordMargins = false;
uint8_t defaultBendRange[2] = {0, 0};
std::bitset<NUM_PRESET_SCALES> defaultDisabledPresetScales;
KeyboardLayoutType defaultKeyboardLayout{};
int8_t defaultMagnitude = 0;
Polarity defaultPatchCablePolarity{};
uint8_t defaultScale = 0;
SessionLayoutType defaultSessionLayout{};
uint8_t defaultSwingInterval = 0;
ThresholdRecordingMode defaultThresholdRecordingMode{};
uint8_t defaultVelocity = 0;
bool keyboardFunctionsModwheelGlide = false;
bool keyboardFunctionsVelocityGlide = false;
uint8_t recordQuantizeLevel = 0;
} // namespace FlashStorage

// The card and its loading.
size_t Cluster::size = 0;
size_t Cluster::size_magnitude = 0;
Song* preLoadedSong = nullptr;
bool preLoadedSongIsComplete = false;
bool sdRoutineLock = false;

// MIDI and serial output: nothing is being sent.
uint8_t anyUSBSendingStillHappening[USB_NUM_USBIP] = {};
bool anythingInUSBOutputBuffer = false;
bool developerSysexCodeReceived = false;
char midiTxBuffer[MIDI_TX_BUFFER_SIZE] = {};
UartItem uartItems[NUM_UART_ITEMS] = {};

// The UI and the display.
bool deluge::gui::QwertyUI::predictionInterrupted = false;
bool deluge::hid::display::OLED::needsSending = false;
deluge::hid::display::oled_canvas::Canvas deluge::hid::display::OLED::main;

// The FM core's table of algorithms is in its file, which doesn't compile for a host. No test plays an FM sound.
const FmAlgorithm FmCore::algorithms[32] = {};
// NOLINTEND(cppcoreguidelines-avoid-c-arrays,cppcoreguidelines-avoid-non-const-global-variables)
