# Specs for the scenes' model-free parts: the menu's Node builders, id registry and validator over fake trees (menu/,
# against the fake shortcuts and bindings in menu/support), and view state and the peak retry (services/). The binding
# to the model has its own driver (bind/).
deluge_specs_driver(scenes_specs TREES host
  SOURCES ${DELUGE_REPO_ROOT}/src/ui/scenes/browser/naming.cpp
          ${DELUGE_REPO_ROOT}/src/ui/scenes/automation/fold.cpp
          ${DELUGE_REPO_ROOT}/src/ui/scenes/services/note_edit_session.cpp
          ${DELUGE_REPO_ROOT}/src/ui/scenes/services/note_readout.cpp
          ${DELUGE_REPO_ROOT}/src/ui/scenes/services/auditions.cpp
          ${DELUGE_REPO_ROOT}/src/ui/scenes/services/follow.cpp
          ${DELUGE_REPO_ROOT}/src/ui/scenes/services/load_save_presenter.cpp
          ${DELUGE_REPO_ROOT}/src/ui/scenes/services/edit_presenter.cpp
          ${DELUGE_REPO_ROOT}/src/ui/scenes/services/song_readouts.cpp
          ${DELUGE_REPO_ROOT}/src/ui/scenes/services/output_type_leds.cpp
          ${DELUGE_REPO_ROOT}/src/ui/scenes/services/engine_pacing.cpp
          # the name maps, which their text specs (services/*_texts_spec.cpp) check
          ${DELUGE_REPO_ROOT}/src/ui/scenes/services/param_names.cpp
          ${DELUGE_REPO_ROOT}/src/ui/scenes/services/effect_names.cpp
          ${DELUGE_REPO_ROOT}/src/ui/scenes/services/setting_names.cpp
          ${DELUGE_REPO_ROOT}/src/ui/scenes/services/error_messages.cpp
          ${DELUGE_REPO_ROOT}/src/ui/scenes/services/message_text.cpp
  # the name maps import deluge.ui.l10n and name the effects', the synth's, the instruments' and the chains' params
  LIBRARIES deluge_spec deluge_midi deluge_ui_views_waveform deluge_ui_widgets_grid deluge_project deluge_ui_l10n
            deluge_plugin_types deluge_effects deluge_instruments_classic_audio deluge_instruments_classic deluge_host_chains deluge_note_devices_arp)
