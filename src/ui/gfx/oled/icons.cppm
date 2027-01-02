/// @file
/// @brief The OLED's icons: one `Icon` per bitmap the UI draws.

export module deluge.ui.gfx.oled.icons;

import deluge.ui.gfx.oled.canvas;

export namespace deluge::ui::gfx::oled::icons {
extern const Icon sync_type_triplets;
extern const Icon sync_type_dotted;
extern const Icon sync_type_even;
extern const Icon switcher_off;
extern const Icon switcher_on;
extern const Icon arp_mode_up;
extern const Icon arp_mode_up_down;
extern const Icon arp_mode_walk;
extern const Icon arp_mode_custom;
extern const Icon locked_big;
extern const Icon unlocked_big;
extern const Icon dice;
extern const Icon sine;
extern const Icon triangle;
extern const Icon square;
extern const Icon saw;
extern const Icon sample_hold;
extern const Icon random_walk;
extern const Icon warbler;
extern const Icon direction;
extern const Icon knob_arc;
extern const Icon infinity;
extern const Icon sample;
extern const Icon wavetable;
extern const Icon input;
extern const Icon mic;
extern const Icon folder_big;
extern const Icon loop_point;
extern const Icon sample_mode_loop;
extern const Icon sample_mode_once;
extern const Icon sample_mode_cut;
extern const Icon sample_mode_stretch;
extern const Icon keyboard;
extern const Icon crossed_out_keyboard;

/// @{
/// @name Menu-row icons
///
/// 7 columns wide -- exactly the kSubmenuIconSpacingX the submenu renderer blits them at.
/// @note Legacy icon `checkedBoxIcon`.
extern const Icon checked_box;
/// @note Legacy icon `uncheckedBoxIcon`.
extern const Icon unchecked_box;
/// @note Legacy icon `submenuArrowIcon`.
extern const Icon submenu_arrow;
/// @brief The bolder chevron the *horizontal* menu draws for a submenu slot.
/// @note Legacy icon `submenuArrowIconBold`.
extern const Icon submenu_arrow_bold;
/// @}

/// @{
/// @name Routing-diagram arrowheads (`ui/widgets/oled/routing.cppm`)
/// @note Legacy icons `OLED::downArrowIcon` (5 wide) and `OLED::rightArrowIcon` (3 wide).
extern const Icon arrow_down;
extern const Icon arrow_right;
/// @}

/// @{
/// @name File-browser row icons (`ui/scenes/browser/browser_scene.h`)
///
/// 8 columns wide -- exactly the `iconWidth` `Browser::renderOLED` blits them at
/// (`origin/main:src/deluge/gui/ui/browser/browser.cpp`) -- except `browser_midi_edge`, which is the MIDI plug's ninth
/// column drawn on its own.
/// @note Legacy icon `OLED::folderIcon`.
extern const Icon browser_folder;
/// @note Legacy icon `OLED::waveIcon`, `SampleBrowser`'s `fileIcon`.
extern const Icon browser_wave;
/// @note Legacy icon `OLED::songIcon`, the song browsers' `fileIcon`, as the browser blits it: its first 8 columns.
extern const Icon browser_song;
/// @note Legacy icon `OLED::synthIcon`, the synth and kit-row save browsers' `fileIcon`.
extern const Icon browser_synth;
/// @note Legacy icon `OLED::kitIcon`, the kit save browser's `fileIcon`.
extern const Icon browser_kit;
/// @note Legacy icon `OLED::midiIcon`, `LoadMidiDeviceDefinitionUI`'s `fileIcon`.
extern const Icon browser_midi;
/// @note Legacy icon `OLED::midiIconPt2`, its `fileIconPt2` -- one column, see icons.cpp.
extern const Icon browser_midi_edge;
/// @}

/// @{
/// @name Sample-marker editor (`ui/scenes/marker/marker_scene.h`)
/// @note Legacy icon `OLED::lockIcon` (`origin/main:src/deluge/hid/display/oled_icons.cpp`), 7 columns wide. **It is
///       nine pixels tall and a byte is eight**, so legacy's own comment says "remember to draw a
///       rectangle under it so it looks correct" -- `SampleMarkerEditor::renderOLED` does that with
///       an `invertArea` one row below (`origin/main:src/deluge/gui/ui/sample_marker_editor.cpp`), and so does
///       `ui::widgets::oled::title_badge`, which is the only intended caller.
extern const Icon marker_lock;
/// @}
} // namespace deluge::ui::gfx::oled::icons
