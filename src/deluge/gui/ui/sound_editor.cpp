
#include "gui/ui/sound_editor.h"
#include "definitions_cxx.hpp"
#include "extern.h"
#include "gui/l10n/l10n.h"
#include "gui/l10n/language.h"
#include "gui/l10n/strings.h"
#include "gui/menu_item/dx/param.h"
#include "gui/menu_item/file_selector.h"
#include "gui/menu_item/horizontal_menu.h"
#include "gui/menu_item/horizontal_menu_group.h"
#include "gui/menu_item/menu_item.h"
#include "gui/menu_item/mpe/zone_num_member_channels.h"
#include "gui/menu_item/multi_range.h"
#include "gui/menu_item/sample/round_robin.h"
#include "gui/menu_item/sample/slot_picker.h"
#include "gui/ui/audio_recorder.h"
#include "gui/ui/browser/sample_browser.h"
#include "gui/ui/keyboard/keyboard_screen.h"
#include "gui/ui/menus.h"
#include "gui/ui/rename/rename_drum_ui.h"
#include "gui/ui/sample_marker_editor.h"
#include "gui/ui/save/save_instrument_preset_ui.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/arranger_view.h"
#include "gui/views/automation_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/note_clipboard.h"
#include "gui/views/performance_view.h"
#include "gui/views/session_view.h"
#include "gui/views/view.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "hid/matrix/matrix_driver.h"
#include "hid/mic_velocity/mic_velocity.h"
#include "io/debug/log.h"
#include "io/midi/midi_device.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_follow.h"
#include "memory/general_memory_allocator.h"
#include "menus.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/instrument_clip_minder.h"
#include "model/drum/non_audio_drum.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/note_spelling.h"
#include "model/song/song.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "processing/source.h"
#include "storage/flash_storage.h"
#include "storage/multi_range/multisample_range.h"
#include "util/comparison.h"

using namespace deluge;
using namespace deluge::gui;
using namespace deluge::gui::menu_item;

#define comingSoonMenu (MenuItem*)0xFFFFFFFF

namespace deluge::gui {

// 255 means none. 254 means soon
PatchSource modSourceShortcuts[2][8] = {
    {
        PatchSource::NOT_AVAILABLE,
        PatchSource::NOT_AVAILABLE,
        PatchSource::NOT_AVAILABLE,
        PatchSource::NOT_AVAILABLE,
        PatchSource::NOT_AVAILABLE,
        PatchSource::LFO_GLOBAL_1,
        PatchSource::ENVELOPE_0,
        PatchSource::X,
    },
    {
        PatchSource::AFTERTOUCH,
        PatchSource::VELOCITY,
        PatchSource::RANDOM,
        PatchSource::NOTE,
        PatchSource::SIDECHAIN,
        PatchSource::LFO_LOCAL_1,
        PatchSource::ENVELOPE_1,
        PatchSource::Y,
    },
};

PatchSource modSourceShortcutsSecondLayer[2][8] = {
    {
        PatchSource::NOT_AVAILABLE,
        PatchSource::NOT_AVAILABLE,
        PatchSource::NOT_AVAILABLE,
        PatchSource::NOT_AVAILABLE,
        PatchSource::NOT_AVAILABLE,
        PatchSource::LFO_GLOBAL_2,
        PatchSource::ENVELOPE_2,
        PatchSource::NOT_AVAILABLE,
    },
    {
        PatchSource::NOT_AVAILABLE,
        PatchSource::NOT_AVAILABLE,
        PatchSource::NOT_AVAILABLE,
        PatchSource::NOT_AVAILABLE,
        PatchSource::NOT_AVAILABLE,
        PatchSource::LFO_LOCAL_2,
        PatchSource::ENVELOPE_3,
        PatchSource::NOT_AVAILABLE,
    },
};

constexpr RGB sample_colour = colours::green;
constexpr RGB main_osc_colour = colours::blue;
constexpr RGB fm_osc_colour = colours::purple;
constexpr RGB synth_global_colour = colours::amber;
constexpr RGB waveshape_colour = colours::red;
constexpr RGB noise_colour = colours::darkblue;
constexpr RGB env_colour = colours::green;
constexpr RGB lfo_colour = colours::pastel::green;
constexpr RGB arp_colour = colours::pastel::blue;
constexpr RGB sidechain_colour = colours::yellow_orange;
constexpr RGB filter_colour = colours::red_orange;
constexpr RGB eq_colour = colours::magenta;
constexpr RGB fx_colour = colours::orange;
constexpr RGB reverb_colour = colours::red;
constexpr RGB delay_colour = colours::cyan;
constexpr RGB mod_source_colour = colours::blue;
constexpr RGB none_colour = colours::black;
constexpr RGB meta_colour = colours::white;
// clang-format off
constexpr RGB shortcut_colours [][kDisplayHeight] = {
  // Post V3
    {sample_colour,			sample_colour,			sample_colour,			sample_colour,			sample_colour,			sample_colour,		sample_colour,		sample_colour		},
	{sample_colour,			sample_colour,			sample_colour,			sample_colour,			sample_colour,			sample_colour,		sample_colour,		sample_colour		},
	{main_osc_colour,		main_osc_colour,		main_osc_colour,		main_osc_colour,		main_osc_colour,		main_osc_colour,	main_osc_colour,	noise_colour		},
	{main_osc_colour,		main_osc_colour,		main_osc_colour,		main_osc_colour,		main_osc_colour,		main_osc_colour,	main_osc_colour,	main_osc_colour		},
    {fm_osc_colour,			fm_osc_colour,			fm_osc_colour,			fm_osc_colour,			fm_osc_colour,			fm_osc_colour,		none_colour,		meta_colour },
    {fm_osc_colour,			fm_osc_colour,			fm_osc_colour,			fm_osc_colour,			fm_osc_colour,			fm_osc_colour,		fm_osc_colour,		synth_global_colour },
    {synth_global_colour,	synth_global_colour,	synth_global_colour,    synth_global_colour,     synth_global_colour,	waveshape_colour,	waveshape_colour,	waveshape_colour    },
    {synth_global_colour,	synth_global_colour,	synth_global_colour,    synth_global_colour,     synth_global_colour,	waveshape_colour,	waveshape_colour,	waveshape_colour    },
    {env_colour,				env_colour,				env_colour,				env_colour,				filter_colour,			filter_colour,		filter_colour,		filter_colour       },
    {env_colour,				env_colour,				env_colour,				env_colour,				filter_colour,			filter_colour,		filter_colour,		filter_colour       },
    {sidechain_colour,		sidechain_colour,		sidechain_colour,		sidechain_colour,       sidechain_colour,		sidechain_colour,	eq_colour,			eq_colour			},
	{arp_colour,				arp_colour,				arp_colour,             arp_colour,             arp_colour,				meta_colour,		eq_colour,			eq_colour			},
    {lfo_colour,				lfo_colour,				lfo_colour,             fx_colour,              fx_colour,				fx_colour,			fx_colour,			fx_colour           },
    {lfo_colour,				lfo_colour,				lfo_colour,             reverb_colour,          reverb_colour,			reverb_colour,		reverb_colour,		reverb_colour       },
	{delay_colour,			delay_colour,			delay_colour,           delay_colour,           delay_colour,			none_colour,		none_colour,		none_colour   },
	{none_colour,			synth_global_colour,	synth_global_colour,    synth_global_colour,    none_colour,			none_colour,		none_colour,		none_colour   },
};

//clang-format on

static bool isDxShortcutLayoutActive() {
	return getCurrentUI() == &soundEditor && soundEditor.getCurrentMenuItem() == &dxParam
	       && runtimeFeatureSettings.get(RuntimeFeatureSettingType::EnableDX7Engine) == RuntimeFeatureStateToggle::On;
}

// Each column lists rows from bottom to top: LFO, pitch envelope/global, then operators 1–6.
// The last three columns select velocity sensitivity, amplitude modulation sensitivity, and rate scaling.
// clang-format off
constexpr RGB dx_shortcut_colours[][kDisplayHeight] = {
	{colours::pastel::blue , colours::pastel::green, colours::cyan         , colours::cyan         , colours::cyan         , colours::cyan         , colours::cyan         , colours::cyan},
	{colours::pastel::blue , colours::pastel::green, colours::cyan         , colours::cyan         , colours::cyan         , colours::cyan         , colours::cyan         , colours::cyan},
	{colours::pastel::blue , colours::pastel::green, colours::cyan         , colours::cyan         , colours::cyan         , colours::cyan         , colours::cyan         , colours::cyan},
	{colours::pastel::blue , colours::pastel::green, colours::cyan         , colours::cyan         , colours::cyan         , colours::cyan         , colours::cyan         , colours::cyan},
	{colours::pastel::blue , colours::pastel::green, colours::cyan         , colours::cyan         , colours::cyan         , colours::cyan         , colours::cyan         , colours::cyan},
	{colours::pastel::blue , colours::pastel::green, colours::cyan         , colours::cyan         , colours::cyan         , colours::cyan         , colours::cyan         , colours::cyan},
	{colours::pastel::blue , colours::pastel::green, colours::cyan         , colours::cyan         , colours::cyan         , colours::cyan         , colours::cyan         , colours::cyan},
	{colours::yellow_orange, colours::pastel::green, colours::cyan         , colours::cyan         , colours::cyan         , colours::cyan         , colours::cyan         , colours::cyan},
	{none_colour           , colours::orange       , colours::yellow       , colours::yellow       , colours::yellow       , colours::yellow       , colours::yellow       , colours::yellow},
	{none_colour           , colours::grey         , colours::yellow       , colours::yellow       , colours::yellow       , colours::yellow       , colours::yellow       , colours::yellow},
	{none_colour           , colours::magenta      , colours::yellow       , colours::yellow       , colours::yellow       , colours::yellow       , colours::yellow       , colours::yellow},
	{none_colour           , none_colour           , colours::yellow       , colours::yellow       , colours::yellow       , colours::yellow       , colours::yellow       , colours::yellow},
	{none_colour           , none_colour           , colours::yellow       , colours::yellow       , colours::yellow       , colours::yellow       , colours::yellow       , colours::yellow},
	{none_colour           , none_colour           , colours::purple       , colours::purple       , colours::purple       , colours::purple       , colours::purple       , colours::purple},
	{none_colour           , none_colour           , colours::purple       , colours::purple       , colours::purple       , colours::purple       , colours::purple       , colours::purple},
	{none_colour           , none_colour           , colours::purple       , colours::purple       , colours::purple       , colours::purple       , colours::purple       , colours::purple},
};
// clang-format on

bool isRelevant(ModControllableAudio* forThing, MenuItem* menuitem, int32_t thing) {
	// On an oscillator that uses variants, its sample pads lead to its slot picker, so they're live there
	// even though the items main opens have stepped aside.
	if (getSlotPickerForShortcut(menuitem, forThing, nullptr) != nullptr) {
		return true;
	}
	// we have a menuitem, and we either have nothing to check or we checked and it's relevant
	return ((menuitem != nullptr) and (menuitem != comingSoonMenu))
	       and ((forThing == nullptr) or menuitem->isRelevant(forThing, thing));
}

void SoundEditor::renderMainShortcutsOnly(ModControllableAudio* forThing, RGB image[][kDisplayWidth + kSideBarWidth],
                                          uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth],
                                          bool doKitAffectEntire) {
	// Apply grey-out before sending the overlay, cancelling any previous fade in either direction.
	PadLEDs::doGreyoutInstantly();
	PadLEDs::sendOutSidebarColoursSoon();
	const bool dxShortcuts = isDxShortcutLayoutActive();

	// Draw the static shortcut colour map first, so that the shortcut blink (handled separately via
	// PadLEDs::flashMainPad on the PIC) gets overlaid on top of it, instead of replacing the whole display.
	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
		for (int32_t xDisplay = 0; xDisplay < kDisplayWidth; xDisplay++) {
			auto [menuitem, _] = get_basic_shortcut_action(xDisplay, yDisplay, doKitAffectEntire);
			if (MenuItem* legacy = legacyShortcutFallback(menuitem);
			    legacy != nullptr && !isRelevant(forThing, menuitem, xDisplay % 2)) {
				menuitem = legacy;
			}
			if (dxShortcuts) {
				image[yDisplay][xDisplay] = dx_shortcut_colours[xDisplay][yDisplay];
			}
			else if (isRelevant(forThing, menuitem, xDisplay % 2)) {
				image[yDisplay][xDisplay] = shortcut_colours[xDisplay][yDisplay];
			}
			else {
				image[yDisplay][xDisplay] = none_colour;
			}

			occupancyMask[yDisplay][xDisplay] = 64;
		}
	}
}

bool SoundEditor::should_render_shortcut_overlay() {
	// don't render overlay if feature is turned off
	if (runtimeFeatureSettings.get(RuntimeFeatureSettingType::ShortcutOverlay)
	    == static_cast<uint32_t>(RuntimeFeatureStateShortcutOverlay::Off)) {
		return false;
	}

	// don't render overlay if you're not holding shift
	if (!Buttons::isShiftButtonPressed()) {
		return false;
	}

	// don't render overlay if you're not in sound editor (e.g. you're in settings menu or note/note row editors)
	return in_sound_editor();
}

