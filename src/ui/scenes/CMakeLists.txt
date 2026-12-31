# deluge_ui_scenes -- the scenes a Shell stacks: the menu interpreter, the browser, the editors and the overlays.
# May include ui/**, base/**, libdeluge/**, midi/** (the MIDI protocol library), the standard library, and the model's
# words and values; scripts/layers.toml's `scenes-includes-outside` is the exact list, and
# `scenes-reads-outside-bind` keeps every read of the model's records in ui/scenes/bind. Never gui/ otherwise, never
# hid/, and no root-level header (`scenes-includes-root-header`).
#
# Link direction: deluge_ui_scenes links no part of the app (`scenes-link-app`); tests/unit/ui/scenes/fakes links it
# whole, over the ports' fakes, with no app.
add_library(deluge_ui_scenes STATIC
    l10n_bridge.cpp
    profile.cpp
    registry.cpp
    menu/bindings.cpp
    menu/context.cpp
    menu/chains.cpp
    menu/learn.cpp
    menu/menu_core.cpp
    menu/menu_scene.cpp
    menu/present.cpp
    menu/surface_present.cpp
    menu/shortcut_overlay.cpp
    menu/value_session.cpp
    menu/voice_usage.cpp
    menu/walk.cpp
    menu/node_id.cpp
    menu/page_buttons.cpp
    menu/pads.cpp
    menu/relevance.cpp
    menu/shortcut_blink.cpp
    menu/shortcuts.cpp
    menu/validate.cpp
    # The menu tables: the sound editor's six subtrees, the sound-editor root and everything hanging
    # off it, the settings root and the nine other roots `SoundEditor::setup` can open. The `Node`
    # literals live in the matching menu/nodes/*.h headers as `inline constexpr` (so the constexpr
    # shortcut tables can take their addresses); these translation units hold the get/set hook
    # bodies and the exported root spans.
    menu/nodes/actions.cpp
    menu/nodes/column_hooks.cpp
    menu/nodes/context_menu_items.cpp
    menu/nodes/detail.cpp
    menu/nodes/dx.cpp
    menu/nodes/dx_algorithms.cpp
    menu/nodes/dx_tables.cpp
    menu/nodes/dynamic.cpp
    menu/nodes/edit_name.cpp
    menu/nodes/midi_command.cpp
    menu/nodes/midi_device.cpp
    menu/nodes/multi_range.cpp
    menu/nodes/note.cpp
    menu/nodes/output_items.cpp
    menu/nodes/patch_cables.cpp
    menu/nodes/roots.cpp
    menu/nodes/sample.cpp
    menu/nodes/scales.cpp
    menu/nodes/settings.cpp
    menu/nodes/sound_actions.cpp
    menu/nodes/sound_arp.cpp
    menu/nodes/sound_bend.cpp
    menu/nodes/sound_compressor.cpp
    menu/nodes/sound_env.cpp
    menu/nodes/sound_filters.cpp
    menu/nodes/sound_fx.cpp
    menu/nodes/sound_lfo.cpp
    menu/nodes/sound_master.cpp
    menu/nodes/sound_osc.cpp
    menu/nodes/sound_randomizer.cpp
    menu/nodes/sound_root.cpp
    menu/nodes/sound_sidechain.cpp
    menu/nodes/sound_unison.cpp
    menu/nodes/sound_voice.cpp
    # the one scene that replaces legacy's five-class `origin/main:src/deluge/gui/ui/rename/` directory.
    rename/present.cpp
    rename/rename_scene.cpp
    # the one scene that replaces legacy's `gui::ContextMenu` hierarchy.
    context_menu/context_menu_scene.cpp
    context_menu/present_window.cpp
    # the async listing seam. Not a scene -- a request/poll object a scene owns, sitting
    # between the tick-driven shell and the host's lister.
    # the save browsers' name variations, pure functions.
    browser/naming.cpp
    # what every file browser does with the card's listing: the selection, the folders, the typed name.
    browser/core/file_browse.cpp
    # a browser's favourites over its keyboard.
    browser/core/favourites_row.cpp
    # the one scene that replaces main's two browser subclasses the menu tree
    # reaches -- `SampleBrowser` and `LoadMidiDeviceDefinitionUI` -- over the seam above.
    browser/browser_scene.cpp
    browser/present.cpp
    # the save browser: the song's, and the table the preset saves become rows of.
    save/save_scene.cpp
    # the song browser: songs to load, with their preview pads.
    song_load/song_load_scene.cpp
    preset_load/preset_load_scene.cpp
    # the pattern load browser: patterns pasted into the clip, previewed with PLAY.
    pattern_load/pattern_load_scene.cpp
    # the sample marker editor.
    marker/marker_scene.cpp
    marker/present.cpp
    # the audio recorder -- the one scene that replaces `origin/main:src/deluge/gui/ui/audio_recorder.cpp`'s
    # menu-driven half (its output-recording half stays on the legacy object; see the header).
    recorder/recorder_scene.cpp
    recorder/present.cpp
    # the mod-encoder value popup -- the first of the two overlay scenes.
    overlay/param_popup_scene.cpp
    # the idle animation -- the second overlay scene, and the only one registered under a
    # kind of the SHELL's own (`SceneKind::Screensaver`), because `shell::Screensaver` pushes it by
    # name. The two animations it draws moved out of `hid/display/` to `ui/widgets/oled/` in the same task.
    overlay/screensaver_scene.cpp
    overlay/stem_export_scene.cpp
    # the gold-knob half of legacy's `View`, as a `shell::Service` that lives here
    # (not in `src/ui/shell`) because it is entirely about the model. See `services/mod_knobs.h`.
    services/mod_knobs.cpp
    # The menu shell's `KnobPresentation`: how the gold knobs show through its scene stack and frame. See
    # `services/guest_knob_presentation.h`.
    services/guest_knob_presentation.cpp
    # What a gold knob's push and a mod button's press do, over the song's records. See `services/knob_push.h`.
    services/knob_push.cpp
    # How a live engine drawing paces its repaints. See `services/engine_pacing.h`.
    services/engine_pacing.cpp
    # The instrument clip screen's minder buttons, for the keyboard and the clip scene. See `services/clip_controls.h`.
    services/clip_controls.cpp
    services/clip_launch.cpp
    # A clip drawn as one row from its notes, for the session's rows and the clip screen's slides. See
    # `services/clip_composite.h`.
    services/clip_composite.cpp
    # RECORD's record-arming view; the arranger and the automation view's arranger context share one. See
    # `services/record_arming.h`.
    services/record_arming.cpp
    # The arrangement's play-cursor follow, one per shell. See `services/follow.h`.
    services/follow.cpp
    # Who holds what for note editing: presses, auditions, the selected row and which surface owns note edits.
    services/auditions.cpp
    services/note_edit_session.cpp
    # The note popup the note-editing scenes show a held value in. See services/note_readout.h.
    services/note_readout.cpp
    # The note and row param turns every note surface takes. See services/note_turns.h.
    services/note_turns.cpp
    # The tempo encoder's quantize gesture. See `services/quantize_gesture.h`.
    services/quantize_gesture.cpp
    services/track_ops.cpp
    # The presenters of the engines' outcomes. See services/load_save_presenter.h.
    services/load_save_presenter.cpp
    services/clip_transition.cpp
    services/edit_presenter.cpp
    services/song_readouts.cpp
    services/output_type_leds.cpp
    # The menu entry's pure decisions: a shortcut pad's press and the SHIFT overview. See `services/menu_entry.h`.
    services/menu_entry.cpp
    # The session view, a root scene. See `ui/scenes/session/session_scene.h`.
    session/session_scene.cpp
    session/present.cpp
    session/grid_gestures.cpp
    session/learn.cpp
    # The arranger, a root scene. See `ui/scenes/arranger/arranger_scene.h`.
    arranger/arranger_scene.cpp
    arranger/instance_gestures.cpp
    arranger/time_gestures.cpp
    arranger/track_gestures.cpp
    arranger/present.cpp
    # The keyboard view's layouts. See `ui/scenes/keyboard/layout.h`.
    keyboard/keyboard_scene.cpp
    keyboard/columns/value_columns.cpp
    keyboard/columns/chord_columns.cpp
    keyboard/columns/song_columns.cpp
    keyboard/columns/sidebar.cpp
    keyboard/layouts/basic.cpp
    keyboard/layouts/chords.cpp
    keyboard/layouts/velocity_drums.cpp
    # A patch source's short and full names, which the popup, the mod matrix and the push all show.
    services/source_names.cpp
    # The names the UI shows for the domain's values, as text ids: the params, the effects, the setting rows, the
    # error codes and the engine's notices. See `services/param_names.h`.
    services/param_names.cpp
    services/effect_names.cpp
    services/setting_names.cpp
    services/error_messages.cpp
    services/message_text.cpp
    # A sample's full-screen waveform on the main pads, for the marker editor, the slicer and the sample browser.
    services/waveform_paint.cpp
    # the transport-and-global half of legacy's `View`, plus the tail of
    # `Buttons::buttonAction` (`origin/main:src/deluge/hid/buttons.h`). Here for the same reason `mod_knobs.cpp` is. See
    # `services/global_controls.h`.
    services/global_controls.cpp
    # the MIDI-learn half of legacy's `View` -- the mode, the held thing, the learn
    # commit and the flash phase. Here for the same reason the other two services are: learning
    # writes the model. See `services/midi_learn.h`.
    services/midi_learn.cpp
    # the horizontal scroll and zoom every clip view shares -- the state and pure
    # arithmetic half of legacy's `TimelineView` -> `ClipNavigationTimelineView` -> `ClipView`
    # chain. Not a scene: a plain struct the root scenes own. See `timeline/timeline.h` for the
    # symbol-by-symbol split between this file, the scene, and the dropped `PadLEDs` (`origin/main:src/deluge/hid/led/pad_leds.h`) animation.
    timeline/timeline.cpp
    # the slicer -- state, render and the three encoder arms. NOT a root scene: legacy's
    # `Slicer` is a plain `UI` opened over the sample browser. See `slicing/slicer_scene.h`.
    slicing/slicer_scene.cpp
    slicing/present.cpp
    # the audio clip view -- render and navigation. The FIRST root scene in the tree
    # (`AudioClipView` -> `ClipView` -> `ClipNavigationTimelineView` -> `TimelineView : public
    # RootUI`), and therefore the first for which `Scene::is_root()` is true. See
    # `audio_clip/audio_clip_scene.h`.
    audio_clip/audio_clip_scene.cpp
    audio_clip/present.cpp
    # The instrument clip view, a root scene, and the words it pops up. See
    # `instrument_clip/instrument_clip_scene.h`.
    instrument_clip/edit_pads.cpp
    instrument_clip/instrument_clip_scene.cpp
    instrument_clip/note_editors.cpp
    instrument_clip/present.cpp
    instrument_clip/present_oled.cpp
    instrument_clip/rows.cpp
    instrument_clip/kit_rows.cpp
    instrument_clip/scale.cpp
    instrument_clip/navigation.cpp
    instrument_clip/clip_buttons.cpp
    instrument_clip/words.cpp
    # The automation view, a root scene. See `ui/scenes/automation/automation_scene.h`.
    automation/automation_scene.cpp
    automation/note_gestures.cpp
    automation/fold.cpp
    automation/fold_gestures.cpp
    automation/param_gestures.cpp
    automation/walk.cpp
    automation/arrangement.cpp
    automation/present_grid.cpp
    automation/present_ticks.cpp
    automation/present_oled.cpp
    performance/performance_gestures.cpp
    performance/performance_layout.cpp
    performance/performance_scene.cpp
    performance/present.cpp)
