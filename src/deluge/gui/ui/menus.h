#pragma once
#include "gui/menu_item/audio_clip/audio_source_selector.h"
#include "gui/menu_item/audio_clip/sample_marker_editor.h"
#include "gui/menu_item/edit_name.h"
#include "gui/menu_item/filter/param.h"
#include "gui/menu_item/firmware/version.h"
#include "gui/menu_item/note/fill.h"
#include "gui/menu_item/note/iterance_divisor.h"
#include "gui/menu_item/note/iterance_preset.h"
#include "gui/menu_item/note/iterance_step_toggle.h"
#include "gui/menu_item/note/param_locks.h"
#include "gui/menu_item/note/probability.h"
#include "gui/menu_item/note/velocity.h"
#include "gui/menu_item/note_row/fill.h"
#include "gui/menu_item/note_row/iterance_divisor.h"
#include "gui/menu_item/note_row/iterance_preset.h"
#include "gui/menu_item/note_row/iterance_step_toggle.h"
#include "gui/menu_item/note_row/probability.h"
#include "gui/menu_item/osc/audio_recorder.h"
#include "gui/menu_item/osc/source/wave_index.h"
#include "gui/menu_item/osc/sync.h"
#include "gui/menu_item/patch_cables.h"
#include "gui/menu_item/patched_param/integer_non_fm.h"
#include "gui/menu_item/randomizer/midi_cv/note_probability.h"
#include "gui/menu_item/randomizer/midi_cv/spread_velocity.h"
#include "gui/menu_item/randomizer/randomizer_lock.h"
#include "gui/menu_item/randomizer/randomizer_unpatched_param.h"
#include "gui/menu_item/sample/end.h"
#include "gui/menu_item/sample/start.h"
#include "gui/menu_item/sequence/direction.h"
#include "gui/menu_item/source/patched_param/modulator_level.h"
#include "gui/menu_item/stem_export/start.h"
#include "gui/menu_item/submenu.h"
#include "gui/menu_item/submenu/mod_fx.h"

namespace deluge::gui::menu_item {
class HorizontalMenu;
class HorizontalMenuGroup;
class HorizontalMenuContainer;
namespace note {
class Clipboard;
} // namespace note
namespace sample {
class SlotPicker;
enum class SlotPickerTarget : uint8_t;
} // namespace sample
} // namespace deluge::gui::menu_item
class ModControllableAudio;

