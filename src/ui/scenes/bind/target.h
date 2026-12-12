#pragma once

/// @file
/// @brief What a menu node edits and where: a target named by the engines' descriptors, and the addresses it
/// resolves against, never an engine object.

#include "plugin/types/param.h"
#include "plugin/types/setting.h"
#include "project/clip_address.h"
#include "project/fx_chain.h"
#include "project/instrument_slot.h"
#include "project/note_address.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include "project/setting_group.h"
#include "ui/controls/knob_focus.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace deluge::ui::scenes::bind {

/// @brief Whose table a PARAM target's id is in: a sound's (the Deluge instrument's), a chain's (the global
///        effectable's), or the arp's (arp/params.h), on whichever owner holds the arp. The tables number their params
///        apart, so an id means a param only with its table.
enum class ParamTable : uint8_t {
	SOUND,
	CHAIN,
	ARP,
};

/// @brief What a node edits. A node with a target takes its value, range, choices, names and applicability from the
/// target's descriptor and record.
struct Target {
	enum class Kind : uint8_t {
		NONE,   ///< no target: the node binds through its own hooks
		SOUND,  ///< a row of instruments::classic::kSettings, on the sound at Addresses::slot
		EFFECT, ///< a row of effects::kEffectSettings, on the sound at Addresses::slot, else the chain at
		        ///< Addresses::chain
		MODEL,  ///< a row of project::table_of(group), on the owner the Addresses name for that group; a DEVICE row
		        ///< on the device itself, through Ports::device
		PARAM,  ///< a param of the owner's engine (the sound at Addresses::slot, else the chain's owner), by id
		CABLE,  ///< a patch cable of the sound at Addresses::slot, by its depth id in @ref param
	};
	/// Which roots a node shows on beyond its row's applicability: a page legacy keeps a twin of for kit rows (its
	/// note mode) shows on its own kind of root, as legacy lays them out.
	enum class ShownOn : uint8_t {
		ANY,
		ON_LANE,  ///< only where the menu edits a kit lane
		OFF_LANE, ///< only where it does not
	};
	/// A fact a drum must also hold to take a kit-wide write, beyond its row's conditions.
	enum class FanOutFact : uint8_t {
		NONE,
		NOTE_TAILS, ///< a sound drum takes it only where it can hold note tails (controls::Facts::allows_note_tails)
	};
	Kind kind{Kind::NONE};
	/// The row's path, e.g. "osc1/type"; with @ref source_indexed, a pattern for one row per output, e.g.
	/// "cv/*/transpose".
	std::string_view path;
	/// Whether @ref path holds one `*` segment for the output the menu edits: the dispatch fills it with
	/// Addresses::source_index and resolves the row of that path in the table @ref kind and @ref group name. A path
	/// with no `*`, addresses that name no output, or an index the table has no row at resolve to nothing, as any
	/// unresolved target does.
	bool source_indexed{false};
	/// Whether a write with affect-entire held on a kit reaches the kit's sound drums. False for the settings legacy
	/// edits on the selected drum alone (an oscillator's type, a retrigger phase).
	bool whole_kit{true};
	/// Which sound drums such a write reaches: those where every condition holds, read in each drum's own context, as
	/// legacy's affect-entire loop tests each drum. Empty for every sound drum: a drum whose Edit then refuses the
	/// value is left as it was.
	std::span<const plugin::SettingCondition> fan_out_when{};
	/// MODEL only: whose records the row is of. CLIP_ARP resolves to the lane's LANE_ARP where Addresses::lane is set,
	/// as a kit row's menu edits its lane's arp and every other menu its clip's.
	project::SettingGroupId group{project::SettingGroupId::SONG};
	/// SOUND only: the AUDIO_CLIP row an audio clip has for the same setting (its voice priority, its pitch and speed),
	/// which the target edits where the Addresses name an audio clip and no sound. Empty where an audio clip has none.
	std::string_view audio_clip_path{};
	FanOutFact fan_out_fact{FanOutFact::NONE};
	ShownOn shown_on{ShownOn::ANY};
	/// PARAM only: the param, in the owner's engine's table (a sound's the Deluge instrument's, a chain's the global
	/// effectable's).
	plugin::ParamId param{};
	/// PARAM only: the table @ref param is in. On the other kind of owner the target names that table's param of the
	/// same name, and nothing where it has none.
	ParamTable param_table{ParamTable::SOUND};
	/// Where the node shows beyond its row's own conditions (a PARAM target has none of its own): conditions over the
	/// owner's setting rows (a sound's synth mode, an oscillator's type, a filter's mode, the mod FX type), all of
	/// which hold.
	std::span<const plugin::SettingCondition> applies_when{};
	/// Beyond applies_when: alternatives, every condition of one of which holds; none for no alternatives.
	std::span<const std::span<const plugin::SettingCondition>> applies_any{};
	/// PARAM only: a target the param shows only where it applies, for a condition another owner holds (the arp's
	/// mode, on the clip's or lane's arp record).
	const Target* shown_with{nullptr};