// check if we're really in a sound editing menu (e.g. grid shortcut relevant)
// sound editor class is also used to render settings menu, note editor menu and note row editor menu
bool SoundEditor::in_sound_editor() {
	return getCurrentUI() == &soundEditor && !inSettingsMenu() && !inNoteEditor() && !inNoteRowEditor();
	;
}

// Exclude the shortcut being considered, matching the source-press gesture.
static bool isOtherModSourcePadPressed(int32_t x, int32_t y) {
	for (int32_t source_x = 14; source_x < 16; source_x++) {
		for (int32_t source_y = source_x == 14 ? 5 : 0; source_y < kDisplayHeight; source_y++) {
			if ((source_x != x || source_y != y) && matrixDriver.isPadPressed(source_x, source_y)) {
				return true;
			}
		}
	}
	return false;
}

bool SoundEditor::renderMainPads(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
                                 uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], bool drawUndefinedArea) {

	if (!image) {
		return should_render_shortcut_overlay();
	}
	// Restore the underlying UI grey-out when the overlay disappears.
	if (haveRenderedPads && !should_render_shortcut_overlay()) {
		PadLEDs::reassessGreyout();
	}
	if (!should_render_shortcut_overlay()) {
		if (haveRenderedPads) {
			for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
				if (whichRows & (1 << yDisplay)) {
					// clear this row of the pad image
					std::fill(image[yDisplay], image[yDisplay] + kDisplayWidth + kSideBarWidth, colours::black);
					if (occupancyMask) {
						memset(occupancyMask[yDisplay], 0, kDisplayWidth + kSideBarWidth);
					}
				}
			}
			haveRenderedPads = false;
		}

		D_PRINTLN("shortcut overlay not rendered");
		return false; // show root UI
	}

	D_PRINTLN("rendering pad colours");

	renderMainShortcutsOnly(currentModControllable, image, occupancyMask, editingKitAffectEntire());

	MenuItem* item = getCurrentMenuItem();
	if (item) {
		auto param = item->getParamIndex();
		auto kind = item->getParamKind();
		auto patchable = kind == params::Kind::PATCHED;
		if (kind == params::Kind::PATCH_CABLE) {
			param = soundEditor.patchingParamSelected;
			kind = params::Kind::PATCHED;
			patchable = true;
		}
		if (patchable && currentSound != nullptr) {
			const bool is_volume = param == params::GLOBAL_VOLUME_POST_FX
			                       || param == params::GLOBAL_VOLUME_POST_REVERB_SEND || param == params::LOCAL_VOLUME;
			auto source_is_allowed = [&](PatchSource source, bool edits_range) {
				if (source >= kLastPatchSource) {
					return false;
				}
				if (edits_range) {
					// Match PatchCableStrength::checkPermissionToBeginSession for cable ranges.
					return source < kFirstLocalSource || param < params::FIRST_GLOBAL;
				}
				auto can_patch = [&](uint8_t destination) {
					return currentSound->maySourcePatchToParam(source, destination, currentParamManager)
					       != PatchCableAcceptance::DISALLOWED;
				};
				// Volume selects its physical destination according to the source.
				if (is_volume) {
					return can_patch(params::GLOBAL_VOLUME_POST_FX) || can_patch(params::LOCAL_VOLUME)
					       || can_patch(params::GLOBAL_VOLUME_POST_REVERB_SEND);
				}
				return can_patch(param);
			};
			for (int32_t x = 0; x < 2; x++) {
				for (int32_t y = 0; y < kDisplayHeight; y++) {
					const bool previous_press_still_active = isOtherModSourcePadPressed(x + 14, y);
					auto target = PatchingSourceShortcutTarget::PARAMETER;
					for (int32_t depth = navigationDepth; depth >= 0; depth--) {
						target = menuItemNavigationRecord[depth]->getPatchingSourceShortcutTarget(
						    previous_press_still_active);
						if (target != PatchingSourceShortcutTarget::PARENT) {
							break;
						}
					}
					const bool edits_range = target == PatchingSourceShortcutTarget::RANGE;
					if (source_is_allowed(modSourceShortcuts[x][y], edits_range)
					    || source_is_allowed(modSourceShortcutsSecondLayer[x][y], edits_range)) {
						image[y][x + kDisplayWidth - 2] = mod_source_colour;
					}
					// Otherwise retain the parameter shortcut underneath, if there is one.
				}
			}
		}
	}

	haveRenderedPads = true;

	return true;
}

void SoundEditor::setShortcutsVersion(int32_t newVersion) {

	shortcutsVersion = newVersion;

	switch (newVersion) {

	case SHORTCUTS_VERSION_1:

		paramShortcutsForAudioClips[0][7] = &audioClipSampleMarkerEditorMenuStart;
		paramShortcutsForAudioClips[1][7] = &audioClipSampleMarkerEditorMenuStart;

		paramShortcutsForAudioClips[0][6] = &audioClipSampleMarkerEditorMenuEnd;
		paramShortcutsForAudioClips[1][6] = &audioClipSampleMarkerEditorMenuEnd;

		paramShortcutsForSounds[0][6] = &sample0EndMenu;
		paramShortcutsForSounds[1][6] = &sample1EndMenu;

		paramShortcutsForSounds[2][6] = &source0WaveIndexMenu;
		paramShortcutsForSounds[3][6] = &source1WaveIndexMenu;

		paramShortcutsForSounds[2][7] = &noiseMenu;
		paramShortcutsForSounds[3][7] = &oscSyncMenu;

		modSourceShortcuts[0][7] = PatchSource::NOT_AVAILABLE;
		modSourceShortcuts[1][7] = PatchSource::NOT_AVAILABLE;

		break;

	default: // VERSION_3
		// Uses defaults
		break;
	}
}

SoundEditor soundEditor{};

SoundEditor::SoundEditor() {
	currentParamShortcutX = kNoSelection;
	timeLastAttemptedAutomatedParamEdit = 0;
	shouldGoUpOneLevelOnBegin = false;
	setupKitGlobalFXMenu = false;
	selectedNoteRow = false;
	resetSourceBlinks();
}

void SoundEditor::resetSourceBlinks() {
	memset(sourceShortcutBlinkFrequencies, 255, sizeof(sourceShortcutBlinkFrequencies));
	memset(sourceShortcutBlinkColours, 0, sizeof(sourceShortcutBlinkColours));
	memset(source_shortcut_blink_alternates, 0, sizeof(source_shortcut_blink_alternates));
}

bool SoundEditor::editingKit() {
	return getCurrentOutputType() == OutputType::KIT;
}

bool SoundEditor::editingKitAffectEntire() const {
	return getCurrentOutputType() == OutputType::KIT && setupKitGlobalFXMenu;
}

bool SoundEditor::shouldEditKitAffectEntire() {
	// The song's menu opens with no current clip, e.g. once the clip last entered is deleted, and with no clip there's
	// no kit
	if (getCurrentClip() == nullptr) {
		return false;
	}
	auto kit = (getCurrentOutputType() == OutputType::KIT);
	if (!kit) {
		return false;
	}
	return getCurrentInstrumentClip()->affectEntire;
}

bool SoundEditor::wouldEditKitAffectEntire() {
	return isUIOpen(this) ? editingKitAffectEntire() : shouldEditKitAffectEntire();
}

bool SoundEditor::editingKitRow() {
	return getCurrentOutputType() == OutputType::KIT && !setupKitGlobalFXMenu;
}

bool SoundEditor::editingCVOrMIDIClip() {
	return (getCurrentOutputType() == OutputType::MIDI_OUT || getCurrentOutputType() == OutputType::CV);
}

bool SoundEditor::editingNonAudioDrumRow() {
	auto* kit = getCurrentKit();
	if (kit == nullptr || kit->selectedDrum == nullptr) {
		return false;
	}
	auto selectedDrumType = kit->selectedDrum->type;
	return selectedDrumType == DrumType::MIDI || selectedDrumType == DrumType::GATE;
}

/// edge case of having a kit but no drum selected and not affect entire
bool SoundEditor::editingNothing() {
	auto* kit = getCurrentKit();
	auto* clip = getCurrentInstrumentClip();
	if (kit != nullptr and kit->selectedDrum == nullptr and (clip != nullptr) and not clip->affectEntire) {
		return true;
	}
	return false;
}

bool SoundEditor::editingMidiDrumRow() {
	auto* kit = getCurrentKit();
	if (kit == nullptr || kit->selectedDrum == nullptr) {
		return false;
	}
	auto selectedDrumType = kit->selectedDrum->type;
	return selectedDrumType == DrumType::MIDI;
}

bool SoundEditor::editingGateDrumRow() {
	auto* kit = getCurrentKit();
	if (kit == nullptr || kit->selectedDrum == nullptr) {
		return false;
	}
	auto selectedDrumType = kit->selectedDrum->type;
	return selectedDrumType == DrumType::GATE;
}

void SoundEditor::setCurrentSource(int32_t sourceIndex) {
	currentSource = &currentSound->sources[sourceIndex];
	currentSourceIndex = sourceIndex;
	currentSampleControls = &currentSource->sampleControls;

	if (currentMultiRange == nullptr && currentSource->ranges.getNumElements()) {
		currentMultiRange = static_cast<MultisampleRange*>(currentSource->ranges.getElement(0));
	}
}

bool SoundEditor::getGreyoutColsAndRows(uint32_t* cols, uint32_t* rows) {
	if (should_render_shortcut_overlay()) {
		*cols = 0xFFFFFFFF;
		*rows = 0;
		return true;
	}

	bool doGreyout = true;

	RootUI* rootUI = getRootUI();
	UIType uiType = UIType::NONE;
	if (rootUI) {
		uiType = rootUI->getUIType();
	}

	switch (uiType) {
	case UIType::KEYBOARD_SCREEN:
		// don't greyout keyboard screen
		doGreyout = false;
		break;
	case UIType::AUTOMATION:
		// only greyout if you're not in automation editor
		doGreyout = !automationView.inAutomationEditor();
		if (doGreyout) {
			*cols = 0xFFFFFFFC; // don't greyout sidebar
		}
		break;
	case UIType::INSTRUMENT_CLIP:
		if (inNoteEditor()) {
			*cols = 0x03; // greyout sidebar
			*rows = 0x0;
		}
		else if (inNoteRowEditor()) {
			// don't greyout note row editor
			doGreyout = false;
		}
		else {
			*cols = 0xFFFFFFFE;
		}
		break;
	case UIType::PERFORMANCE:
		doGreyout = false;
		break;
	default:
		*cols = 0xFFFFFFFF;
		break;
	}

	return doGreyout;
}

bool SoundEditor::opened() {
	// we don't want to process select button release when entering menu
	Buttons::selectButtonPressUsedUp = true;

	// Belt and braces: no variant-slot audition override should survive from a previous session.
	MultisampleRange::clearAuditionSlot();

	bool success = beginScreen(); // Could fail for instance if going into WaveformView but sample not found on card, or
	                              // going into SampleBrowser but card not present
	if (!success) {
		return true; // Must return true, which means everything is dealt with - because this UI would already have been
		             // exited if there was a problem
	}
	D_PRINTLN("opening, kit status? %b", this->editingKitAffectEntire());

	uiNeedsRendering(this, 0xFFFFFFFF, 0);
	setLedStates();

	return true;
}

void SoundEditor::focusRegained() {
	// we don't want to process select button release when re-entering menu
	Buttons::selectButtonPressUsedUp = true;

	// If just came back from a deeper nested UI...
	if (shouldGoUpOneLevelOnBegin) {
		goUpOneLevel();
		shouldGoUpOneLevelOnBegin = false;

		// If that already exited this UI, then get out now before setting any LEDs
		if (getCurrentUI() != this) {
			return;
		}

		PadLEDs::skipGreyoutFade();
	}
	else {
		beginScreen();
	}

	uiNeedsRendering(this);
	setLedStates();
}

void SoundEditor::displayOrLanguageChanged() {
	getCurrentMenuItem()->readValueAgain();
}

void SoundEditor::setLedStates() {
	indicator_leds::setLedState(IndicatorLED::SAVE, false); // In case we came from the save-Instrument UI

	// turn off all instrument LED's when entering menu
	indicator_leds::setLedState(IndicatorLED::SYNTH, false);
	indicator_leds::setLedState(IndicatorLED::KIT, false);
	indicator_leds::setLedState(IndicatorLED::MIDI, false);
	indicator_leds::setLedState(IndicatorLED::CV, false);

	indicator_leds::setLedState(IndicatorLED::CROSS_SCREEN_EDIT, false);
	indicator_leds::setLedState(IndicatorLED::SCALE_MODE, false);

	indicator_leds::blinkLed(IndicatorLED::BACK);

	playbackHandler.setLedStates();

	if (!inSettingsMenu()) {
		view.setKnobIndicatorLevels();
		view.setModLedStates();
	}
}

void SoundEditor::enterSubmenu(MenuItem* newItem, MenuItem* navigatedBackwardFrom) {
	// end current menu item session before beginning new menu item session
	endScreen();

	pushNavigationRecord(navigationDepth, newItem);
	display->setNextTransitionDirection(1);
	beginScreen(navigatedBackwardFrom);
}