# src/deluge is the root the model's legacy headers resolve from; the layer rules, not this include path, keep the
# scenes off the rest of that tree.
target_include_directories(deluge_ui_scenes PUBLIC
    ${SHARED_INCLUDE}
    ${CMAKE_CURRENT_LIST_DIR}/../../../include
    ${CMAKE_CURRENT_LIST_DIR}/../../deluge
)
# deluge_ui_shell already brings deluge_ui_widgets_core/deluge_ui_widgets_oled/deluge_ui_widgets_grid/
# deluge_base_notify PUBLIC (src/ui/shell/CMakeLists.txt). deluge_ui_views_oled and deluge_ui_views_grid are what the
# scenes draw through. deluge_base_text and deluge_base_numeric: the number formatting and the division the menu pages
# and the scenes import.
# deluge_ui_l10n: the text ids and the locale in use, which the scenes import (deluge.ui.l10n). The name maps
# (services/param_names, effect_names, setting_names, error_messages, message_text) name the domain's values:
# deluge_project (the settings, the device paths, the owners), deluge_plugin_types (params, settings, plugin ids),
# deluge_effects (the effects' words and reverb presets), deluge_instruments_classic, deluge_host_chains and
# deluge_note_devices_arp (their params), deluge_host_params (the rows of the runtime's param collections). The
# classic instrument's glue headers import its render tier's modules; its PUBLIC link to the tier carries them.
# deluge_ui_scenes_bind: what a menu node edits, bound to the model's records and the engines' descriptors.
if(NOT TARGET deluge_ui_scenes_bind)
  add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/bind ${CMAKE_CURRENT_BINARY_DIR}/bind)
endif()
target_link_libraries(deluge_ui_scenes PUBLIC deluge_ui_shell deluge_ui_scenes_bind deluge_ui_views_waveform deluge_ui_views_oled
                                              deluge_ui_views_grid deluge_base deluge_base_text deluge_base_numeric
                                              deluge_ui_l10n deluge_project deluge_plugin_types
                                              deluge_effects deluge_instruments_classic
                                              deluge_host_chains deluge_host_params deluge_note_devices_arp)
target_compile_options(deluge_ui_scenes PRIVATE ${DELUGE_COMMON_COMPILE_OPTIONS})
# UI code, run at menu and input rate: built for size, as deluge_ui_scenes_bind is.
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/optimise_for_size.cmake)
deluge_optimise_target_for_size(deluge_ui_scenes)

include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/library_warnings.cmake)
deluge_library_warnings(deluge_ui_scenes)