	[[nodiscard]] constexpr bool valid() const { return kind != Kind::NONE; }
	/// @brief Whether the target is a row of the device's own settings, which the device port holds and no song does.
	/// @return True for a MODEL target of the DEVICE group.
	[[nodiscard]] constexpr bool on_device() const {
		return kind == Kind::MODEL && group == project::SettingGroupId::DEVICE;
	}
	/// Equal when they name the same row the same way: the same fan-out rule, by identity.
	constexpr bool operator==(const Target& other) const {
		return kind == other.kind && path == other.path && source_indexed == other.source_indexed
		       && whole_kit == other.whole_kit && fan_out_when.data() == other.fan_out_when.data()
		       && fan_out_when.size() == other.fan_out_when.size() && group == other.group
		       && audio_clip_path == other.audio_clip_path && fan_out_fact == other.fan_out_fact
		       && shown_on == other.shown_on && param == other.param && applies_when.data() == other.applies_when.data()
		       && applies_when.size() == other.applies_when.size() && applies_any.data() == other.applies_any.data()
		       && applies_any.size() == other.applies_any.size() && shown_with == other.shown_with;
	}
};

using ui::controls::ChainOwner;

/// @brief Where the menu edits: addresses into the model.
struct Addresses {
	std::optional<project::SlotAddress> slot; ///< the sound edited
	std::optional<project::ChainAddress>
	    chain; ///< the chain edited when no sound is: a kit's, an audio track's, the master's
	ChainOwner chain_owner{ChainOwner::Song};        ///< which kind of output holds chain
	std::optional<uint32_t> kit_output;              ///< the kit whose drums an affect-entire write fans out over
	bool affect_entire{false};                       ///< affect-entire is held on a kit
	std::optional<project::ClipAddress> clip;        ///< the clip edited: its values, arp, direction or audio
	std::optional<project::TrackAddress> track;      ///< the track edited: its device or audio input
	std::optional<project::LaneAddress> lane;        ///< the kit lane edited: its arp
	std::optional<project::NoteRowAddress> note_row; ///< the note row edited: a kit row's bend range
	/// What plays the track or clip, which the model does not hold: the host's root knows it.
	plugin::SettingContext::Instrument instrument{plugin::SettingContext::Instrument::None};
	/// The output a source-indexed target's `*` names: the menu's selector's choice (`MenuContext::source_index`); none
	/// resolves a source-indexed target to nothing.
	std::optional<uint8_t> source_index{};
	bool operator==(const Addresses&) const = default;
};

/// @brief The group and owner @p target edits at @p where: a MODEL target's group on the owner its group takes (a
/// CLIP_ARP target on a lane, its LANE_ARP; a DEVICE target on the device, whatever @p where names), or a SOUND
/// target's audio clip row where @p where names an audio clip and no sound.
/// @param target What a node edits.
/// @param where  Where the menu edits.
/// @return The address, or nullopt where @p where names no such owner or @p target edits no model group.
[[nodiscard]] std::optional<project::SettingAddress> setting_address(const Target& target, const Addresses& where);

/// @brief The param @p target edits at @p where: on the sound at the slot (a synth's INSTRUMENT, a sound drum's DRUM,
/// with the clip), else on the chain's owner (a kit's INSTRUMENT with the clip, an audio track's CLIP, the SONG).
/// @param target A PARAM target.
/// @param where  Where the menu edits.
/// @return The address, or nullopt for another kind of target or where @p where names no such owner.
[[nodiscard]] std::optional<project::ParamAddress> param_address(const Target& target, const Addresses& where);

/// @brief The param set the menu at @p where edits, as Reset Param Values resets it: the sound's at the slot (with the
/// clip), else the chain owner's (a kit's with the clip, an audio clip's own, the song's), else the track's in the clip
/// (a MIDI or CV track).
/// @return The set, or nullopt where @p where names none.
[[nodiscard]] std::optional<project::OwnerKey> param_set(const Addresses& where);

} // namespace deluge::ui::scenes::bind