void SoundEditor::pushNavigationRecord(int32_t parentDepth, MenuItem* newItem) {
	// Some menus can be entered from each other in a loop (e.g. the patch cable range menus), so the depth has no
	// natural limit. When the record is full, forget the oldest level above the root so BACK still ends at the root.
	if (parentDepth >= kNavigationRecordSize - 1) {
		parentDepth = kNavigationRecordSize - 2;
		memmove(&menuItemNavigationRecord[1], &menuItemNavigationRecord[2],
		        (kNavigationRecordSize - 2) * sizeof(menuItemNavigationRecord[0]));
	}
	navigationDepth = parentDepth + 1;
	menuItemNavigationRecord[navigationDepth] = newItem;
}

ActionResult SoundEditor::buttonAction(deluge::hid::Button b, bool on, bool inCardRoutine) {
	using namespace deluge::hid::button;

	Clip* clip = nullptr;
	bool isUIInstrumentClipView = false;

	if (rootUIIsClipMinderScreen()) {
		clip = getCurrentClip();
		if (clip) {
			isUIInstrumentClipView = clip->type == ClipType::INSTRUMENT;
		}
	}

	// Potentially render shortcut overlay / refresh root UI pads
	if (b == SHIFT) {
		uiNeedsRendering(this, 0xFFFFFFFF, 0xFFFFFFFF);
	}

	// Encoder button
	if (b == SELECT_ENC) {
		if (currentUIMode == UI_MODE_NONE || currentUIMode == UI_MODE_AUDITIONING
		    || currentUIMode == UI_MODE_NOTES_PRESSED || currentUIMode == UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR
		    || currentUIMode == UI_MODE_STUTTERING) {
			if (!on && !Buttons::selectButtonPressUsedUp) {
				if (inCardRoutine) {
					return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
				}

				MenuItem* currentMenuItem = getCurrentMenuItem();
				MenuItem* newItem = currentMenuItem->selectButtonPress();
				if (newItem) {
					if (newItem != NO_NAVIGATION) {
						if (newItem->shouldEnterSubmenu()) {
							MenuItem* navigatedBackwardFrom = nullptr;
							MenuPermission result = newItem->checkPermissionToBeginSession(
							    currentModControllable, currentSourceIndex, &currentMultiRange);

							if (result != MenuPermission::NO) {
								if (result == MenuPermission::MUST_SELECT_RANGE) {
									// The note-range picker operates on currentSource. Reached through
									// menu navigation alone (the shortcut-pad path pins the source in
									// setup() instead), currentSource may still point at
									// the other oscillator - pin it to the item's own source first.
									int32_t rangeSourceIndex = newItem->getSourceIndexForRangeSelection();
									if (rangeSourceIndex >= 0 && currentSound != nullptr) {
										setCurrentSource(rangeSourceIndex);
									}
									currentMultiRange = nullptr;
									menu_item::multiRangeMenu.menuItemHeadingTo = newItem;
									newItem = &menu_item::multiRangeMenu;
								}
								else {
									// Coming back from the note-range picker, a value item wants to land on its
									// horizontal menu page with itself highlighted, ready for the encoder. A
									// submenu wants opening instead - redirecting it to the parent page means it
									// never opens at all, and pushes that page onto the stack a second time, so
									// Back then goes from the page to the same page.
									HorizontalMenu* parent =
									    newItem->isSubmenu() ? nullptr : maybeGetParentMenu(newItem);
									if (parent != nullptr && parent != currentMenuItem && parent->focusChild(newItem)) {
										navigatedBackwardFrom = newItem;
										newItem = parent;
									}
								}

								enterSubmenu(newItem, navigatedBackwardFrom);
							}
						}
						else {
							newItem->selectButtonPress();
							return ActionResult::DEALT_WITH;
						}
					}
				}
				else {
					goUpOneLevel();
				}

				handlePotentialParamMenuChange(b, inCardRoutine, currentMenuItem, getCurrentMenuItem(), false);

				if (currentUIMode == UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR
				    && getCurrentMenuItem()->usesAffectEntire() && editingKit()) {
					indicator_leds::blinkLed(IndicatorLED::AFFECT_ENTIRE, 255, 1);
				}
				else {
					view.setModLedStates();
				}
			}
		}
		else if (currentUIMode == UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR) {
			// Special case for Toggle items
			// If select pressed while holding affect-entire, we have to forward the action to the item
			if (on) {
				MenuItem* currentMenuItem = getCurrentMenuItem();
				MenuItem* newItem = currentMenuItem->selectButtonPress();
				if (newItem && newItem != NO_NAVIGATION && !newItem->shouldEnterSubmenu()) {
					newItem->selectButtonPress();
					return ActionResult::DEALT_WITH;
				}
			}
		}
	}

	// Back button
	else if (b == BACK) {
		if (currentUIMode == UI_MODE_NONE || currentUIMode == UI_MODE_AUDITIONING
		    || currentUIMode == UI_MODE_NOTES_PRESSED || currentUIMode == UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR
		    || currentUIMode == UI_MODE_STUTTERING) {
			if (on) {
				if (inCardRoutine) {
					return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
				}

				MenuItem* currentMenuItem = getCurrentMenuItem();

				// Special case if we're editing a range
				if (currentMenuItem == &menu_item::multiRangeMenu && menu_item::multiRangeMenu.cancelEditingIfItsOn()) {
				}
				else {
					goUpOneLevel();
				}

				handlePotentialParamMenuChange(b, inCardRoutine, currentMenuItem, getCurrentMenuItem(), false);

				if (currentUIMode == UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR
				    && getCurrentMenuItem()->usesAffectEntire() && editingKit()) {
					indicator_leds::blinkLed(IndicatorLED::AFFECT_ENTIRE, 255, 1);
				}
				else {
					view.setModLedStates();
				}
			}
		}
	}

	// Save button
	else if (b == SAVE) {
		if (on && (currentUIMode == UI_MODE_NONE) && !inSettingsMenu() && isUIInstrumentClipView) {
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}
			if (Buttons::isShiftButtonPressed()) {
				getCurrentMenuItem()->deletePress();
			}
			else {
				openUI(&saveInstrumentPresetUI);
			}
		}
	}

	// Note-editor Learn arms pad copying; it is not parameter MIDI learn.
	else if (b == LEARN && inNoteEditor()) {
		return instrumentClipView.handleNoteEditorButtonAction(b, on, inCardRoutine);
	}

	// MIDI learn button
	else if (b == LEARN) {
		if (inCardRoutine) {
			return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
		}
		if (on) {
			if (!currentUIMode) {
				if (!getCurrentMenuItem()->allowsLearnMode()) {
					display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_CANT_LEARN));
				}
				else {
					if (Buttons::isShiftButtonPressed()) {
						getCurrentMenuItem()->unlearnAction();
					}
					else {
						indicator_leds::blinkLed(IndicatorLED::LEARN, 255, 1);
						currentUIMode = UI_MODE_MIDI_LEARN;
					}
				}
			}
		}
		else {
			if (getCurrentMenuItem()->shouldBlinkLearnLed()) {
				indicator_leds::blinkLed(IndicatorLED::LEARN);
			}
			else {
				indicator_leds::setLedState(IndicatorLED::LEARN, false);
			}

			if (currentUIMode == UI_MODE_MIDI_LEARN) {
				currentUIMode = UI_MODE_NONE;
			}
		}
	}

	// Affect-entire button
	else if (b == AFFECT_ENTIRE && isUIInstrumentClipView && !inNoteEditor() && !inNoteRowEditor()) {
		if (editingKitRow() && getCurrentMenuItem()->usesAffectEntire()) {
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}
			if (on) {
				if (currentUIMode == UI_MODE_NONE) {
					indicator_leds::blinkLed(IndicatorLED::AFFECT_ENTIRE, 255, 1);
					currentUIMode = UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR;
				}
			}
			else {
				if (currentUIMode == UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR) {
					view.setModLedStates();
					currentUIMode = UI_MODE_NONE;
				}
			}
		}
		else {
			return instrumentClipView.InstrumentClipMinder::buttonAction(b, on, inCardRoutine);
		}
	}

	// Keyboard button
	else if (b == KEYBOARD) {
		if (on && currentUIMode == UI_MODE_NONE && isUIInstrumentClipView) {
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}

			if (getRootUI() == &keyboardScreen) {
				if (clip->onAutomationClipView) {
					swapOutRootUILowLevel(&automationView);
					automationView.openedInBackground();
				}

				else {
					swapOutRootUILowLevel(&instrumentClipView);
					instrumentClipView.openedInBackground();
				}
			}
			else if (getRootUI() == &instrumentClipView) {
				swapOutRootUILowLevel(&keyboardScreen);
				keyboardScreen.openedInBackground();
			}
			else if (getRootUI() == &automationView) {
				if (automationView.onMenuView) {
					clip->onAutomationClipView = false;
					automationView.onMenuView = false;
					indicator_leds::setLedState(IndicatorLED::CLIP_VIEW, true);
				}
				automationView.resetInterpolationShortcutBlinking();
				automationView.resetPadSelectionShortcutBlinking();
				instrumentClipView.resetSelectedNoteRowBlinking();
				swapOutRootUILowLevel(&keyboardScreen);
				keyboardScreen.openedInBackground();
			}

			PadLEDs::reassessGreyout();

			indicator_leds::setLedState(IndicatorLED::KEYBOARD, getRootUI() == &keyboardScreen);
		}
	}

	// exit menu to arranger view or session view
	else if (b == SESSION_VIEW) {
		// the note row editor keeps the selected row auditioning while open; exitCompletely() ends that audition
		bool onlyRowEditorAuditioning = inNoteRowEditor() && isUIModeActiveExclusively(UI_MODE_AUDITIONING);
		if (on && (currentUIMode == UI_MODE_NONE || onlyRowEditorAuditioning)) {
			// exitCompletely() may need to write settings to the card, so it can't run inside the card routine - it
			// returns this instead. Changing the root UI regardless would tear down the UI stack under the code that's
			// waiting for the card.
			if (inCardRoutine || exitCompletely() == ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}
			if (currentSong->lastClipInstanceEnteredStartPos != -1) {
				changeRootUI(&arrangerView);
			}
			else {
				changeRootUI(&sessionView);
			}
		}
	}

	else if (inNoteEditor()) {
		return instrumentClipView.handleNoteEditorButtonAction(b, on, inCardRoutine);
	}

	else if (inNoteRowEditor()) {
		return instrumentClipView.handleNoteRowEditorButtonAction(b, on, inCardRoutine);
	}

	// allow toggling fill mode while in the sound editor menu
	else if (b == deluge::hid::button::SYNC_SCALING
	         && runtimeFeatureSettings.get(RuntimeFeatureSettingType::SyncScalingAction)
	                == RuntimeFeatureStateSyncScalingAction::Fill) {
		currentSong->changeFillMode(on);
		return ActionResult::DEALT_WITH;
	}

	else {
		MenuItem* currentMenuItem = getCurrentMenuItem();
		HorizontalMenu* asHorizontal = nullptr;
		MenuItem* selectedItem = nullptr;

		// get currently selected horizontal menu item
		if (currentMenuItem->isSubmenu()
		    && static_cast<Submenu*>(currentMenuItem)->renderingStyle() == Submenu::HORIZONTAL) {
			asHorizontal = static_cast<HorizontalMenu*>(currentMenuItem);
			selectedItem = asHorizontal->getCurrentItem();
		}

		ActionResult result = currentMenuItem->buttonAction(b, on, inCardRoutine);

		// were we in a horizontal menu previously? if so, let's check if menu selection changed
		if (asHorizontal != nullptr) {
			// re-get currentMenuItem just in case it changed again (e.g. in case of switching horizontal menu's)
			currentMenuItem = getCurrentMenuItem();
			asHorizontal = nullptr;

			// make sure that the current menu is still horizontal
			if (currentMenuItem->isSubmenu()
			    && static_cast<Submenu*>(currentMenuItem)->renderingStyle() == Submenu::HORIZONTAL) {
				asHorizontal = static_cast<HorizontalMenu*>(currentMenuItem);
			}

			// potentially swap out automation view UI / handle parameter change in horizontal menu
			if (on && asHorizontal != nullptr) {
				handlePotentialParamMenuChange(SELECT_ENC, inCardRoutine, selectedItem, asHorizontal->getCurrentItem(),
				                               true);
			}
		}

		return result;
	}

	return ActionResult::DEALT_WITH;
}