namespace deluge::gui {

extern gui::menu_item::patched_param::IntegerNonFM noiseMenu;
extern gui::menu_item::osc::Sync oscSyncMenu;
extern gui::menu_item::osc::source::WaveIndex source0WaveIndexMenu;
extern gui::menu_item::osc::source::WaveIndex source1WaveIndexMenu;

extern gui::menu_item::sample::Start sample0StartMenu;
extern gui::menu_item::sample::Start sample1StartMenu;
extern gui::menu_item::sample::End sample0EndMenu;
extern gui::menu_item::sample::End sample1EndMenu;
extern gui::menu_item::osc::AudioRecorder sample0RecorderMenu;
extern gui::menu_item::osc::AudioRecorder sample1RecorderMenu;
extern gui::menu_item::audio_clip::SampleMarkerEditor audioClipSampleMarkerEditorMenuStart;
extern gui::menu_item::audio_clip::SampleMarkerEditor audioClipSampleMarkerEditorMenuEnd;
extern gui::menu_item::EditName nameEditMenu;
extern gui::menu_item::EditName drumNameEditMenu;
extern gui::menu_item::Submenu editNameMenu;
extern gui::menu_item::Submenu dxMenu;
extern gui::menu_item::Submenu stemExportMenu;
extern gui::menu_item::stem_export::Start startStemExportMenu;

extern gui::menu_item::firmware::Version firmwareVersionMenu;
extern gui::menu_item::sequence::Direction sequenceDirectionMenu;
extern gui::menu_item::Submenu soundEditorRootMenuMIDIOrCV;
extern gui::menu_item::Submenu soundEditorRootMenuMidiDrum;
extern gui::menu_item::Submenu soundEditorRootMenuGateDrum;
extern gui::menu_item::Submenu soundEditorRootMenuAudioClip;
extern gui::menu_item::Submenu soundEditorRootMenuPerformanceView;
extern gui::menu_item::Submenu soundEditorRootMenuSongView;
extern gui::menu_item::Submenu soundEditorRootMenuKitGlobalFX;
extern gui::menu_item::Submenu soundEditorRootMenuDrum;
extern gui::menu_item::Submenu soundEditorRootMenu;
extern gui::menu_item::Submenu settingsRootMenu;
extern gui::menu_item::submenu::ModFxHorizontalMenu globalModFXMenu;
extern gui::menu_item::submenu::ModFxHorizontalMenu modFXMenu;

extern gui::menu_item::randomizer::RandomizerLock randomizerLockMenu;
extern gui::menu_item::randomizer::RandomizerUnpatchedParam spreadVelocityMenu;
extern gui::menu_item::randomizer::RandomizerUnpatchedParam randomizerNoteProbabilityMenu;
extern gui::menu_item::randomizer::midi_cv::SpreadVelocity spreadVelocityMenuMIDIOrCV;
extern gui::menu_item::randomizer::midi_cv::NoteProbability randomizerNoteProbabilityMenuMIDIOrCV;

// note editor menu's
extern gui::menu_item::HorizontalMenu noteEditorRootMenu;
extern gui::menu_item::note::Velocity noteVelocityMenu;
extern gui::menu_item::note::Probability noteProbabilityMenu;
extern gui::menu_item::note::IterancePreset noteIteranceMenu;
extern gui::menu_item::note::IteranceDivisor noteCustomIteranceDivisor;
extern gui::menu_item::note::IteranceStepToggle noteCustomIteranceStep1;
extern gui::menu_item::note::IteranceStepToggle noteCustomIteranceStep2;
extern gui::menu_item::note::IteranceStepToggle noteCustomIteranceStep3;
extern gui::menu_item::note::IteranceStepToggle noteCustomIteranceStep4;
extern gui::menu_item::note::IteranceStepToggle noteCustomIteranceStep5;
extern gui::menu_item::note::IteranceStepToggle noteCustomIteranceStep6;
extern gui::menu_item::note::IteranceStepToggle noteCustomIteranceStep7;
extern gui::menu_item::note::IteranceStepToggle noteCustomIteranceStep8;
extern gui::menu_item::note::Fill noteFillMenu;
extern gui::menu_item::note::ParamLocks noteParamLocksMenu;
extern gui::menu_item::note::ParamLockValue noteParamLockValueMenu;
extern gui::menu_item::note::Clipboard notePasteFirmlyMenu;
extern gui::menu_item::note::Clipboard notePasteGentlyMenu;
// note row editor menu's
extern gui::menu_item::HorizontalMenu noteRowEditorRootMenu;
extern gui::menu_item::note_row::Probability noteRowProbabilityMenu;
extern gui::menu_item::note_row::IterancePreset noteRowIteranceMenu;
extern gui::menu_item::note_row::IteranceDivisor noteRowCustomIteranceDivisor;
extern gui::menu_item::note_row::IteranceStepToggle noteRowCustomIteranceStep1;
extern gui::menu_item::note_row::IteranceStepToggle noteRowCustomIteranceStep2;
extern gui::menu_item::note_row::IteranceStepToggle noteRowCustomIteranceStep3;
extern gui::menu_item::note_row::IteranceStepToggle noteRowCustomIteranceStep4;
extern gui::menu_item::note_row::IteranceStepToggle noteRowCustomIteranceStep5;
extern gui::menu_item::note_row::IteranceStepToggle noteRowCustomIteranceStep6;
extern gui::menu_item::note_row::IteranceStepToggle noteRowCustomIteranceStep7;
extern gui::menu_item::note_row::IteranceStepToggle noteRowCustomIteranceStep8;
extern gui::menu_item::note_row::Fill noteRowFillMenu;

extern gui::menu_item::PatchCables patchCablesMenu;
extern gui::menu_item::source::patched_param::ModulatorLevel modulator0Volume;
extern gui::menu_item::source::patched_param::ModulatorLevel modulator1Volume;

extern MenuItem* midiOrCVParamShortcuts[kDisplayHeight];
extern MenuItem* midiDrumParamShortcuts[kDisplayHeight];
extern MenuItem* gateDrumParamShortcuts[kDisplayHeight];
extern MenuItem* paramShortcutsForSounds[kDisplayWidth][kDisplayHeight];
extern MenuItem* paramShortcutsForSoundsSecondLayer[kDisplayWidth][kDisplayHeight];
extern MenuItem* paramShortcutsForAudioClips[kDisplayWidth][kDisplayHeight];
extern MenuItem* paramShortcutsForSongView[kDisplayWidth][kDisplayHeight];
extern MenuItem* paramShortcutsForKitGlobalFX[kDisplayWidth][kDisplayHeight];

extern deluge::vector<gui::menu_item::HorizontalMenu*> horizontalMenusChainForSound;
extern deluge::vector<gui::menu_item::HorizontalMenu*> horizontalMenusChainForKit;
extern deluge::vector<gui::menu_item::HorizontalMenu*> horizontalMenusChainForSong;
extern deluge::vector<gui::menu_item::HorizontalMenu*> horizontalMenusChainForAudioClip;
extern deluge::vector<gui::menu_item::HorizontalMenu*> horizontalMenusChainForMidiOrCv;
extern deluge::vector<gui::menu_item::HorizontalMenuContainer*> horizontalMenuContainers;

extern gui::menu_item::HorizontalMenuGroup sourceMenuGroup;

/// The item a shortcut opens instead for a sound or clip running the legacy distortions (the legacy saturation for
/// the smooth one), or nullptr
MenuItem* legacyShortcutFallback(const MenuItem* item);
extern gui::menu_item::HorizontalMenu audioClipSampleMenu;

/// The slot picker an oscillator FILE, START, END or TRANSPOSE shortcut pad leads to on this sound, when that
/// oscillator uses variants, or nullptr when the pad opens its own item as on main. Fills in which of the four
/// pads it is when target isn't null. Always nullptr in an audio clip, whose FILE pad is the same item.
gui::menu_item::sample::SlotPicker* getSlotPickerForShortcut(MenuItem* item, ModControllableAudio* modControllable,
                                                             gui::menu_item::sample::SlotPickerTarget* target);

} // namespace deluge::gui

