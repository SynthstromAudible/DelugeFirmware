// Firmware the instrument tests refer to and don't build. The UI: views, menus, the sound editor and what they draw.
// Each function here has the firmware's signature and fails the test which calls it (unbuilt.h).
#include "gui/menu_item/dx/param.h"
#include "gui/menu_item/value_scaling.h"
#include "gui/ui/audio_recorder.h"
#include "gui/ui/keyboard/keyboard_screen.h"
#include "gui/ui/keyboard/layout/column_control_state.h"
#include "gui/ui/load/load_song_ui.h"
#include "gui/ui/sound_editor.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_view.h"
#include "gui/views/audio_clip_view.h"
#include "gui/views/automation_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/note_lock_editor.h"
#include "gui/views/performance_view.h"
#include "gui/views/session_view.h"
#include "gui/views/timeline_view.h"
#include "gui/views/view.h"
#include "gui/waveform/waveform_renderer.h"
#include "unbuilt.h"

// NOLINTBEGIN(readability-convert-member-functions-to-static,readability-make-member-function-const)
namespace deluge::gui {
void ArrangerView::clipInstanceInsertedElsewhere(Output* /*output*/, int32_t /*index*/) {
	unbuiltFirmware();
}
void ArrangerView::clipNeedsReRendering(Clip* /*clip*/) {
	unbuiltFirmware();
}
void ArrangerView::exitSubModeWithoutAction(UI* /*ui*/) {
	unbuiltFirmware();
}
Clip* ArrangerView::getClipForSelection() {
	unbuiltFirmware();
}
void ArrangerView::notifyActiveClipChangedOnOutput(Output* /*output*/) {
	unbuiltFirmware();
}
void ArrangerView::reassessWhetherDoingAutoScroll(int32_t /*pos*/) {
	unbuiltFirmware();
}
void ArrangerView::repopulateOutputsOnScreen(bool /*doRender*/) {
	unbuiltFirmware();
}
bool AudioClipView::renderSidebar(uint32_t /*whichRows*/, RGB image[][kDisplayWidth + kSideBarWidth],
                                  uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]) {
	unbuiltFirmware();
}
void AudioRecorder::endRecordingSoon(int32_t /*buttonLatency*/) {
	unbuiltFirmware();
}
bool AudioRecorder::isCurrentlyResampling() {
	unbuiltFirmware();
}
void AutomationView::blinkInterpolationShortcut() {
	unbuiltFirmware();
}
void AutomationView::blinkPadSelectionShortcut() {
	unbuiltFirmware();
}
void AutomationView::displayAutomation(bool /*padSelected*/, bool /*updateDisplay*/) {
	unbuiltFirmware();
}
bool AutomationView::inAutomationEditor() {
	unbuiltFirmware();
}
bool AutomationView::possiblyRefreshAutomationEditorGrid(Clip* /*clip*/, deluge::modulation::params::Kind /*paramKind*/,
                                                         int32_t /*paramID*/) {
	unbuiltFirmware();
}
void InstrumentClipView::blinkSelectedNoteRow(int32_t /*whichMainRows*/) {
	unbuiltFirmware();
}
void InstrumentClipView::drawDrumName(Drum* /*drum*/, bool /*justPopUp*/) {
	unbuiltFirmware();
}
void InstrumentClipView::flashDefaultRootNote() {
	unbuiltFirmware();
}
bool InstrumentClipView::isDrumAuditioned(Drum* /*drum*/) {
	unbuiltFirmware();
}
void InstrumentClipView::pulseSelectedNote() {
	unbuiltFirmware();
}
bool InstrumentClipView::renderSidebar(uint32_t /*whichRows*/, RGB image[][kDisplayWidth + kSideBarWidth],
                                       uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]) {
	unbuiltFirmware();
}
void InstrumentClipView::reportMPEInitialValuesForNoteEditing(ModelStackWithNoteRow* /*modelStack*/,
                                                              int16_t const* /*mpeValues*/) {
	unbuiltFirmware();
}
void InstrumentClipView::reportMPEValueForNoteEditing(int32_t /*expressionDimension*/, int32_t /*value*/) {
	unbuiltFirmware();
}
void InstrumentClipView::reportNoteOffForMPEEditing(ModelStackWithNoteRow* /*modelStack*/) {
	unbuiltFirmware();
}
void InstrumentClipView::setSelectedDrum(Drum* /*drum*/, bool /*shouldRedrawStuff*/, Kit* /*selectedKit*/,
                                         bool /*shouldSendMidiFeedback*/) {
	unbuiltFirmware();
}
void LoadSongUI::displayLoopsRemainingPopup() {
	unbuiltFirmware();
}
bool LoadSongUI::isLoadingSong() {
	unbuiltFirmware();
}
void LoadSongUI::queueLoadNextSongIfAvailable(int8_t /*offset*/) {
	unbuiltFirmware();
}
bool NoteLockEditor::automatesHeldNotes(ModelStackWithAutoParam const* /*modelStack*/) {
	unbuiltFirmware();
}
HeldNoteLock NoteLockEditor::getHeldValue(ModelStackWithAutoParam* /*modelStack*/, int32_t* /*value*/) {
	unbuiltFirmware();
}
bool NoteLockEditor::setHeldValue(ModelStackWithAutoParam* /*modelStack*/, int32_t /*value*/) {
	unbuiltFirmware();
}
bool PerformanceView::possiblyRefreshPerformanceViewDisplay(deluge::modulation::params::Kind /*kind*/, int32_t /*id*/,
                                                            int32_t /*newKnobPos*/) {
	unbuiltFirmware();
}
void SessionView::clipNeedsReRendering(Clip* /*clip*/) {
	unbuiltFirmware();
}
void SessionView::displayCurrentRootNoteAndScaleName(deluge::hid::display::oled_canvas::Canvas& /*canvas*/,
                                                     StringBuf& /*rootNoteAndScaleName*/, bool /*clearArea*/) {
	unbuiltFirmware();
}
void SessionView::displayTempoBPM(deluge::hid::display::oled_canvas::Canvas& /*canvas*/, StringBuf& /*tempoBPM*/,
                                  bool /*clearArea*/) {
	unbuiltFirmware();
}
Clip* SessionView::getClipForLayout() {
	unbuiltFirmware();
}
int32_t SessionView::getClipIndexForLayout() {
	unbuiltFirmware();
}
void SessionView::gridPulseSelectedClip() {
	unbuiltFirmware();
}
void SessionView::redrawNumericDisplay() {
	unbuiltFirmware();
}
void SessionView::requestRendering(UI* /*ui*/, uint32_t /*whichMainRows*/, uint32_t /*whichSideRows*/) {
	unbuiltFirmware();
}
void SoundEditor::blinkShortcut() {
	unbuiltFirmware();
}
MenuItem* SoundEditor::getCurrentMenuItem() {
	unbuiltFirmware();
}
bool SoundEditor::midiCCReceived(MIDICable& /*cable*/, uint8_t /*channel*/, uint8_t /*ccNumber*/, uint8_t /*value*/) {
	unbuiltFirmware();
}
bool SoundEditor::pitchBendReceived(MIDICable& /*cable*/, uint8_t /*channel*/, uint8_t /*data1*/, uint8_t /*data2*/) {
	unbuiltFirmware();
}
int32_t TimelineView::getPosFromSquare(int32_t /*square*/, int32_t /*xScroll*/, uint32_t /*xZoom*/) const {
	unbuiltFirmware();
}
int32_t TimelineView::getSquareFromPos(int32_t /*pos*/, bool* /*rightOnSquare*/, int32_t /*xScroll*/,
                                       uint32_t /*xZoom*/) {
	unbuiltFirmware();
}
bool TimelineView::isSquareDefined(int32_t /*square*/, int32_t /*xScroll*/, uint32_t /*xZoom*/) {
	unbuiltFirmware();
}
void View::activateMacro(uint32_t /*y*/) {
	unbuiltFirmware();
}
void View::ccReceivedForMIDILearn(MIDICable& /*cable*/, int32_t /*channel*/, int32_t /*cc*/, int32_t /*value*/) {
	unbuiltFirmware();
}
void View::cycleThroughReverbPresets() {
	unbuiltFirmware();
}
void View::displayAutomation() {
	unbuiltFirmware();
}
void View::displayModEncoderValuePopup(deluge::modulation::params::Kind /*kind*/, int32_t /*paramID*/,
                                       int32_t /*newKnobPos*/, PatchSource /*source1*/, PatchSource /*source2*/,
                                       HeldPadEdit /*heldPadEdit*/) {
	unbuiltFirmware();
}
void View::displayOutputName(Output* /*output*/, bool /*doBlink*/, Clip* /*clip*/) {
	unbuiltFirmware();
}
void View::flashPlayDisable() {
	unbuiltFirmware();
}
void View::flashPlayEnable() {
	unbuiltFirmware();
}
void View::flashPlayRoutine() {
	unbuiltFirmware();
}
void View::flushPendingModEncoderValuePopup() {
	unbuiltFirmware();
}
int32_t View::getCurrentReverbPreset() {
	unbuiltFirmware();
}
void View::getParameterNameFromModEncoder(int32_t /*whichModEncoder*/, char* /*parameterName*/) {
	unbuiltFirmware();
}
char const* View::getReverbPresetDisplayName(int32_t /*preset*/) {
	unbuiltFirmware();
}
bool View::isClipContext() {
	unbuiltFirmware();
}
void View::midiLearnFlash() {
	unbuiltFirmware();
}
bool View::renderMacros(int32_t /*column*/, uint32_t /*y*/, int32_t /*selectedMacro*/,
                        RGB image[][kDisplayWidth + kSideBarWidth],
                        uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]) {
	unbuiltFirmware();
}
void View::sendMidiFollowFeedback(ModelStackWithAutoParam* /*modelStackWithParam*/, int32_t /*knobPos*/,
                                  bool /*isAutomation*/) {
	unbuiltFirmware();
}
void View::setModLedStates() {
	unbuiltFirmware();
}
bool WaveformRenderer::renderAsSingleRow(Sample* /*sample*/, int64_t /*xScroll*/, uint64_t /*xZoom*/,
                                         RGB* /*thisImage*/, WaveformRenderData* /*data*/, SampleRecorder* /*recorder*/,
                                         RGB /*rgb*/, bool /*reversed*/, int32_t /*xStart*/, int32_t /*xEnd*/) {
	unbuiltFirmware();
}
void menu_item::DxParam::openForOpOrGlobal(int /*op*/) {
	unbuiltFirmware();
}
void ui::keyboard::KeyboardScreen::flashDefaultRootNote() {
	unbuiltFirmware();
}
// Its return type is looked up in the class, where the firmware names it.
auto ui::keyboard::layout::ColumnControlState::getColumnForFunc(ColumnControlFunction /*func*/) -> ControlColumn* {
	unbuiltFirmware();
}
void ui::keyboard::layout::ColumnControlState::readFromFile(Deserializer& /*reader*/) {
	unbuiltFirmware();
}
void ui::keyboard::layout::ColumnControlState::writeToFile(Serializer& /*writer*/) {
	unbuiltFirmware();
}
void enterUIMode(uint32_t /*uiMode*/) {
	unbuiltFirmware();
}
void renderUIsForOled() {
	unbuiltFirmware();
}
bool isUIModeWithinRange(const uint32_t* /*modes*/) {
	unbuiltFirmware();
}
bool rootUIIsClipMinderScreen() {
	unbuiltFirmware();
}
int32_t computeCurrentValueForUnsignedMenuItem(uint32_t /*value*/) {
	unbuiltFirmware();
}
void View::startParamAutomationTimers() {
	unbuiltFirmware();
}
} // namespace deluge::gui
// NOLINTEND(readability-convert-member-functions-to-static,readability-make-member-function-const)