/// check if menu we're in has changed
/// (may not have changed if we were holding shift to delete automation)
/// potentially enter and refresh automation view if entering a new param menu
/// potentially exit automation view / switch to automation overview if exiting param menu
void SoundEditor::handlePotentialParamMenuChange(deluge::hid::Button b, bool inCardRoutine, MenuItem* previousItem,
                                                 MenuItem* currentItem, bool isHorizontalMenu) {
	using namespace deluge::hid::button;
	// currentItem is null once the sound editor has closed entirely (see exitCompletely()).
	if (currentItem == nullptr) {
		return;
	}
	if (previousItem != currentItem) {
		bool previousMenuIsParam = (isHorizontalMenu == false || previousItem->isSubmenu() == false)
		                           && (previousItem->getParamKind() != deluge::modulation::params::Kind::NONE);
		bool currentMenuIsParam = (isHorizontalMenu == false || currentItem->isSubmenu() == false)
		                          && (currentItem->getParamKind() != deluge::modulation::params::Kind::NONE);

		// if we're entering a non-param menu from a param menu
		// potentially swap out automation view as background root UI
		// or go back to automation overview in background root UI
		if (previousMenuIsParam == true && currentMenuIsParam == false) {
			if (getRootUI() == &automationView) {
				// if on menu view, swap out root UI to previous UI
				if (automationView.onMenuView) {
					previousItem->buttonAction(b, true, inCardRoutine);
				}
				// if not on menu view, go back to overview
				else {
					automationView.initParameterSelection();
					uiNeedsRendering(&automationView);
					PadLEDs::reassessGreyout();
				}
			}
		}
		// if we're entering a param menu
		else if (currentMenuIsParam == true) {
			// enter automation view and update parameter selection
			currentItem->buttonAction(b, true, inCardRoutine);
		}
	}
}

void SoundEditor::goUpOneLevel() {
	// end current menu item session before beginning new menu item session
	endScreen();

	do {
		if (navigationDepth == 0) {
			exitCompletely();
			return;
		}
		navigationDepth--;
	} while (getCurrentMenuItem()->checkPermissionToBeginSession(currentModControllable, currentSourceIndex,
	                                                             &currentMultiRange)
	         == MenuPermission::NO);
	display->setNextTransitionDirection(-1);

	MenuItem* oldItem = menuItemNavigationRecord[navigationDepth + 1];
	if (oldItem == &menu_item::multiRangeMenu) {
		oldItem = menu_item::multiRangeMenu.menuItemHeadingTo;
	}

	beginScreen(oldItem);
}

ActionResult SoundEditor::exitCompletely() {

	if (inSettingsMenu()) {
		// First, save settings
		if (sdRoutineLock) {
			return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
		}
		else {
			uiTimerManager.unsetTimer(TimerName::BACK_MENU_EXIT);
		}
		display->displayLoadingAnimationText("Saving settings");

		FlashStorage::writeSettings();
		MIDIDeviceManager::writeDevicesToFile();
		runtimeFeatureSettings.writeSettingsToFile();
		midiFollow.writeDefaultsToFile();
		deluge::mic_velocity::writeSettingsIfChanged();
		display->removeWorkingAnimation();
	}
	else if (inNoteEditor()) {
		// A lock value being edited is written when its item ends, which needs the notes still targeted
		if (getCurrentMenuItem() == &noteParamLockValueMenu) {
			noteParamLockValueMenu.commit();
		}
		deluge::gui::noteClipboard.exitEditor();
		instrumentClipView.exitNoteEditor();
		// refresh grid to potentially unhighlight edited notes
		uiNeedsRendering(this, 0xFFFFFFFF, 0);
	}
	else if (inNoteRowEditor()) {
		instrumentClipView.exitNoteRowEditor();
	}

	// end current menu item session before exiting
	endScreen();

	// Any variant-slot audition override belongs to the menu session that just ended.
	MultisampleRange::clearAuditionSlot();

	navigationDepth = 0;
	shouldGoUpOneLevelOnBegin = false;
	menuItemNavigationRecord[navigationDepth] = nullptr;
	display->setNextTransitionDirection(-1);
	close();
	possibleChangeToCurrentRangeDisplay();

	// a bit ad-hoc but the current memory allocator
	// is not happy with these strings being around
	patchCablesMenu.options.clear();

	setupKitGlobalFXMenu = false;
	currentSound = nullptr;

	currentUIMode = UI_MODE_NONE;
	return ActionResult::ACTIONED_AND_CAUSED_CHANGE;
}

bool SoundEditor::findPatchedParam(int32_t paramLookingFor, int32_t* xout, int32_t* yout, bool* isSecondLayerParamOut) {
	bool found = false;
	for (int32_t x = 0; x < kDisplayWidth; x++) {
		for (int32_t y = 0; y < kDisplayHeight; y++) {
			if (deluge::modulation::params::patchedParamShortcuts[x][y] == paramLookingFor) {
				*isSecondLayerParamOut = false;
				*xout = x;
				*yout = y;

				return true;
			}
			if (deluge::modulation::params::patchedParamShortcutsSecondLayer[x][y] == paramLookingFor) {
				*isSecondLayerParamOut = true;
				*xout = x;
				*yout = y;

				return true;
			}
		}
	}
	return found;
}

void SoundEditor::updateSourceBlinks(MenuItem* currentItem) {
	for (int32_t x = 0; x < 2; x++) {
		for (int32_t y = 0; y < kDisplayHeight; y++) {
			auto& frequency = sourceShortcutBlinkFrequencies[x][y];
			auto& colour = sourceShortcutBlinkColours[x][y];
			frequency = 255;                                // don't blink is the default
			colour = 0;                                     // white shortcut flash is the default
			source_shortcut_blink_alternates[x][y] = false; // not alternating by default

			const auto source = modSourceShortcuts[x][y];
			if (source < kLastPatchSource) {
				frequency = currentItem->shouldBlinkPatchingSourceShortcut(source, &colour);
			}

			// Menu navigation can select either layer without pressing a shortcut. Check both,
			// giving the actively edited source (frequency 0) priority over related sources.
			const auto second_layer_source = modSourceShortcutsSecondLayer[x][y];
			if (second_layer_source < kLastPatchSource) {
				uint8_t second_layer_colour = 0;
				const auto second_layer_frequency =
				    currentItem->shouldBlinkPatchingSourceShortcut(second_layer_source, &second_layer_colour);
				source_shortcut_blink_alternates[x][y] =
				    second_layer_frequency != 255 && second_layer_frequency == frequency;
				if (second_layer_frequency < frequency) {
					frequency = second_layer_frequency;
					colour = 0b00000011; // blink yellow on the second layer
				}
			}
		}
	}
}

void SoundEditor::setupShortcutsBlinkFromTable(MenuItem const* const currentItem,
                                               MenuItem const* const items[kDisplayWidth][kDisplayHeight]) {
	for (auto x = 0; x < kDisplayWidth; ++x) {
		for (auto y = 0; y < kDisplayHeight; ++y) {
			if (items[x][y] == currentItem) {
				setupShortcutBlink(x, y, 0);
				return;
			}
		}
	}
}

void SoundEditor::updatePadLightsFor(MenuItem* currentItem) {
	if (inNoteRowEditor() || inNoteEditor()) {
		return;
	}

	resetSourceBlinks();
	uiTimerManager.unsetTimer(TimerName::SHORTCUT_BLINK);

	// The shortcut overlay depends on the selected item, so refresh it for selection changes that don't come from
	// a pad press (e.g. SYNTH / KIT / MIDI / CV buttons in horizontal menus)
	if (should_render_shortcut_overlay() || haveRenderedPads) {
		uiNeedsRendering(this, 0xFFFFFFFF, 0);
	}

	if (!inSettingsMenu()
	    && !util::one_of<MenuItem*>(currentItem,
	                                {&sample0StartMenu, &sample1StartMenu, &sample0EndMenu, &sample1EndMenu,
	                                 &audioClipSampleMarkerEditorMenuStart, &audioClipSampleMarkerEditorMenuEnd,
	                                 &nameEditMenu, &editNameMenu, &drumNameEditMenu})) {

		memset(sourceShortcutBlinkFrequencies, 255, sizeof(sourceShortcutBlinkFrequencies));
		memset(sourceShortcutBlinkColours, 0, sizeof(sourceShortcutBlinkColours));
		paramShortcutBlinkFrequency = 3;

		// Find param shortcut
		currentParamShortcutX = kNoSelection;

		// Global song parameters (this check seems very sketchy...)
		if (!rootUIIsClipMinderScreen()) {
			setupShortcutsBlinkFromTable(currentItem, paramShortcutsForSongView);
		}
		// For Kit Instrument Clip with Affect Entire Enabled
		else if ((getCurrentOutputType() == OutputType::KIT) && (getCurrentInstrumentClip()->affectEntire)
		         && setupKitGlobalFXMenu) {
			setupShortcutsBlinkFromTable(currentItem, paramShortcutsForKitGlobalFX);
		}
		// For AudioClips...
		else if (getCurrentClip()->type == ClipType::AUDIO) {
			setupShortcutsBlinkFromTable(currentItem, paramShortcutsForAudioClips);
		}
		// Or for Gate drums
		else if (editingGateDrumRow()) {
			for (int32_t y = 0; y < kDisplayHeight; y++) {
				if (gateDrumParamShortcuts[y] == currentItem) {
					setupShortcutBlink(11, y, 0);
					break;
				}
			}
		}
		// Or for MIDI or CV clips, or MIDI drums
		else if (editingCVOrMIDIClip() || editingMidiDrumRow()) {
			for (int32_t y = 0; y < kDisplayHeight; y++) {
				const MenuItem* shortcutItem = (editingMidiDrumRow() && midiOrCVParamShortcuts[y] == &editNameMenu)
				                                   ? &drumNameEditMenu
				                                   : midiOrCVParamShortcuts[y];
				if (shortcutItem == currentItem) {
					setupShortcutBlink(11, y, 0);
					break;
				}
			}
		}
		// Or the "normal" case, for Sounds
		else {

			if (currentItem == &menu_item::multiRangeMenu) {
				currentItem = menu_item::multiRangeMenu.menuItemHeadingTo;
			}

			if (getCurrentOutputType() == OutputType::KIT && currentItem == &drumNameEditMenu) {
				setupShortcutBlink(11, 5, 0);
				goto stopThat;
			}

			// First, see if there's a shortcut for the actual MenuItem we're currently on
			for (int32_t x = 0; x < kDisplayWidth; x++) {
				for (int32_t y = 0; y < kDisplayHeight; y++) {
					if (paramShortcutsForSoundsSecondLayer[x][y] == currentItem) {
						setupShortcutBlink(x, y, 0, 0b00000011 /* yellow */);
						goto stopThat;
					}

					if (paramShortcutsForSounds[x][y] == currentItem) {
						if (x == 10 && y < 6 && editingReverbSidechain()) {
							goto stopThat;
						}

						if (currentParamShortcutX != kNoSelection && (x & 1) && currentSourceIndex == 0) {
							goto stopThat;
						}
						setupShortcutBlink(x, y, 0);
					}
				}
			}

			// Failing that, if we're doing some patching, see if there's a shortcut for that *param*
			if (currentParamShortcutX == kNoSelection) {

				int32_t paramLookingFor = currentItem->getIndexOfPatchedParamToBlink();
				if (paramLookingFor != 255) {
					int32_t x, y;
					bool isSecondLayerParam;
					if (findPatchedParam(paramLookingFor, &x, &y, &isSecondLayerParam)) {
						setupShortcutBlink(x, y, 3, isSecondLayerParam ? 0b00000011 /*yellow*/ : 0L);
					}
				}
			}

stopThat:

			if (currentParamShortcutX != kNoSelection) {
				updateSourceBlinks(currentItem);
			}
		}

		// If we found something...
		if (currentParamShortcutX != kNoSelection) {
			blinkShortcut();
		}
	}

	if (currentItem->shouldBlinkLearnLed()) {
		indicator_leds::blinkLed(IndicatorLED::LEARN);
	}
	else {
		indicator_leds::setLedState(IndicatorLED::LEARN, false);
	}
}

bool SoundEditor::beginScreen(MenuItem* oldMenuItem) {
	forgetShortcutPadName(); // It named the screen we're leaving

	MenuItem* currentItem = getCurrentMenuItem();
	currentItem->beginSession(oldMenuItem);

	// If that didn't succeed (file browser)
	// XXX: Why do we need to check for renameDrumUI, but not other rename UIs? either way, this should probably
	// be a virtual function getCurrentUI()->noSoundEditor() or something.
	if (getCurrentUI() != &soundEditor && getCurrentUI() != &sampleBrowser && getCurrentUI() != &audioRecorder
	    && getCurrentUI() != &sampleMarkerEditor && getCurrentUI() != &renameDrumUI) {
		return false;
	}

	if (display->haveOLED()) {
		renderUIsForOled();
	}

	currentItem->updatePadLights();

	possibleChangeToCurrentRangeDisplay();

	return getCurrentUI() == &soundEditor;
}

/// end current menu item session before beginning new menu item session or exiting the sound editor
void SoundEditor::endScreen() {
	MenuItem* currentMenuItem = getCurrentMenuItem();
	if (currentMenuItem != nullptr) {
		currentMenuItem->endSession();
	}
}

void SoundEditor::possibleChangeToCurrentRangeDisplay() {
	RootUI* rootUI = getRootUI();

	if (rootUI == &keyboardScreen) {
		uiNeedsRendering(&keyboardScreen, 0xFFFFFFFF, 0);
	}
	else if (rootUI->getUIContextType() == UIType::INSTRUMENT_CLIP) {
		uiNeedsRendering(rootUI, 0, 0xFFFFFFFF);
	}
}

void SoundEditor::setupShortcutBlink(int32_t x, int32_t y, int32_t frequency, int32_t colour) {
	currentParamShortcutX = x;
	currentParamShortcutY = y;
	currentParamColour = colour;

	shortcutBlinkCounter = 0;
	paramShortcutBlinkFrequency = frequency;
}