using deluge::gui::audioClipSampleMarkerEditorMenuEnd;
using deluge::gui::audioClipSampleMarkerEditorMenuStart;
using deluge::gui::audioClipSampleMenu;
using deluge::gui::drumNameEditMenu;
using deluge::gui::dxMenu;
using deluge::gui::editNameMenu;
using deluge::gui::firmwareVersionMenu;
using deluge::gui::gateDrumParamShortcuts;
using deluge::gui::getSlotPickerForShortcut;
using deluge::gui::globalModFXMenu;
using deluge::gui::horizontalMenuContainers;
using deluge::gui::horizontalMenusChainForAudioClip;
using deluge::gui::horizontalMenusChainForKit;
using deluge::gui::horizontalMenusChainForMidiOrCv;
using deluge::gui::horizontalMenusChainForSong;
using deluge::gui::horizontalMenusChainForSound;
using deluge::gui::legacyShortcutFallback;
using deluge::gui::midiDrumParamShortcuts;
using deluge::gui::midiOrCVParamShortcuts;
using deluge::gui::modFXMenu;
using deluge::gui::modulator0Volume;
using deluge::gui::modulator1Volume;
using deluge::gui::nameEditMenu;
using deluge::gui::noiseMenu;
using deluge::gui::noteCustomIteranceDivisor;
using deluge::gui::noteCustomIteranceStep1;
using deluge::gui::noteCustomIteranceStep2;
using deluge::gui::noteCustomIteranceStep3;
using deluge::gui::noteCustomIteranceStep4;
using deluge::gui::noteCustomIteranceStep5;
using deluge::gui::noteCustomIteranceStep6;
using deluge::gui::noteCustomIteranceStep7;
using deluge::gui::noteCustomIteranceStep8;
using deluge::gui::noteEditorRootMenu;
using deluge::gui::noteFillMenu;
using deluge::gui::noteIteranceMenu;
using deluge::gui::noteParamLocksMenu;
using deluge::gui::noteParamLockValueMenu;
using deluge::gui::noteProbabilityMenu;
using deluge::gui::noteRowCustomIteranceDivisor;
using deluge::gui::noteRowCustomIteranceStep1;
using deluge::gui::noteRowCustomIteranceStep2;
using deluge::gui::noteRowCustomIteranceStep3;
using deluge::gui::noteRowCustomIteranceStep4;
using deluge::gui::noteRowCustomIteranceStep5;
using deluge::gui::noteRowCustomIteranceStep6;
using deluge::gui::noteRowCustomIteranceStep7;
using deluge::gui::noteRowCustomIteranceStep8;
using deluge::gui::noteRowEditorRootMenu;
using deluge::gui::noteRowFillMenu;
using deluge::gui::noteRowIteranceMenu;
using deluge::gui::noteRowProbabilityMenu;
using deluge::gui::noteVelocityMenu;
using deluge::gui::oscSyncMenu;
using deluge::gui::paramShortcutsForAudioClips;
using deluge::gui::paramShortcutsForKitGlobalFX;
using deluge::gui::paramShortcutsForSongView;
using deluge::gui::paramShortcutsForSounds;
using deluge::gui::paramShortcutsForSoundsSecondLayer;
using deluge::gui::patchCablesMenu;
using deluge::gui::randomizerLockMenu;
using deluge::gui::randomizerNoteProbabilityMenu;
using deluge::gui::randomizerNoteProbabilityMenuMIDIOrCV;
using deluge::gui::sample0EndMenu;
using deluge::gui::sample0RecorderMenu;
using deluge::gui::sample0StartMenu;
using deluge::gui::sample1EndMenu;
using deluge::gui::sample1RecorderMenu;
using deluge::gui::sample1StartMenu;
using deluge::gui::sequenceDirectionMenu;
using deluge::gui::settingsRootMenu;
using deluge::gui::soundEditorRootMenu;
using deluge::gui::soundEditorRootMenuAudioClip;
using deluge::gui::soundEditorRootMenuDrum;
using deluge::gui::soundEditorRootMenuGateDrum;
using deluge::gui::soundEditorRootMenuKitGlobalFX;
using deluge::gui::soundEditorRootMenuMidiDrum;
using deluge::gui::soundEditorRootMenuMIDIOrCV;
using deluge::gui::soundEditorRootMenuPerformanceView;
using deluge::gui::soundEditorRootMenuSongView;
using deluge::gui::source0WaveIndexMenu;
using deluge::gui::source1WaveIndexMenu;
using deluge::gui::sourceMenuGroup;
using deluge::gui::spreadVelocityMenu;
using deluge::gui::spreadVelocityMenuMIDIOrCV;
using deluge::gui::startStemExportMenu;
using deluge::gui::stemExportMenu;
