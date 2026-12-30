#pragma once

/// @brief The menu groups as data: legacy's `HorizontalMenuGroup`s (`origin/main:src/deluge/gui/ui/menus.cpp`), each a
///        run of member pages paged as one (`Node::is_group`), and the member pages the groups use that no tree lists.
///
// clang-format off
/// | node | legacy global | members |
/// |---|---|---|
/// | `arp_group` | `arpMenuGroup` | basic, pattern |
/// | `arp_group_kit` | `arpMenuGroupKit` | basic (kit), pattern |
/// | `arp_group_midi` | `arpMenuGroupMIDIOrCV` | basic (MIDI/CV), pattern |
/// | `voice_group` | `voiceMenuGroup` | unison, voice without unison |
/// | `env_group` | `envMenuGroup` | env 1-4 |
/// | `lfo_group` | `lfoMenuGroup` | LFO 1-4 |
/// | `reverb_group` | `reverbMenuGroup` | reverb without sidechain, reverb sidechain |
/// | `filters_group` | `filtersMenuGroup` | LPF, HPF, filter route |
/// | `global_filters_group` | `globalFiltersMenuGroup` | global LPF, global HPF, filter route |
/// | `global_reverb_group` | `globalReverbMenuGroup` | global reverb without sidechain, reverb sidechain |
/// | `source_group` | `sourceMenuGroup` | osc 1, osc 2, modulator 1, modulator 2, mixer |
// clang-format on

#include "ui/scenes/menu/node.h"
#include "ui/scenes/menu/nodes/detail.h"
#include "ui/scenes/menu/nodes/roots.h"
#include "ui/scenes/menu/nodes/sound_arp.h"
#include "ui/scenes/menu/nodes/sound_env.h"
#include "ui/scenes/menu/nodes/sound_filters.h"
#include "ui/scenes/menu/nodes/sound_fx.h"
#include "ui/scenes/menu/nodes/sound_lfo.h"
#include "ui/scenes/menu/nodes/sound_osc.h"
#include "ui/scenes/menu/nodes/sound_unison.h"
#include "ui/scenes/menu/nodes/sound_voice.h"

import deluge.ui.l10n.id;

namespace deluge::ui::scenes::menu::nodes {

// --- Member pages no tree lists --------------------------------------------------------------

/// `voiceMenuWithoutUnison` (`origin/main:src/deluge/gui/ui/menus.cpp`): the voice page without its unison column,
/// FIXED.
inline constexpr const Node* kVoiceWithoutUnisonChildren[] = {&voice_priority, &polyphony, &voice_count, &portamento};
inline constexpr Node voice_without_unison =
    with_fixed_columns(submenu(sid(deluge::ui::l10n::TextId::Voice), kVoiceWithoutUnisonChildren, Layout::Horizontal));

/// `reverbMenuWithoutSidechain` (`origin/main:src/deluge/gui/ui/menus.cpp`).
inline constexpr const Node* kReverbWithoutSidechainChildren[] = {&reverb_amount, &reverb_room_size, &reverb_damping,
                                                                  &reverb_width,  &reverb_model,     &reverb_pan,
                                                                  &reverb_hpf,    &reverb_lpf};
inline constexpr Node reverb_without_sidechain =
    submenu(sid(deluge::ui::l10n::TextId::Reverb), kReverbWithoutSidechainChildren, Layout::Horizontal);

/// `globalReverbMenuWithoutSidechain` (`origin/main:src/deluge/gui/ui/menus.cpp`).
inline constexpr const Node* kGlobalReverbWithoutSidechainChildren[] = {
    &global_reverb_amount, &reverb_room_size, &reverb_damping, &reverb_width,
    &reverb_model,         &reverb_pan,       &reverb_hpf,     &reverb_lpf};
inline constexpr Node global_reverb_without_sidechain =
    submenu(sid(deluge::ui::l10n::TextId::Reverb), kGlobalReverbWithoutSidechainChildren, Layout::Horizontal);

/// `routingHorizontal` (`origin/main:src/deluge/gui/ui/menus.cpp`): the filter route on a page of its own.
inline constexpr const Node* kFilterRoutingPageChildren[] = {&filter_routing};
inline constexpr Node filter_routing_page =
    submenu(sid(deluge::ui::l10n::TextId::FilterRoute), kFilterRoutingPageChildren, Layout::Horizontal);

// --- The groups ------------------------------------------------------------------------------

inline constexpr const Node* kArpGroupMembers[] = {&arp_basic, &arp_pattern};
inline constexpr Node arp_group = group(sid(deluge::ui::l10n::TextId::Arpeggiator), kArpGroupMembers);
inline constexpr const Node* kArpGroupKitMembers[] = {&arp_basic_kit, &arp_pattern};
inline constexpr Node arp_group_kit = group(sid(deluge::ui::l10n::TextId::Arpeggiator), kArpGroupKitMembers);
inline constexpr const Node* kArpGroupMidiMembers[] = {&arp_basic_midi, &arp_pattern};
inline constexpr Node arp_group_midi = group(sid(deluge::ui::l10n::TextId::Arpeggiator), kArpGroupMidiMembers);

inline constexpr const Node* kVoiceGroupMembers[] = {&unison, &voice_without_unison};
inline constexpr Node voice_group = group(sid(deluge::ui::l10n::TextId::Voice), kVoiceGroupMembers);

inline constexpr const Node* kEnvGroupMembers[] = {&env1, &env2, &env3, &env4};
inline constexpr Node env_group = group(sid(deluge::ui::l10n::TextId::EnvelopeMenuTitle), kEnvGroupMembers);

inline constexpr const Node* kLfoGroupMembers[] = {&lfo1, &lfo2, &lfo3, &lfo4};
inline constexpr Node lfo_group = group(sid(deluge::ui::l10n::TextId::Lfo1), kLfoGroupMembers);

inline constexpr const Node* kReverbGroupMembers[] = {&reverb_without_sidechain, &reverb_sidechain};
inline constexpr Node reverb_group = group(sid(deluge::ui::l10n::TextId::Reverb), kReverbGroupMembers);

inline constexpr const Node* kFiltersGroupMembers[] = {&lpf, &hpf, &filter_routing_page};
inline constexpr Node filters_group = group(sid(deluge::ui::l10n::TextId::Filters), kFiltersGroupMembers);

inline constexpr const Node* kGlobalFiltersGroupMembers[] = {&global_lpf, &global_hpf, &filter_routing_page};
inline constexpr Node global_filters_group = group(sid(deluge::ui::l10n::TextId::Filters), kGlobalFiltersGroupMembers);

inline constexpr const Node* kGlobalReverbGroupMembers[] = {&global_reverb_without_sidechain, &reverb_sidechain};
inline constexpr Node global_reverb_group = group(sid(deluge::ui::l10n::TextId::Reverb), kGlobalReverbGroupMembers);

inline constexpr const Node* kSourceGroupMembers[] = {&source0, &source1, &modulator0, &modulator1, &osc_mixer};
inline constexpr Node source_group = group(sid(deluge::ui::l10n::TextId::Oscillator1), kSourceGroupMembers);

/// @brief Every group, for the node-id walk and the tree validation: no submenu lists a group, the chains reach them.
inline constexpr const Node* kAllGroups[] = {
    &arp_group,    &arp_group_kit, &arp_group_midi,       &voice_group,         &env_group,    &lfo_group,
    &reverb_group, &filters_group, &global_filters_group, &global_reverb_group, &source_group,
};

} // namespace deluge::ui::scenes::menu::nodes