void SoundEditor::setupExclusiveShortcutBlink(int32_t x, int32_t y) {
	resetSourceBlinks();
	setupShortcutBlink(x, y, 1);
	blinkShortcut();
}

void SoundEditor::blinkShortcut() {
	// We have to blink params and shortcuts at slightly different times, because blinking two pads on the same row
	// at same time doesn't work

	uint32_t counterForNow = shortcutBlinkCounter >> 1;

	if (shortcutBlinkCounter & 1) {
		// Blink param
		if ((counterForNow & paramShortcutBlinkFrequency) == 0) {
			PadLEDs::flashMainPad(currentParamShortcutX, currentParamShortcutY, currentParamColour);
		}
		uiTimerManager.setTimer(TimerName::SHORTCUT_BLINK, 180);
	}

	else {
		// Blink source
		for (int32_t x = 0; x < 2; x++) {
			for (int32_t y = 0; y < kDisplayHeight; y++) {
				if (sourceShortcutBlinkFrequencies[x][y] != 255
				    && (counterForNow & sourceShortcutBlinkFrequencies[x][y]) == 0) {
					auto colour = sourceShortcutBlinkColours[x][y];
					// The frequency is a mask of low counter bits. The next bit alternates
					// on successive flashes, including when the source blinks slowly.
					if (source_shortcut_blink_alternates[x][y]
					    && (counterForNow & (sourceShortcutBlinkFrequencies[x][y] + 1)) != 0) {
						colour = 0b00000011; // second layer
					}
					PadLEDs::flashMainPad(x + 14, y, colour);
				}
			}
		}
		uiTimerManager.setTimer(TimerName::SHORTCUT_BLINK, 20);
	}

	shortcutBlinkCounter++;
}

bool SoundEditor::editingReverbSidechain() {
	return (getCurrentUI() == &soundEditor && currentSidechain == &AudioEngine::reverbSidechain);
}

ActionResult SoundEditor::horizontalEncoderAction(int32_t offset) {
	if (inNoteEditor()) {
		return instrumentClipView.handleNoteEditorHorizontalEncoderAction(offset);
	}
	else if (inNoteRowEditor()) {
		return instrumentClipView.handleNoteRowEditorHorizontalEncoderAction(offset);
	}
	else if (currentUIMode == UI_MODE_AUDITIONING && getRootUI() == &keyboardScreen) {
		return getRootUI()->horizontalEncoderAction(offset);
	}
	else {
		getCurrentMenuItem()->horizontalEncoderAction(offset);
		return ActionResult::DEALT_WITH;
	}
}

void SoundEditor::scrollFinished() {
	exitUIMode(UI_MODE_HORIZONTAL_SCROLL);
	// Needed because sometimes we initiate a scroll before reverting an Action, so we need to
	// properly render again afterwards
	uiNeedsRendering(getRootUI(), 0xFFFFFFFF, 0);
}

const uint32_t selectEncoderUIModes[] = {UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR, UI_MODE_NOTES_PRESSED,
                                         UI_MODE_AUDITIONING, UI_MODE_STUTTERING, 0};

void SoundEditor::selectEncoderAction(int8_t offset) {
	int8_t scaledOffset = offset;
	// 5x acceleration of select encoder when holding the shift button
	if (Buttons::isButtonPressed(deluge::hid::button::SHIFT)) {
		scaledOffset *= 5;
	}

	MenuItem* item = getCurrentMenuItem();
	RootUI* rootUI = getRootUI();

	// Forward to automation view if holding a note
	// This is to allow for fine tuning a specific steps automation
	if (rootUI == &automationView && isUIModeActive(UI_MODE_NOTES_PRESSED) && isEditingAutomationViewParam()
	    && !automationView.multiPadPressSelected) {
		automationView.modEncoderAction(0, scaledOffset);
	}
	else {
		if (!isUIModeWithinRange(selectEncoderUIModes)) {
			return;
		}

		bool hadNoteTails;
		SynthMode oldMode;
		OscType oldOscTypes[kNumSources];

		if (currentSound) {
			char modelStackMemory[MODEL_STACK_MAX_SIZE];
			ModelStackWithSoundFlags* modelStack = getCurrentModelStack(modelStackMemory)->addSoundFlags();

			hadNoteTails = currentSound->allowNoteTails(modelStack);
			oldMode = currentSound->getSynthMode();
			for (int i = 0; i < kNumSources; i++) {
				oldOscTypes[i] = currentSound->sources[i].oscType;
			}
		}

		// Turning the encoder edits the value, so show that even if the pad is still held
		hideShortcutPadName();

		item->selectEncoderAction(item->isSubmenu() ? offset : scaledOffset);
		if (inNoteEditor()) {
			deluge::gui::noteClipboard.syncPasteItem(); // Show or hide the paste preview for the newly highlighted item
		}

		if (currentSound) {
			if (getCurrentMenuItem()->selectEncoderActionEditsInstrument()) {
				markInstrumentAsEdited(); // TODO: make reverb and reverb-sidechain stuff exempt from this
			}

			// If envelope param preset values were changed, there's a chance that there could have been a
			// change to whether notes have tails
			char modelStackMemory[MODEL_STACK_MAX_SIZE];
			ModelStackWithSoundFlags* modelStack = getCurrentModelStack(modelStackMemory)->addSoundFlags();

			bool needsRendering = hadNoteTails != currentSound->allowNoteTails(modelStack);

			if (needsRendering) {
				uiNeedsRendering(&instrumentClipView, 0xFFFFFFFF, 0);
			}
			needsRendering |= currentSound->getSynthMode() != oldMode;
			for (int i = 0; i < kNumSources; i++) {
				needsRendering |= (oldOscTypes[i] != currentSound->sources[i].oscType);
			}
			if (needsRendering) {
				uiNeedsRendering(this, 0xFFFFFFFF, 0);
			}

			if (currentUIMode == UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR
			    && getCurrentMenuItem()->usesAffectEntire() && editingKit()) {
				indicator_leds::blinkLed(IndicatorLED::AFFECT_ENTIRE, 255, 1);
			}
			else {
				view.setModLedStates();
			}
		}
	}
}

// TIMER_UI_SPECIFIC is only set by a menu item
ActionResult SoundEditor::timerCallback() {
	return getCurrentMenuItem()->timerCallback();
}

void SoundEditor::markInstrumentAsEdited() {
	if (!inSettingsMenu()) {
		Instrument* inst = getCurrentInstrument();
		if (inst) {
			getCurrentInstrument()->beenEdited();
		}
	}
}

std::tuple<MenuItem*, bool> SoundEditor::get_basic_shortcut_action(int32_t x, int32_t y, bool doKitAffectEntire) {
	MenuItem* item = nullptr;
	bool do_sound_checks = false;
	if (!rootUIIsClipMinderScreen()) {
		if (x <= (kDisplayWidth - 2)) {
			item = paramShortcutsForSongView[x][y];
		}
	}

	// For Kit Instrument Clip with Affect Entire Enabled
	else if (doKitAffectEntire) {
		// only handle the shortcut for velocity in the mod sources column
		if ((x <= (kDisplayWidth - 2)) || (x == 15 && y == 1)) {
			item = paramShortcutsForKitGlobalFX[x][y];
		}
	}

	// AudioClips - there are just a few shortcuts
	else if (getCurrentClip()->type == ClipType::AUDIO) {
		if (x <= 14) {
			item = paramShortcutsForAudioClips[x][y];
		}
	}
	else if (editingCVOrMIDIClip() || editingNonAudioDrumRow()) {
		if (x == 11) {
			item = editingGateDrumRow() ? gateDrumParamShortcuts[y] : midiOrCVParamShortcuts[y];
			if (editingNonAudioDrumRow() && item == &editNameMenu) {
				item = &drumNameEditMenu;
			}
		}
		else if (x == 15) {
			// Randomizer shortcuts for MIDI / CV clips
			item = [&] {
				switch (y) {
				case 1:
					return static_cast<MenuItem*>(&spreadVelocityMenuMIDIOrCV);
				case 2:
					return static_cast<MenuItem*>(&randomizerLockMenu);
				case 3:
					return static_cast<MenuItem*>(&randomizerNoteProbabilityMenuMIDIOrCV);
				default:
					return static_cast<MenuItem*>(nullptr);
				}
			}();
		}
		else if (x == 4 && y == 7) {
			item = &sequenceDirectionMenu;
		}
		else {
			item = nullptr;
		}
	}
	else if (not editingNothing()) {
		item = paramShortcutsForSounds[x][y];
		do_sound_checks = true;
	}
	return {item, do_sound_checks};
}

static const uint32_t shortcutPadUIModes[] = {UI_MODE_AUDITIONING, UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR, 0};

void SoundEditor::shortcutPadHeld(int32_t x, int32_t y) {
	if (!display->have7SEG() || !runtimeFeatureSettings.isOn(RuntimeFeatureSettingType::ShortcutPadNames)
	    || getCurrentUI() != this) {
		return;
	}
	namedShortcutX = x;
	namedShortcutY = y;
	// kShortPressTime seems like the right length to make sure it's intentional to peak the name,
	// at the holdtime I triggered it by accident a lot
	uiTimerManager.setTimerSamples(TimerName::SHORTCUT_PAD_NAME, kShortPressTime);
}

void SoundEditor::showShortcutPadName() {
	// The pad may have been released, or another screen opened, since the timer was set
	if (namedShortcutX == kNoSelection || getCurrentUI() != this) {
		return;
	}

	// With multiple ranges, the pad opens the range selection first, so name the parameter that leads to
	const MenuItem* item = getCurrentMenuItem();
	if (item == &menu_item::multiRangeMenu) {
		item = menu_item::multiRangeMenu.menuItemHeadingTo;
	}

	// Numbered titles keep the text from their first read so make that the 7SEG text in case this is the first one
	// super hacky to avoid getting stuck with an oled name on 7seg. Alternative would be
	// rebuilding the title but that introduces lifetime issues for a minor feature so w.e. this works
	item->getTitle();

	// The 7SEG's own names are cut down to four letters, so get the title in English, as the OLED shows it
	const l10n::Language* language = l10n::chosenLanguage;
	l10n::chosenLanguage = &l10n::built_in::english;
	const std::string name{item->getTitle()};
	l10n::chosenLanguage = language;

	display->setScrollingText(name.c_str(), 0, 400);
	shortcutPadNameShowing = true;
}

void SoundEditor::hideShortcutPadName() {
	const bool wasShowing = shortcutPadNameShowing;
	forgetShortcutPadName();
	if (wasShowing && getCurrentUI() == this) {
		getCurrentMenuItem()->readValueAgain();
	}
}

void SoundEditor::forgetShortcutPadName() {
	namedShortcutX = kNoSelection;
	namedShortcutY = kNoSelection;
	shortcutPadNameShowing = false;
}

void SoundEditor::displayAutomation() {
	if (!shortcutPadNameShowing) {
		getCurrentMenuItem()->readValueAgain();
	}
}

