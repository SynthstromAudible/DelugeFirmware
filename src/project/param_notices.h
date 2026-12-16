#pragma once

#include "project/owner_key.h"
#include "project/owner_plugin.h"

#include <cstdint>
#include <optional>

namespace deluge::project {

/// @brief A param MIDI follow wrote: what the UI shows in its value popup.
struct FollowedWrite {
	/// The param written, as the popup names it.
	PluginParam param;
	/// Its knob position after the write, in the knobs' signed range (-64 to 64).
	int32_t knob_pos = 0;
};

/// @brief [interaction] Post the latest followed write, replacing any not yet taken. The caller raises
///        `Dirty::ParamAutomation` so the UI takes it. COOP-WRITE: one producer at a time, and the post and the take
///        never overlap, as cooperative scheduling serialises them; under preemption the copy could tear.
void post_followed_write(const FollowedWrite& write);

/// @brief [task] Take the latest followed write, once.
[[nodiscard]] std::optional<FollowedWrite> take_followed_write();

/// @brief What a param's played or automated change touched: the knobs' owner, the sound menu's owner, and whether the
///        knobs' mod levels move.
inline constexpr uint8_t kParamNoticeKnobs = 1;
inline constexpr uint8_t kParamNoticeSoundMenu = 2;
inline constexpr uint8_t kParamNoticeModLevels = 4;

/// @brief [any] A param of @p owner played or was automated: post what it touches, gathered until the UI takes them.
///        Render-tier safe: matches against the knobs' published owner (`edit_keep_alive().owner()`) and @p
///        sound_menu_owner, and sets bits in one atomic word.
/// @param owner The param's owner.
/// @param sound_menu_owner The owner the sound menu shows, if any.
/// @param update_mod_levels Whether the knobs' mod levels move with it.
/// @return Whether the change touched either owner.
bool post_param_automation(const OwnerKey& owner, const std::optional<OwnerKey>& sound_menu_owner,
                           bool update_mod_levels);

/// @brief [task] Take the posted bits (`kParamNotice*`), once; 0 when nothing was posted.
[[nodiscard]] uint8_t take_param_automation();

} // namespace deluge::project