ActionResult SoundEditor::potentialShortcutPadAction(int32_t x, int32_t y, bool on) {
	if (!on && x == namedShortcutX && y == namedShortcutY) {
		hideShortcutPadName();
	}

	// Underlying views can forward pads here while the sound editor is open. Apply
	// this restriction here too, so keyboard/performance shortcuts cannot bypass it.
	// Settings has no clip parameter context for sound parameter shortcuts.
	if (isUIOpen(this) && (inSettingsMenu() || inNoteEditor() || inNoteRowEditor())) {
		return ActionResult::NOT_DEALT_WITH;
	}

	// a bunch of other views call this, in which case we actually want to know if we *would* edit kit affect entire
	// if we were to open a menu. There's a weird edge case in kits otherwise where trying to open a kit param that
	// doesn't exist in the current selected drum row (like if a filter is off or different modfx) otherwise
	const bool kitAffectEntire = wouldEditKitAffectEntire();
	bool ignoreAction = false;
	bool modulationItemFound = false;
	if (!Buttons::isShiftButtonPressed()) {
		// ignore if you're not auditioning and in instrument clip view
		ignoreAction = !(isUIModeActive(UI_MODE_AUDITIONING) && getRootUI() == &instrumentClipView);
	}
	else {
		// allow automation view to handle interpolation and pad selection shortcut
		if ((getRootUI() == &automationView) && (x == 0) && ((y == 6) || (y == 7))) {
			ignoreAction = true;
		}
	}

	if (!on && getCurrentUI() == this && ((x == 14 && y >= 5) || x == 15)) {
		// Releasing a held source changes the remaining shortcuts back to direct patching.
		uiNeedsRendering(this, 0xFFFFFFFF, 0);
	}

	// ignore if:
	// A) velocity is off (you let go of pad)
	// B) you're pressing a pad in sidebar (not a shortcut)
	// C) ignore criteria above are met
	if (!on || x >= kDisplayWidth || ignoreAction) {
		return ActionResult::NOT_DEALT_WITH;
	}

	if (on && isUIModeWithinRange(shortcutPadUIModes)) {

		if (sdRoutineLock) {
			return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
		}
		uiNeedsRendering(this, 0xFFFFFFFF, 0);
		const MenuItem* item = nullptr;
		// A sound shortcut's second layer, to open instead if its first layer doesn't apply to this sound
		MenuItem* secondLayerFallback = nullptr;

		D_PRINTLN("getting potential actions, kit? %b", kitAffectEntire);
		// session views (arranger, song, performance)
		auto [potential_item, do_sound_checks] = get_basic_shortcut_action(x, y, kitAffectEntire);
		item = potential_item;
		if (do_sound_checks) {
			D_PRINTLN("doing sound checks");
			if (isDxShortcutLayoutActive()) {
				if (dxParam.potentialShortcutPadAction(x, y, on)) {
					return ActionResult::DEALT_WITH;
				}
			}

			// Shortcut to patch a modulation source to the parameter we're already looking at
			if (getCurrentUI() == &soundEditor && ((x == 14 && y >= 5) || x == 15)) {
				const int32_t modSourceX = x - 14;
				PatchSource source = modSourceShortcuts[modSourceX][y];

				const bool second_layer_mod_source_shortcuts_toggled =
				    sourceShortcutBlinkFrequencies[modSourceX][y] == 0
				    && getCurrentMenuItem()->getParamKind() == modulation::params::Kind::PATCH_CABLE
				    && sourceShortcutBlinkColours[modSourceX][y] != 0b00000011; /* yellow */

				// Replace with the second layer shortcut (e.g. env3, lfo3) if the pad was pressed twice
				if (second_layer_mod_source_shortcuts_toggled) {
					const auto second_layer_source = modSourceShortcutsSecondLayer[modSourceX][y];
					if (second_layer_source != PatchSource::NOT_AVAILABLE) {
						source = second_layer_source;
					}
				}

				if (source == PatchSource::SOON) {
					display->displayPopup("SOON");
				}

				if (source >= kLastPatchSource) {
					return ActionResult::DEALT_WITH;
				}

				const bool previous_press_still_active = isOtherModSourcePadPressed(x, y);
				bool wentBack = false;

				int32_t newNavigationDepth = navigationDepth;

				while (true) {

					// Ask current MenuItem what to do with this action
					MenuItem* newMenuItem = menuItemNavigationRecord[newNavigationDepth]->patchingSourceShortcutPress(
					    source, previous_press_still_active);

					// If it says "go up a level and ask that MenuItem", do that
					if (newMenuItem == NO_NAVIGATION) {
						newNavigationDepth--;
						if (newNavigationDepth < 0) { // This normally shouldn't happen
							exitCompletely();
							return ActionResult::DEALT_WITH;
						}
						wentBack = true;
					}

					// Otherwise...
					else {
						// If we've been given a MenuItem to go into, do that
						if (newMenuItem
						    && newMenuItem->checkPermissionToBeginSession(currentModControllable, currentSourceIndex,
						                                                  &currentMultiRange)
						           != MenuPermission::NO) {
							// end current menu item session before beginning new menu item session
							endScreen();

							modulationItemFound = true;
							item = nullptr; // don't open another shortcut on top of this
							pushNavigationRecord(newNavigationDepth, newMenuItem);
							if (!wentBack) {
								display->setNextTransitionDirection(1);
							}
							beginScreen();

							if (getRootUI() == &automationView) {
								// if automation view is open in the background
								// potentially refresh grid if opening a new patch cable menu
								getCurrentMenuItem()->buttonAction(hid::button::SELECT_ENC, on, sdRoutineLock);
							}
						}

						// Otherwise, do nothing
						break;
					}
				}
			}

			// Shortcut to edit a parameter
			if (!modulationItemFound
			    && (x < 14 || (x == 14 && y < 5) || //< regular shortcuts
			        (x == 15 && y >= 1 && y <= 3))) {
				//< randomizer shortcuts

				item = paramShortcutsForSounds[x][y];
				if (getCurrentOutputType() == OutputType::KIT && item == &editNameMenu) {
					item = &drumNameEditMenu;
				}

				// Replace the current shortcut with a second layer shortcut if the pad was pressed twice
				secondLayerShortcutsToggled =
				    getCurrentMenuItem() != nullptr && x == currentParamShortcutX && y == currentParamShortcutY
				            && getCurrentMenuItem()->getParamKind() != modulation::params::Kind::PATCH_CABLE
				        ? !secondLayerShortcutsToggled
				        : false;

				if (secondLayerShortcutsToggled) {
					if (const auto secondLayerItem = paramShortcutsForSoundsSecondLayer[x][y];
					    secondLayerItem != nullptr) {
						item = secondLayerItem;
					}
				}
				else {
					secondLayerFallback = paramShortcutsForSoundsSecondLayer[x][y];
				}
			}
		}

		if (item) {
			if (item == comingSoonMenu) {
				display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_UNIMPLEMENTED));
				return ActionResult::DEALT_WITH;
			}

			// if we're in the menu and automation view is the root (background) UI
			// and you're using a grid shortcut, only allow use of shortcuts for parameters / patch cables
			MenuItem* newItem;
			newItem = (MenuItem*)item;
			// need to make sure we're already in the menu
			// because at this point menu may not have been setup yet
			// menu needs to be setup before menu items can call soundEditor.getCurrentModelStack()
			if (getCurrentUI() == &soundEditor) {
				deluge::modulation::params::Kind kind = newItem->getParamKind();
				if ((newItem->getParamKind() == deluge::modulation::params::Kind::NONE)
				    && getRootUI() == &automationView) {
					return ActionResult::DEALT_WITH;
				}
			}

			// Special shortcut for Note Row Editor menu: [audition pad] + [sequence direction pad]
			Clip* currentClip = getCurrentClip();
			if (currentClip->type == ClipType::INSTRUMENT && item == &sequenceDirectionMenu && display->haveOLED()
			    && runtimeFeatureSettings.get(HorizontalMenus) == On
			    && instrumentClipView.getNumNoteRowsAuditioning() == 1) {

				noteRowEditorRootMenu.focusChild(&sequenceDirectionMenu);
				instrumentClipView.enterNoteRowEditor();
				return ActionResult::DEALT_WITH;
			}

			const int32_t thingIndex = x & 1;

			D_PRINTLN("trying the setup");
			bool setupSuccess = setup(currentClip, item, thingIndex);

			// setup() fails before it sets currentSource, which may still point into the Sound of an earlier session
			// (possibly deleted since), so look at the Sound this shortcut is for directly
			Sound* shortcutSound = nullptr;
			if (!setupSuccess && currentClip->type == ClipType::INSTRUMENT) {
				Output* output = currentClip->output;
				if (output->type == OutputType::SYNTH) {
					shortcutSound = (SoundInstrument*)output;
				}
				else if (output->type == OutputType::KIT) {
					Drum* selectedDrum = ((Kit*)output)->selectedDrum;
					if (selectedDrum && selectedDrum->type == DrumType::SOUND) {
						shortcutSound = (SoundDrum*)selectedDrum;
					}
				}
			}

			if (!setupSuccess && item == &modulator0Volume && shortcutSound
			    && shortcutSound->sources[thingIndex].oscType == OscType::DX7) {
				item = &dxParam;
				setupSuccess = setup(currentClip, item, thingIndex);
			}

			// The smooth distortions' items for a sound or clip running the legacy ones
			if (!setupSuccess && legacyShortcutFallback(item) != nullptr) {
				item = legacyShortcutFallback(item);
				setupSuccess = setup(currentClip, item, thingIndex);
			}

			// The first layer doesn't apply to this sound (like Synth Mode for samples), so open the second layer
			if (!setupSuccess && secondLayerFallback != nullptr) {
				item = secondLayerFallback;
				setupSuccess = setup(currentClip, item, thingIndex);
			}

			if (!setupSuccess) {
				return ActionResult::DEALT_WITH;
			}

			enterOrUpdateSoundEditor(on);
			shortcutPadHeld(x, y);
		}
	}

	return ActionResult::DEALT_WITH;
}

void SoundEditor::enterOrUpdateSoundEditor(bool on) {
	// If not in SoundEditor yet
	if (getCurrentUI() != &soundEditor) {
		D_PRINTLN("updating sound editor");
		if (getCurrentUI() == &sampleMarkerEditor) {
			display->setNextTransitionDirection(0);
			changeUIAtLevel(&soundEditor, 1);
			renderingNeededRegardlessOfUI(); // Not sure if this is 100% needed... some of it is.
		}
		else {
			openUI(&soundEditor);
		}
	}

	// Or if already in SoundEditor
	else {
		display->setNextTransitionDirection(0);
		beginScreen();

		if (getRootUI() == &automationView) {
			// if automation view is open in the background
			// potentially refresh grid if opening a new parameter menu
			getCurrentMenuItem()->buttonAction(hid::button::SELECT_ENC, on, sdRoutineLock);
		}
	}
}

} // namespace deluge::gui

extern uint16_t batteryMV;

namespace deluge::gui {

ActionResult SoundEditor::padAction(int32_t x, int32_t y, int32_t on) {
	if (sdRoutineLock) {
		return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
	}

	RootUI* rootUI = getRootUI();

	ActionResult result = potentialShortcutPadAction(x, y, on);
	if (result != ActionResult::NOT_DEALT_WITH) {
		return result;
	}

	if (rootUI == &keyboardScreen) {
		keyboardScreen.padAction(x, y, on);
		return ActionResult::DEALT_WITH;
	}

	// Audition pads or Main Grid Pads
	else if (rootUI == &instrumentClipView) {
		if (inNoteEditor()) {
			// allow user to interact with main pads
			if (x < kDisplayWidth) {
				instrumentClipView.handleNoteEditorEditPadAction(x, y, on);
			}
			// exit menu if you press sidebar pads
			else {
				exitCompletely();
			}
			return ActionResult::DEALT_WITH;
		}
		else if (inNoteRowEditor()) {
			bool handled = instrumentClipView.handleNoteRowEditorPadAction(x, y, on);
			if (!handled) {
				exitCompletely();
			}
			return ActionResult::DEALT_WITH;
		}
		// allow user to interact with audition pads while in regular sound editor
		else if (x == kDisplayWidth + 1) {
			instrumentClipView.padAction(x, y, on);
			return ActionResult::DEALT_WITH;
		}
		// fall through below
	}

	else if (rootUI == &automationView) {
		ActionResult result = handleAutomationViewPadAction(x, y, on);
		if (result == ActionResult::DEALT_WITH) {
			return result;
		}
	}

	// Allow using performance view pads while in the sound editor menu
	else if (rootUI == &performanceView) {
		return performanceView.padAction(x, y, on);
	}

	// Otherwise...
	if (currentUIMode == UI_MODE_NONE && on) {
		if (getCurrentMenuItem() == &firmwareVersionMenu && y == 7) {
			char buffer[12] = {0};

			// Read available internal memory
			if (x == 15) {
				auto& region = GeneralMemoryAllocator::get().regions[MEMORY_REGION_INTERNAL];
				intToString(region.end - region.start, buffer);
				display->displayPopup(buffer);
				return ActionResult::DEALT_WITH;
			}

			// Read active voices
			else if (x == 14) {
				intToString(AudioEngine::getNumVoices() + AudioEngine::getNumAudio(), buffer);
				display->displayPopup(buffer);
				return ActionResult::DEALT_WITH;
			}

			else if (x == 13) {
				intToString(picFirmwareVersion, buffer);
				display->displayPopup(buffer);
				return ActionResult::DEALT_WITH;
			}
		}

		exitCompletely();
	}

	return ActionResult::DEALT_WITH;
}

ActionResult SoundEditor::handleAutomationViewPadAction(int32_t x, int32_t y, int32_t velocity) {
	// interact with automation view grid from menu
	bool editingParamInAutomationView = isEditingAutomationViewParam();

	// if we're not interacting with the same parameter currently selected in the menu
	// then only allow interacting with sidebar pads
	if ((x >= kDisplayWidth) || editingParamInAutomationView) {
		automationView.padAction(x, y, velocity);
		return ActionResult::DEALT_WITH;
	}
	return ActionResult::NOT_DEALT_WITH;
}

bool SoundEditor::isEditingAutomationViewParam() {
	// get the current menu item open
	MenuItem* currentMenuItem = getCurrentMenuItem();

	// get the param kind and index for that menu item (if there is one)
	// returns Kind::NONE / paramID = kNoParamID if we're not in a param menu
	deluge::modulation::params::Kind kind = currentMenuItem->getParamKind();
	int32_t paramID = currentMenuItem->getParamIndex();

	bool editingParamInAutomationArrangerView = false;
	bool editingParamInAutomationClipView = false;

	if (kind != deluge::modulation::params::Kind::NONE && paramID != deluge::modulation::params::kNoParamID) {
		// are in automation arranger view and editing the same param open in the menu?
		editingParamInAutomationArrangerView = automationView.onArrangerView
		                                       && (kind == currentSong->lastSelectedParamKind)
		                                       && (paramID == currentSong->lastSelectedParamID);

		Clip* clip = getCurrentClip();

		// are in automation clip view and editing the same param open in the menu?
		editingParamInAutomationClipView = !automationView.onArrangerView && (kind == clip->lastSelectedParamKind)
		                                   && (paramID == clip->lastSelectedParamID);
	}

	return (editingParamInAutomationArrangerView || editingParamInAutomationClipView);
}

ActionResult SoundEditor::verticalEncoderAction(int32_t offset, bool inCardRoutine) {
	if (inNoteEditor()) {
		return instrumentClipView.handleNoteEditorVerticalEncoderAction(offset, inCardRoutine);
	}
	else if (inNoteRowEditor()) {
		return instrumentClipView.handleNoteRowEditorVerticalEncoderAction(offset, inCardRoutine);
	}
	else if (Buttons::isShiftButtonPressed() || Buttons::isButtonPressed(deluge::hid::button::X_ENC)) {
		return ActionResult::DEALT_WITH;
	}
	return getRootUI()->verticalEncoderAction(offset, inCardRoutine);
}

bool SoundEditor::pcReceivedForMidiLearn(MIDICable& cable, int32_t channel, int32_t program) {
	if (currentUIMode == UI_MODE_MIDI_LEARN && !Buttons::isShiftButtonPressed()) {
		getCurrentMenuItem()->learnProgramChange(cable, channel, program);
		return true;
	}
	return false;
}
bool SoundEditor::noteOnReceivedForMidiLearn(MIDICable& cable, int32_t channel, int32_t note, int32_t velocity) {
	return getCurrentMenuItem()->learnNoteOn(cable, channel, note);
}

// Returns true if some use was made of the message here
bool SoundEditor::midiCCReceived(MIDICable& cable, uint8_t channel, uint8_t ccNumber, uint8_t value) {

	if (currentUIMode == UI_MODE_MIDI_LEARN && !Buttons::isShiftButtonPressed()) {
		getCurrentMenuItem()->learnCC(cable, channel, ccNumber, value);
		return true;
	}

	return false;
}

// Returns true if some use was made of the message here
bool SoundEditor::pitchBendReceived(MIDICable& cable, uint8_t channel, uint8_t data1, uint8_t data2) {

	if (currentUIMode == UI_MODE_MIDI_LEARN && !Buttons::isShiftButtonPressed()) {
		getCurrentMenuItem()->learnKnob(&cable, 128, 0, channel);
		return true;
	}

	return false;
}

void SoundEditor::modEncoderAction(int32_t whichModEncoder, int32_t offset) {
	if (getRootUI() == &automationView) {
		automationView.modEncoderAction(whichModEncoder, offset);
	}
	else {
		// If learn button is pressed, learn this knob for current param
		if (currentUIMode == UI_MODE_MIDI_LEARN) {

			// But, can't do it if it's a Kit and affect-entire is on!
			if (editingKitAffectEntire()) {
				// IndicatorLEDs::indicateErrorOnLed(affectEntireLedX, affectEntireLedY);
			}

			// Otherwise, everything's fine
			else {
				getCurrentMenuItem()->learnKnob(nullptr, whichModEncoder, getCurrentOutput()->modKnobMode, 255);
			}
		}

		// Otherwise, send the action to the Editor as usual
		else {
			UI::modEncoderAction(whichModEncoder, offset);
		}
	}
}

void SoundEditor::modEncoderButtonAction(uint8_t whichModEncoder, bool on) {
	if (getRootUI() == &automationView) {
		automationView.modEncoderButtonAction(whichModEncoder, on);
	}
	else {
		UI::modEncoderButtonAction(whichModEncoder, on);
	}
}

bool SoundEditor::setup(Clip* clip, const MenuItem* item, int32_t sourceIndex, KitTarget kitTarget) {
	// What a kit's menu edits. The root menu chosen below and what it edits both come from this
	bool newKitGlobalFXMenu;
	switch (kitTarget) {
	case KitTarget::KIT:
		newKitGlobalFXMenu = true;
		break;
	case KitTarget::DRUM:
		newKitGlobalFXMenu = false;
		break;
	default:
		newKitGlobalFXMenu = wouldEditKitAffectEntire();
		break;
	}

	Sound* newSound = nullptr;
	ParamManagerForTimeline* newParamManager = nullptr;
	ArpeggiatorSettings* newArpSettings = nullptr;
	ModControllableAudio* newModControllable = nullptr;

	InstrumentClip* instrumentClip = nullptr;

	Output* output = nullptr;
	OutputType outputType = OutputType::NONE;

	UI* currentUI = getCurrentUI();

	// getParamManager and ModControllable for Performance Session View (and Session View)
	if (!rootUIIsClipMinderScreen()) {
		char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithThreeMainThings* modelStack =
		    currentSong->setupModelStackWithSongAsTimelineCounter(modelStackMemory);
		if (modelStack) {
			newParamManager = (ParamManagerForTimeline*)modelStack->paramManager;
			newModControllable = (ModControllableAudio*)modelStack->modControllable;
		}
	}
	else if (clip) {
		output = clip->output;
		outputType = output->type;

		// InstrumentClips
		if (clip->type == ClipType::INSTRUMENT) {
			instrumentClip = (InstrumentClip*)clip;

			// Kit
			if (outputType == OutputType::KIT) {
				Drum* selectedDrum = ((Kit*)output)->selectedDrum;

				// If Affect Entire is selected and you didn't enter menu using a grid shortcut for a kit row param
				if (newKitGlobalFXMenu) {
					newModControllable = (ModControllableAudio*)(Instrument*)output->toModControllable();
					newParamManager = &instrumentClip->paramManager;
					newArpSettings = &instrumentClip->arpSettings;
				}

				// If a SoundDrum is selected...
				else if (selectedDrum) {
					if (selectedDrum->type == DrumType::SOUND) {
						NoteRow* noteRow = instrumentClip->getNoteRowForDrum(selectedDrum);
						if (noteRow == nullptr) {
							return false;
						}
						newSound = (SoundDrum*)selectedDrum;
						newModControllable = newSound;
						newParamManager = &noteRow->paramManager;
						newArpSettings = &((SoundDrum*)selectedDrum)->arpSettings;
					}
					else if (selectedDrum->type == DrumType::MIDI || selectedDrum->type == DrumType::GATE) {
						newArpSettings = &((NonAudioDrum*)selectedDrum)->arpSettings;
					}
				}

				// Otherwise, do nothing
				else {
					if (item == &sequenceDirectionMenu) {
						display->displayPopup(
						    deluge::l10n::get(deluge::l10n::String::STRING_FOR_SELECT_A_ROW_OR_AFFECT_ENTIRE));
					}
					return false;
				}
			}

			else {

				// Synth
				if (outputType == OutputType::SYNTH) {
					newSound = (SoundInstrument*)output;
					newModControllable = newSound;
				}

				// CV or MIDI - not much happens

				newParamManager = &clip->paramManager;
				newArpSettings = &instrumentClip->arpSettings;
			}
		}

		// AudioClips
		else {
			newParamManager = &clip->paramManager;
			newModControllable = (ModControllableAudio*)output->toModControllable();
		}
	}

	MenuItem* newItem;

	if (item) {
		newItem = (MenuItem*)item;

		// On an oscillator that uses variants, its FILE, START, END and TRANSPOSE pads go through its slot
		// picker instead of the items main opens, which step aside there.
		menu_item::sample::SlotPickerTarget slotPickerTarget;
		if (newSound != nullptr) {
			if (auto* slotPicker = getSlotPickerForShortcut(newItem, newSound, &slotPickerTarget)) {
				slotPicker->setTarget(slotPickerTarget);
				newItem = slotPicker;
			}
		}
	}
	else {
		if (clip) {
			actionLogger.deleteAllLogs();

			if (clip->type == ClipType::INSTRUMENT) {
				if (currentUIMode == UI_MODE_NOTES_PRESSED) {
					newItem = &noteEditorRootMenu;
				}
				else if (currentUIMode == UI_MODE_AUDITIONING) {
					newItem = &noteRowEditorRootMenu;
				}
				else if (outputType == OutputType::MIDI_OUT) {
					soundEditorRootMenuMIDIOrCV.title = l10n::String::STRING_FOR_MIDI_INST_MENU_TITLE;
doMIDIOrCV:
					newItem = &soundEditorRootMenuMIDIOrCV;
				}
				else if (outputType == OutputType::CV) {
					soundEditorRootMenuMIDIOrCV.title = l10n::String::STRING_FOR_CV_INSTRUMENT;
					goto doMIDIOrCV;
				}

				else if ((outputType == OutputType::KIT) && newKitGlobalFXMenu) {
					newItem = &soundEditorRootMenuKitGlobalFX;
				}

				else if ((outputType == OutputType::KIT) && ((Kit*)output)->selectedDrum != nullptr
				         && ((Kit*)output)->selectedDrum->type == DrumType::MIDI) {
					newItem = &soundEditorRootMenuMidiDrum;
				}

				else if ((outputType == OutputType::KIT) && ((Kit*)output)->selectedDrum != nullptr
				         && ((Kit*)output)->selectedDrum->type == DrumType::GATE) {
					newItem = &soundEditorRootMenuGateDrum;
				}

				else {
					newItem = (outputType == OutputType::KIT) ? &soundEditorRootMenuDrum : &soundEditorRootMenu;
				}
			}

			else {
				newItem = &soundEditorRootMenuAudioClip;
			}
		}
		else {
			if ((currentUI == &performanceView) && !Buttons::isShiftButtonPressed()) {
				newItem = &soundEditorRootMenuPerformanceView;
			}
			else if ((currentUI == &sessionView || currentUI == &arrangerView || currentUI == &automationView)
			         && !Buttons::isShiftButtonPressed()) {
				newItem = &soundEditorRootMenuSongView;
			}
			else {
				newItem = &settingsRootMenu;
			}
		}
	}

	// This isn't a very nice solution, but we have to set currentParamManager before calling
	// checkPermissionToBeginSession(), because in a minority of cases, like "patch cable strength" / "modulation
	// depth", it needs this. If permission is refused, the menu that's open stays open, so put these back - or it'd
	// be left reading through another output's ParamManager (E411 if that has no patched params)
	ParamManagerForTimeline* const previousParamManager = currentParamManager;
	ModControllableAudio* const previousModControllable = currentModControllable;
	const bool previousKitGlobalFXMenu = setupKitGlobalFXMenu;
	currentParamManager = newParamManager;
	view.setSoundEditorParamManager(currentParamManager);
	// And we also have to set currentModControllable before focusing on the child item in a horizontal menu
	currentModControllable = newModControllable;
	setupKitGlobalFXMenu = newKitGlobalFXMenu;

	MenuItem* horizontal_menu_child = newItem;
	HorizontalMenu* parent = maybeGetParentMenu(horizontal_menu_child);

	::MultiRange* newRange = currentMultiRange;

	if ((currentUI != &soundEditor && currentUI != &sampleMarkerEditor) || sourceIndex != currentSourceIndex) {
		newRange = nullptr;
	}

	MenuPermission result =
	    horizontal_menu_child->checkPermissionToBeginSession(newModControllable, sourceIndex, &newRange);

	if (result == MenuPermission::NO) {
		// The browser won't be opened so forget where maybeGetParentMenu() said to go once a file is chosen
		sampleBrowser.clearMenuHeadingTo();
		currentParamManager = previousParamManager;
		view.setSoundEditorParamManager(currentParamManager);
		currentModControllable = previousModControllable;
		setupKitGlobalFXMenu = previousKitGlobalFXMenu;
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_PARAMETER_NOT_APPLICABLE));
		return false;
	}
	if (result == MenuPermission::MUST_SELECT_RANGE) {

		D_PRINTLN("must select range");

		newRange = nullptr;
		multiRangeMenu.menuItemHeadingTo = horizontal_menu_child;
		newItem = &multiRangeMenu;
	}
	else if (parent != nullptr && parent->focusChild(horizontal_menu_child)) {
		newItem = parent;
	}

	if (display->haveOLED()) {
		display->cancelPopup();
	}

	allowsNoteTails = true;
	if (newSound != nullptr) {
		char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithSoundFlags* modelStack = getCurrentModelStack(modelStackMemory)->addSoundFlags();
		allowsNoteTails = newSound->allowNoteTails(modelStack, true);
	}

	currentSound = newSound;
	currentArpSettings = newArpSettings;
	currentMultiRange = newRange;

	if (currentModControllable) {
		currentSidechain = &currentModControllable->sidechain;
	}

	if (currentSound) {
		currentSourceIndex = sourceIndex;
		currentSource = &currentSound->sources[currentSourceIndex];
		currentSampleControls = &currentSource->sampleControls;
		currentPriority = &currentSound->voicePriority;

		if (result == MenuPermission::YES && currentMultiRange == nullptr) {
			if (currentSource->ranges.getNumElements()) {
				currentMultiRange = (MultisampleRange*)currentSource->ranges.getElement(0); // Is this good?
			}
		}
	}
	else if (clip != nullptr && clip->type == ClipType::AUDIO) { // No clip for the song-level menus
		AudioClip* audioClip = (AudioClip*)clip;
		currentSampleControls = &audioClip->sampleControls;
		currentPriority = &audioClip->voicePriority;
	}

	// With the range settled, an item that only asks a further question can lead straight on when there's
	// one answer - see MenuItem::destinationOnceRangeIsKnown().
	if (result == MenuPermission::YES) {
		newItem = newItem->destinationOnceRangeIsKnown();
	}

	// end current menu item session before beginning new menu item session
	endScreen();

	navigationDepth = 0;
	shouldGoUpOneLevelOnBegin = false;
	menuItemNavigationRecord[navigationDepth] = newItem;
	display->setNextTransitionDirection(1);

	return true;
}

MenuItem* SoundEditor::getCurrentMenuItem() {
	return menuItemNavigationRecord[navigationDepth];
}

bool SoundEditor::inSettingsMenu() {
	return (menuItemNavigationRecord[0] == &settingsRootMenu);
}

bool SoundEditor::inNoteEditor() {
	return (menuItemNavigationRecord[0] == &noteEditorRootMenu);
}

bool SoundEditor::inNoteRowEditor() {
	return (menuItemNavigationRecord[0] == &noteRowEditorRootMenu);
}

// used to jump from note row editor to note editor and back
void SoundEditor::toggleNoteEditorParamMenu(int32_t on) {
	MenuItem* currentMenuItem = getCurrentMenuItem();
	MenuItem* newMenuItem = nullptr;
	bool inHorizontalMenu = display->haveOLED() && runtimeFeatureSettings.isOn(HorizontalMenus);

	// if you're holding down a note
	// see if you're currently editing a row param
	// if so, enter the note editor menu for that param
	if (on) {
		if (currentMenuItem == &noteRowProbabilityMenu) {
			newMenuItem = &noteProbabilityMenu;
		}
		else if (currentMenuItem == &noteRowIteranceMenu) {
			newMenuItem = &noteIteranceMenu;
		}
		else if (currentMenuItem == &noteRowFillMenu) {
			newMenuItem = &noteFillMenu;
		}
		else if (currentMenuItem == &noteRowEditorRootMenu && inHorizontalMenu) {
			newMenuItem = &noteEditorRootMenu;
		}
	}
	// if you're release a note
	// see if you're currently editing a note param
	// if so, enter the note row editor menu for that param
	else {
		if (currentMenuItem == &noteProbabilityMenu) {
			newMenuItem = &noteRowProbabilityMenu;
		}
		else if (currentMenuItem == &noteIteranceMenu) {
			newMenuItem = &noteRowIteranceMenu;
		}
		else if (currentMenuItem == &noteFillMenu) {
			newMenuItem = &noteRowFillMenu;
		}
		else if (currentMenuItem == &noteEditorRootMenu && inHorizontalMenu) {
			newMenuItem = &noteRowEditorRootMenu;
		}
	}

	if (newMenuItem && newMenuItem->shouldEnterSubmenu()) {
		// holding down note pad, enter note param menu
		if (on) {
			enterSubmenu(newMenuItem);
		}
		// release note pad, go back to previous row menu
		else {
			goUpOneLevel();
		}
	}
}

bool SoundEditor::isUntransposedNoteWithinRange(int32_t noteCode) {
	// getRangeIndex(), not getRange(): this runs for every visible pad on each redraw, and getRange() also moves
	// the source's defaultRangeI, which the note-range picker opens on. It would end up on the zone of the
	// highest note shown rather than the one last picked or played.
	Source& source = *soundEditor.currentSource;
	return (source.ranges.getNumElements() > 1
	        && source.ranges.getElement(source.getRangeIndex(noteCode + soundEditor.currentSound->transpose))
	               == soundEditor.currentMultiRange);
}

void SoundEditor::setCurrentMultiRange(int32_t i) {
	currentMultiRangeIndex = i;
	currentMultiRange = (MultisampleRange*)soundEditor.currentSource->ranges.getElement(i);
}

MenuPermission SoundEditor::checkPermissionToBeginSessionForRangeSpecificParam(Sound* sound, int32_t whichThing,
                                                                               ::MultiRange** previouslySelectedRange) {

	Source* source = &sound->sources[whichThing];

	::MultiRange* firstRange = source->getOrCreateFirstRange();
	if (!firstRange) {
		display->displayError(Error::INSUFFICIENT_RAM);
		return MenuPermission::NO;
	}

	// NOTE: This function used to have automaticallySelectIfOnlyOne-parameter, for which FileSelector
	// and AudioRecorder passed false, and and which was checked in the second half of the OR below.
	//
	// Since there was only one option to select, and there was no available reasoning for these exceptions,
	// that parameter was removed in 2024-08. If there's new weirdness with FileSelector or AudioRecorder,
	// then we've discovered the reason for the exceptions... and if not, then the UX is slightly smoother.
	if (soundEditor.editingKit() || (source->ranges.getNumElements() == 1)) {
		*previouslySelectedRange = firstRange;
		return MenuPermission::YES;
	}

	if (getCurrentUI() == &soundEditor && *previouslySelectedRange && currentSourceIndex == whichThing) {
		return MenuPermission::YES;
	}

	return MenuPermission::MUST_SELECT_RANGE;
}

void SoundEditor::cutSound() {
	if (getCurrentClip()->type == ClipType::AUDIO) {
		getCurrentAudioClip()->unassignVoiceSample(false);
	}
	else {
		soundEditor.currentSound->killAllVoices();
	}
}

AudioFileHolder* SoundEditor::getCurrentAudioFileHolder() {

	if (getCurrentClip()->type == ClipType::AUDIO) {
		return &getCurrentAudioClip()->sampleHolder;
	}

	else {
		return currentMultiRange->getAudioFileHolder();
	}
}

ModelStackWithThreeMainThings* SoundEditor::getCurrentModelStack(void* memory) {
	// Song-level menus need no clip, and the song may have none selected, e.g. after deleting it, so look one up only
	// in a clip's view.
	if (!rootUIIsClipMinderScreen()) {
		return currentSong->setupModelStackWithSongAsTimelineCounter(memory);
	}

	auto* modelStack = currentSong->setupModelStackWithCurrentClip(memory);
	auto* clip = getCurrentClip();
	if (clip && clip->type == ClipType::INSTRUMENT && clip->output && clip->output->type == OutputType::KIT
	    && !static_cast<InstrumentClip*>(clip)->affectEntire) {
		auto* drum = static_cast<Kit*>(clip->output)->selectedDrum;
		if (drum) {
			int32_t noteRowIndex;
			auto* noteRow = static_cast<InstrumentClip*>(clip)->getNoteRowForDrum(drum, &noteRowIndex);
			if (noteRow) {
				return modelStack->addNoteRow(noteRowIndex, noteRow)
				    ->addOtherTwoThings(currentModControllable, currentParamManager);
			}
		}
	}
	// currentModControllable is audio-only and stays null for MIDI/CV menus.
	// Their parameter model stack still needs the actual output owner.
	ModControllable* owner = currentModControllable;
	if (owner == nullptr && clip != nullptr && clip->type == ClipType::INSTRUMENT
	    && currentParamManager == &clip->paramManager) {
		owner = clip->output->toModControllable();
	}
	return modelStack->addOtherTwoThingsButNoNoteRow(owner, currentParamManager);
}

void SoundEditor::mpeZonesPotentiallyUpdated() {
	if (getCurrentUI() == this) {
		MenuItem* currentMenuItem = getCurrentMenuItem();
		if (currentMenuItem == &mpe::zoneNumMemberChannelsMenu) {
			currentMenuItem->readValueAgain();
		}
	}
}

HorizontalMenu* SoundEditor::maybeGetParentMenu(MenuItem* item) {
	if (util::one_of<MenuItem*>(item, {&sample0StartMenu, &sample1StartMenu, &audioClipSampleMarkerEditorMenuEnd})) {
		// for sample start/end points we go straight to waveform editor UI
		return nullptr;
	}

	const auto chain = getCurrentHorizontalMenusChain(false);
	if (!chain.has_value()) {
		return nullptr;
	}

	const auto it = std::ranges::find_if(chain.value(), [&](HorizontalMenu* menu) { return menu->hasItem(item); });
	if (it == chain->end()) {
		return nullptr;
	}

	if (util::one_of<MenuItem*>(item, {&file0SelectorMenu, &file1SelectorMenu})) {
		// for file selectors we go straight to the browser
		// and automatically navigate to the source horizontal menu when a file is selected
		sampleBrowser.menuItemHeadingTo = item;
		sampleBrowser.parentMenuHeadingTo = *it;
		return nullptr;
	}

	if (util::one_of<MenuItem*>(item, {&sample0RecorderMenu, &sample1RecorderMenu})) {
		// for sample recorders we automatically navigate to the source menu when a sample was recorded
		// with focusing on the file selector's item
		MenuItem* headingTo = item == &sample0RecorderMenu ? &file0SelectorMenu : &file1SelectorMenu;
		static_cast<osc::AudioRecorder*>(item)->menuItemHeadingTo = headingTo;
		static_cast<osc::AudioRecorder*>(item)->parentMenuHeadingTo = &sourceMenuGroup;
	}

	return *it;
}

std::optional<std::span<HorizontalMenu* const>> SoundEditor::getCurrentHorizontalMenusChain(bool checkNavigationDepth) {
	if (checkNavigationDepth && navigationDepth > 0) {
		// If a horizontal menu was accessed from the sound menu,
		// we shouldn't allow switching between menus in the chain because the sound menu has different hierarchy
		return std::nullopt;
	}
	if (!display->haveOLED() || runtimeFeatureSettings.get(HorizontalMenus) == Off) {
		return std::nullopt;
	}
	if (!rootUIIsClipMinderScreen()) {
		return horizontalMenusChainForSong;
	}
	if (editingKitAffectEntire()) {
		return horizontalMenusChainForKit;
	}
	if (editingCVOrMIDIClip()) {
		return horizontalMenusChainForMidiOrCv;
	}
	if (getCurrentAudioClip() != nullptr) {
		return horizontalMenusChainForAudioClip;
	}
	return horizontalMenusChainForSound;
}

void SoundEditor::renderOLED(deluge::hid::display::oled_canvas::Canvas& canvas) {

	// Sorry - extremely ugly hack here.
	MenuItem* currentMenuItem = getCurrentMenuItem();
	if (currentMenuItem == static_cast<void*>(&nameEditMenu)
	    || currentMenuItem == static_cast<void*>(&drumNameEditMenu)) {
		if (!navigationDepth) {
			return;
		}
		currentMenuItem = menuItemNavigationRecord[navigationDepth - 1];
	}
	if (currentMenuItem) {
		currentMenuItem->renderOLED();
	}
}

// Zone-scoped menus carry the picked zone in their own title (see submenu::ActualSource and
// sample::RoundRobinSlot) rather than drawing it separately - the top-right corner of the title row
// is already taken by the horizontal menu's page counter.
int32_t SoundEditor::getCurrentZoneIndex(int32_t sourceId) {
	if (currentSound == nullptr) {
		return -1;
	}
	Source& source = currentSound->sources[sourceId];
	int32_t numRanges = source.ranges.getNumElements();
	if (numRanges == 0) {
		return -1;
	}
	if (numRanges == 1) {
		return 0;
	}

	// The zone picked for this editing session, while the editor still holds it. Found by address rather
	// than read from currentMultiRangeIndex: setCurrentSource() can point currentMultiRange at the first
	// zone without updating the index, and a title built from the index would then name a different zone
	// from the one the pads, the browser and the marker editor are working on.
	if (currentSourceIndex == sourceId && currentMultiRange != nullptr) {
		for (int32_t i = 0; i < numRanges; i++) {
			if (source.ranges.getElement(i) == currentMultiRange) {
				return i;
			}
		}
	}

	// No zone held: say so rather than guess. The source's defaultRangeI isn't a record of the zone you
	// picked - playback moves it, and so does the keyboard-pad zone highlight, which checks every visible
	// pad and usually leaves it on the zone of the highest note shown - so falling back to it could name,
	// and edit, a zone you never chose. Every way into the zone-scoped menus holds a zone, and they keep
	// it as you move around them; if one is ever lost, they step aside instead.
	return -1;
}

void SoundEditor::appendCurrentZoneDescription(std::string& out, int32_t sourceId) {
	if (currentSound == nullptr) {
		return;
	}
	Source& source = currentSound->sources[sourceId];
	int32_t numRanges = source.ranges.getNumElements();
	int32_t zoneIndex = getCurrentZoneIndex(sourceId);
	// Nothing to say on a single-zone source: there is no other zone to distinguish it from.
	if (numRanges <= 1 || zoneIndex < 0) {
		return;
	}

	// Same vocabulary the note-range picker itself uses: "-C4" for the bottom zone, "C#4-" for the
	// top one, "C3-F#4" in between.
	char zoneText[12];
	char* pos = zoneText;
	if (zoneIndex > 0) {
		noteCodeToString(source.ranges.getElement(zoneIndex - 1)->topNote + 1, pos, nullptr, true,
		                 useSharpsForNoteNames());
		pos = zoneText + strlen(zoneText);
	}
	*(pos++) = '-';
	*pos = 0;
	if (zoneIndex < numRanges - 1) {
		noteCodeToString(source.ranges.getElement(zoneIndex)->topNote, pos, nullptr, true, useSharpsForNoteNames());
	}

	out += " ";
	out += zoneText;
}

bool SoundEditor::inNoteRangePicker() {
	return getCurrentMenuItem() == &menu_item::multiRangeMenu;
}
} // namespace deluge::gui

/*
char modelStackMemory[MODEL_STACK_MAX_SIZE];
ModelStackWithThreeMainThings* modelStack = soundEditor.getCurrentModelStack(modelStackMemory);
*/
