#include "ui/scenes/bind/dispatch.h"

#include "arp/params.h"

#include "effects/settings.h"
#include "gui/l10n/setting_names.h"
#include "gui/l10n/strings.h"
#include "host/chains/params.h"
#include "instruments/classic/params.h"
#include "instruments/classic/settings.h"
#include "plugin/types/param.h"
#include "plugin/types/plugin_id.h"
#include "plugin/types/setting.h"
#include "project/device_settings.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include "project/setting_group.h"
#include "project/song.h"
#include "ui/scenes/bind/chain_reader.h"
#include "ui/scenes/bind/device_reader.h"
#include "ui/scenes/bind/model_reader.h"
#include "ui/scenes/bind/param_display.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/write_sink.h"
#include "ui/scenes/bind/setting_context.h"
#include "ui/scenes/bind/slot_reader.h"
#include "ui/scenes/bind/target.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <tuple>
#include <variant>

namespace deluge::ui::scenes::bind {

namespace {

/// A choice list holds at most this many entries: the most choices any row has, plus a stale one.
constexpr size_t kMaxEntries = 32;

/// A row's held values, read from a sound's slot, a host chain, a model group's record or the device.
class Reader {
public:
	explicit Reader(SlotReader slot) : reader_{slot} {}
	explicit Reader(ChainReader chain) : reader_{chain} {}
	explicit Reader(ModelReader model) : reader_{model} {}
	explicit Reader(DeviceReader device) : reader_{device} {}
	[[nodiscard]] bool resolved() const {
		return std::visit([](const auto& reader) { return reader.resolved(); }, reader_);
	}
	[[nodiscard]] std::optional<int32_t> read(std::string_view path) const {
		return std::visit([path](const auto& reader) { return reader.read(path); }, reader_);
	}
	/// Valid while this object lives.
	[[nodiscard]] plugin::SettingReader reader() const {
		return std::visit([](const auto& reader) { return reader.reader(); }, reader_);
	}

private:
	std::variant<SlotReader, ChainReader, ModelReader, DeviceReader> reader_;
};

/// A target resolved against the song: its row, its reader, its context and whose name table names it.
struct Resolved {
	const plugin::SettingInfo* row;
	Reader reader;
	plugin::SettingContext context;
	l10n::NamesOwner names_owner;
};

/// A target on a model group's record (a MODEL target, or a SOUND target on an audio clip), resolved.
std::optional<Resolved> resolve_model(const Target& target, const project::Song& model, const Addresses& where,
                                      const Ports& ports) {
	const std::optional<project::SettingAddress> address = setting_address(target, where);
	if (!address) {
		return std::nullopt;
	}
	const std::string_view path = target.kind == Target::Kind::MODEL ? target.path : target.audio_clip_path;
	const plugin::SettingInfo* row = plugin::find_setting(project::table_of(address->group), path);
	if (row == nullptr) {
		return std::nullopt;
	}
	Reader reader{ModelReader{model, *address, ports}};
	if (!reader.resolved()) {
		return std::nullopt;
	}
	return Resolved{row, reader, setting_context(model, *address, where.instrument, *ports.audio), address->group};
}

/// A DEVICE target, resolved against the device port alone: no song is read, and the device's rows are shown for the
/// device itself (Owner DEVICE, Instrument NONE).
std::optional<Resolved> resolve_device(const Target& target, const Ports& ports) {
	if (ports.device == nullptr) {
		return std::nullopt;
	}
	const plugin::SettingInfo* row = plugin::find_setting(project::device_table(), target.path);
	if (row == nullptr) {
		return std::nullopt;
	}
	using Owner = plugin::SettingContext::Owner;
	using Instrument = plugin::SettingContext::Instrument;
	return Resolved{row,
	                Reader{DeviceReader{*ports.device}},
	                {.owner = Owner::Device, .instrument = Instrument::None},
	                project::SettingGroupId::DEVICE};
}

std::optional<Resolved> resolve(const Target& target, const project::Song* model, const Addresses& where,
                                const Ports& ports) {
	if ((target.shown_on == Target::ShownOn::ON_LANE && !where.lane)
	    || (target.shown_on == Target::ShownOn::OFF_LANE && where.lane)) {
		return std::nullopt; // a twin page on the other kind of root
	}
	if (target.on_device()) {
		return resolve_device(target, ports);
	}
	if (model == nullptr) {
		return std::nullopt;
	}
	if (target.kind == Target::Kind::MODEL || (target.kind == Target::Kind::SOUND && !where.slot)) {
		return resolve_model(target, *model, where, ports);
	}
	const bool effect = target.kind == Target::Kind::EFFECT;
	if (target.kind != Target::Kind::SOUND && !effect) {
		return std::nullopt;
	}
	// A sound's effects are rows of its own table, read and named as its other settings are; a host chain's are named
	// by the host chains' table.
	const plugin::SettingInfo* row =
	    plugin::find_setting(effect ? effects::kEffectSettings : instruments::classic::kSettings, target.path);
	if (row == nullptr) {
		return std::nullopt;
	}
	if (where.slot) {
		Reader reader{SlotReader{*model, *where.slot, *ports.sound}};
		if (!reader.resolved()) {
			return std::nullopt;
		}
		return Resolved{row, reader, setting_context(*model, *where.slot, *ports.sound, *ports.audio),
		                plugin::kDelugeInstrument};
	}
	if (effect && where.chain) {
		Reader reader{ChainReader{*model, *where.chain, *ports.tracks}};
		if (!reader.resolved()) {
			return std::nullopt;
		}
		return Resolved{row, reader, setting_context(*where.chain, where.chain_owner), plugin::kGlobalEffectable};
	}
	return std::nullopt;
}

/// A PARAM target resolved against the song: its address, its descriptor row, and its owner's rows for its
/// conditions.
struct ResolvedParam {
	project::ParamAddress address;
	const plugin::ParamInfo* info;
	Reader reader;
	plugin::SettingContext context;
};

/// The param table of @p table.
std::span<const plugin::ParamInfo> params_of(ParamTable table) {
	switch (table) {
	case ParamTable::SOUND:
		return instruments::classic::kParams;
	case ParamTable::CHAIN:
		return host::chains::kParams;
	case ParamTable::ARP:
		return arp::kParamInfos;
	}
	return {};
}

/// A param on an owner: its id and the table the id is in.
struct ParamOn {
	plugin::ParamId id;
	ParamTable table;
};

/// The param @p target names on the owner @p where names: its own on an owner of its table's kind (an arp's on any
/// owner), else the param of the same name in the owner's table, else in its arp's (a name the arp's table shares with
/// an owner's, such as the arp rate's), or nothing where neither has one.
std::optional<ParamOn> param_on(const Target& target, const Addresses& where) {
	const ParamTable owner = where.slot ? ParamTable::SOUND : ParamTable::CHAIN;
	if (owner == target.param_table || target.param_table == ParamTable::ARP) {
		return ParamOn{target.param, target.param_table};
	}
	const plugin::ParamInfo* named = plugin::find_param(params_of(target.param_table), target.param);
	if (named == nullptr) {
		return std::nullopt;
	}
	for (const ParamTable table : {owner, ParamTable::ARP}) {
		if (const plugin::ParamInfo* there = plugin::find_param(params_of(table), named->file_name)) {
			return ParamOn{there->id, table};
		}
	}
	return std::nullopt;
}

std::optional<ResolvedParam> resolve_param(const Target& target, const project::Song& model, const Addresses& where,
                                           const Ports& ports) {
	if ((target.shown_on == Target::ShownOn::ON_LANE && !where.lane)
	    || (target.shown_on == Target::ShownOn::OFF_LANE && where.lane)) {
		return std::nullopt;
	}
	const std::optional<project::ParamAddress> address = param_address(target, where);
	if (!address) {
		return std::nullopt;
	}
	if (where.slot) {
		const plugin::ParamInfo* info = plugin::find_param(
		    params_of(address->space == project::ParamSpace::ARP ? ParamTable::ARP : ParamTable::SOUND), address->id);
		Reader reader{SlotReader{model, *where.slot, *ports.sound}};
		if (info == nullptr || !reader.resolved()) {
			return std::nullopt;
		}
		return ResolvedParam{*address, info, reader, setting_context(model, *where.slot, *ports.sound, *ports.audio)};
	}
	const plugin::ParamInfo* info = plugin::find_param(
	    params_of(address->space == project::ParamSpace::ARP ? ParamTable::ARP : ParamTable::CHAIN), address->id);
	Reader reader{ChainReader{model, *where.chain, *ports.tracks}};
	if (info == nullptr || !reader.resolved()) {
		return std::nullopt;
	}
	return ResolvedParam{*address, info, reader, setting_context(*where.chain, where.chain_owner)};
}

/// Whether @p target's own conditions, beyond its row's, hold in @p context over @p reader.
bool target_conditions_hold(const Target& target, const plugin::SettingContext& context, plugin::SettingReader reader) {
	const auto holds = [&](std::span<const plugin::SettingCondition> conditions) {
		return plugin::conditions_hold(conditions, context, reader);
	};
	return holds(target.applies_when) && (target.applies_any.empty() || std::ranges::any_of(target.applies_any, holds));
}

/// Whether @p resolved's param shows: its conditions hold over its owner's rows, and its partner, if any, applies.
bool param_applies(const Target& target, const ResolvedParam& resolved, const project::Song& model,
                   const Addresses& where, const Ports& ports) {
	if (!target_conditions_hold(target, resolved.context, resolved.reader.reader())) {
		return false;
	}
	if (target.shown_with == nullptr) {
		return true;
	}
	const std::optional<View> partner = view(*target.shown_with, &model, where, ports);
	return partner.has_value() && partner->applies;
}

/// A CHOICE row's listed entries: the menu values whose choice applies, in menu order, with the stored one inserted
/// where it falls when it does not apply.
struct Entries {
	std::array<int32_t, kMaxEntries> menu{}; ///< each entry's menu value in the descriptor's menu space
	size_t count{0};
	std::optional<size_t> stale; ///< the stored choice's entry, when it no longer applies
	size_t current{0};           ///< the stored choice's entry
};

Entries entries_of(const Resolved& resolved, int32_t stored) {
	const plugin::SettingInfo& row = *resolved.row;
	const plugin::SettingReader reader = resolved.reader.reader();
	const int32_t stored_menu = plugin::to_menu(row, stored);
	const auto [least, greatest] = plugin::menu_range(row);
	Entries entries;
	bool placed = false;
	for (int32_t menu = least; menu <= greatest && entries.count < kMaxEntries; ++menu) {
		const auto choice = plugin::from_menu(row, menu);
		if (!choice) {
			continue;
		}
		const bool applies =
		    plugin::setting_choice_applies(row, resolved.context, reader, static_cast<size_t>(choice->first));
		if (menu == stored_menu) {
			entries.current = entries.count;
			placed = true;
			if (!applies) {
				entries.stale = entries.count;
			}
			entries.menu[entries.count++] = menu;
		}
		else if (applies) {
			entries.menu[entries.count++] = menu;
		}
	}
	if (!placed && entries.count < kMaxEntries) { // a stored value no menu value reaches
		entries.stale = entries.current = entries.count;
		entries.menu[entries.count++] = stored_menu;
	}
	return entries;
}

std::optional<int32_t> partner_stored(const Resolved& resolved) {
	const std::string_view partner = plugin::mapping_of(*resolved.row).partner_path();
	return partner.empty() ? std::optional<int32_t>{0} : resolved.reader.read(partner);
}

} // namespace

std::optional<project::SettingAddress> setting_address(const Target& target, const Addresses& where) {
	using project::SettingGroupId;
	if (target.kind == Target::Kind::SOUND) {
		if (where.slot || target.audio_clip_path.empty() || !where.clip
		    || where.instrument != plugin::SettingContext::Instrument::Audio) {
			return std::nullopt;
		}
		return project::SettingAddress{SettingGroupId::AUDIO_CLIP, *where.clip};
	}
	if (target.kind != Target::Kind::MODEL) {
		return std::nullopt;
	}
	const auto on = [&](SettingGroupId group, const auto& owner) -> std::optional<project::SettingAddress> {
		if (!owner) {
			return std::nullopt;
		}
		return project::SettingAddress{group, *owner};
	};
	switch (target.group) {
	case SettingGroupId::SONG:
		return project::SettingAddress{SettingGroupId::SONG, project::SongAddress{}};
	case SettingGroupId::TRACK:
	case SettingGroupId::INSTRUMENT_DEVICE:
	case SettingGroupId::AUDIO_INPUT:
		return on(target.group, where.track);
	case SettingGroupId::CLIP:
	case SettingGroupId::CLIP_VALUES:
	case SettingGroupId::AUDIO_CLIP:
		return on(target.group, where.clip);
	case SettingGroupId::CLIP_ARP:
		return where.lane ? on(SettingGroupId::LANE_ARP, where.lane) : on(SettingGroupId::CLIP_ARP, where.clip);
	case SettingGroupId::LANE:
	case SettingGroupId::LANE_ARP:
		return on(target.group, where.lane);
	case SettingGroupId::NOTE_ROW:
		return on(target.group, where.note_row);
	case SettingGroupId::SOUND_ROUTING:
		return where.lane ? on(target.group, where.lane) : on(target.group, where.track);
	case SettingGroupId::DEVICE:
		return project::SettingAddress{SettingGroupId::DEVICE, project::DeviceAddress{}};
	}
	return std::nullopt;
}

std::optional<project::OwnerKey> param_set(const Addresses& where) {
	using project::OwnerId;
	if (where.slot) {
		if (!where.clip) {
			return std::nullopt;
		}
		const OwnerId owner = where.slot->kind == project::SlotAddress::Kind::DRUM
		                          ? OwnerId::drum(where.slot->id)
		                          : OwnerId::instrument(where.slot->id);
		return project::OwnerKey{.owner = owner, .clip_id = where.clip->clip_id};
	}
	if (where.chain) {
		switch (where.chain_owner) {
		case ChainOwner::Song:
			return project::OwnerKey{.owner = OwnerId::song(), .clip_id = std::nullopt};
		case ChainOwner::Kit:
			return where.clip ? std::optional{project::OwnerKey{.owner = OwnerId::instrument(where.chain->id),
			                                                    .clip_id = where.clip->clip_id}}
			                  : std::nullopt;
		case ChainOwner::AudioTrack:
			return where.clip ? std::optional{project::OwnerKey{.owner = OwnerId::clip(where.clip->clip_id),
			                                                    .clip_id = std::nullopt}}
			                  : std::nullopt;
		}
		return std::nullopt;
	}
	if (where.track && where.clip) {
		return project::OwnerKey{.owner = OwnerId::instrument(where.track->output_id), .clip_id = where.clip->clip_id};
	}
	return std::nullopt;
}

std::optional<project::ParamAddress> param_address(const Target& target, const Addresses& where) {
	using project::OwnerId;
	if (target.kind != Target::Kind::PARAM && !(target.kind == Target::Kind::CABLE && where.slot)) {
		return std::nullopt;
	}
	const std::optional<ParamOn> on = param_on(target, where);
	if (!on) {
		return std::nullopt;
	}
	project::ParamAddress address{
	    .space = on->table == ParamTable::ARP ? project::ParamSpace::ARP : project::ParamSpace::ENGINE, .id = on->id};
	if (where.slot) {
		if (!where.clip) {
			return std::nullopt;
		}
		address.owner = where.slot->kind == project::SlotAddress::Kind::DRUM ? OwnerId::drum(where.slot->id)
		                                                                     : OwnerId::instrument(where.slot->id);
		address.clip_id = where.clip->clip_id;
		return address;
	}
	if (!where.chain) {
		return std::nullopt;
	}
	switch (where.chain_owner) {
	case ChainOwner::Kit:
		if (!where.clip) {
			return std::nullopt;
		}
		address.owner = OwnerId::instrument(where.chain->id);
		address.clip_id = where.clip->clip_id;
		return address;
	case ChainOwner::AudioTrack:
		if (!where.clip) {
			return std::nullopt;
		}
		address.owner = OwnerId::clip(where.clip->clip_id); // an audio clip holds its own params
		return address;
	case ChainOwner::Song:
		address.owner = OwnerId::song();
		return address;
	}
	return std::nullopt;
}

namespace {

std::optional<View> view_of(const Target& target, const project::Song* model, const Addresses& where,
                            const Ports& ports) {
	if (target.kind == Target::Kind::PARAM) {
		const std::optional<ResolvedParam> resolved =
		    model != nullptr ? resolve_param(target, *model, where, ports) : std::nullopt;
		if (!resolved) {
			return std::nullopt;
		}
		// Where the runtime holds the param, the value it plays; where it does not (an owner not yet in the song the
		// engine runs), the value a new owner starts with. Where it shows is the owner's rows' either way.
		const int32_t playing = ports.controls->param_value(resolved->address).value_or(resolved->info->default_value);
		View shown{.applies = param_applies(target, *resolved, *model, where, ports),
		           .value = menu_of(resolved->info->mapping, playing)};
		std::tie(shown.least, shown.greatest) = menu_range(resolved->info->mapping);
		return shown;
	}
	const std::optional<Resolved> resolved = resolve(target, model, where, ports);
	if (!resolved) {
		return std::nullopt;
	}
	const plugin::SettingInfo& row = *resolved->row;
	const std::optional<int32_t> stored = resolved->reader.read(row.path);
	const std::optional<int32_t> partner = partner_stored(*resolved);
	if (!stored || !partner) {
		return std::nullopt;
	}
	View shown{.applies = plugin::setting_applies(row, resolved->context, resolved->reader.reader())
	                      && target_conditions_hold(target, resolved->context, resolved->reader.reader())};
	if (row.kind == plugin::SettingKind::Choice) {
		const Entries entries = entries_of(*resolved, *stored);
		shown.value = static_cast<int32_t>(entries.current);
		shown.greatest = static_cast<int32_t>(entries.count) - 1;
		if (entries.stale) {
			shown.stale = static_cast<int32_t>(*entries.stale);
		}
		return shown;
	}
	shown.value = plugin::to_menu(row, *stored, *partner);
	std::tie(shown.least, shown.greatest) = plugin::menu_range(row);
	return shown;
}

/// @brief Choice @p index's short spelling in @p names, or `EMPTY_STRING` when the setting has none.
l10n::String short_choice(const l10n::SettingNames& names, size_t index) {
	return index < names.short_choices.size() ? names.short_choices[index] : l10n::String::EMPTY_STRING;
}

size_t choice_names_of(const Target& target, const project::Song* model, const Addresses& where, const Ports& ports,
                       std::span<ChoiceName> out) {
	const std::optional<Resolved> resolved = resolve(target, model, where, ports);
	if (!resolved) {
		return 0;
	}
	// The names as the menu shows the row in its context: with no input plugged in, one input entry named "Input".
	// By the row's own path: a sound setting on an audio clip is named as the clip's row.
	const l10n::SettingNames* names =
	    l10n::setting_names(resolved->names_owner, resolved->row->path, resolved->context);
	if (names == nullptr) {
		return 0;
	}
	if (resolved->row->kind != plugin::SettingKind::Choice) {
		// A BOOL or INTEGER row a menu lists: the table names each menu value of its range, in order.
		const auto [least, greatest] = plugin::menu_range(*resolved->row);
		size_t written = 0;
		for (int32_t menu = least; menu <= greatest && written < out.size(); ++menu) {
			const auto index = static_cast<size_t>(menu - least);
			if (index >= names->choices.size()) {
				break;
			}
			out[written++] = {.name = names->choices[index], .short_name = short_choice(*names, index)};
		}
		return written;
	}
	const std::optional<int32_t> stored = resolved->reader.read(resolved->row->path);
	if (!stored) {
		return 0;
	}
	const Entries entries = entries_of(*resolved, *stored);
	size_t written = 0;
	for (size_t entry = 0; entry < entries.count && written < out.size(); ++entry) {
		const auto choice = plugin::from_menu(*resolved->row, entries.menu[entry]);
		const auto index = choice ? static_cast<size_t>(choice->first) : static_cast<size_t>(*stored);
		out[written++] = {.name = index < names->choices.size() ? names->choices[index] : l10n::String::EMPTY_STRING,
		                  .short_name = short_choice(*names, index),
		                  .unavailable = entries.stale == entry};
	}
	return written;
}

std::optional<WriteRequest> request_of(const Target& target, const project::Song* model, const Addresses& where,
                                       const Ports& ports, int32_t menu) {
	if (target.kind == Target::Kind::PARAM) {
		const std::optional<ResolvedParam> resolved =
		    model != nullptr ? resolve_param(target, *model, where, ports) : std::nullopt;
		if (!resolved) {
			return std::nullopt;
		}
		const auto [least, greatest] = menu_range(resolved->info->mapping);
		if (menu < least || menu > greatest) {
			return std::nullopt;
		}
		return WriteRequest{.target = target,
		                    .where = where,
		                    .menu_value = menu,
		                    .param_value = stored_of(resolved->info->mapping, menu)};
	}
	const std::optional<Resolved> resolved = resolve(target, model, where, ports);
	if (!resolved) {
		return std::nullopt;
	}
	const plugin::SettingInfo& row = *resolved->row;
	if (row.kind == plugin::SettingKind::Choice) {
		const std::optional<int32_t> stored = resolved->reader.read(row.path);
		if (!stored) {
			return std::nullopt;
		}
		const Entries entries = entries_of(*resolved, *stored);
		if (menu < 0 || static_cast<size_t>(menu) >= entries.count || entries.stale == static_cast<size_t>(menu)) {
			return std::nullopt;
		}
		return WriteRequest{.target = target, .where = where, .menu_value = entries.menu[static_cast<size_t>(menu)]};
	}
	const auto [least, greatest] = plugin::menu_range(row);
	if (menu < least || menu > greatest) {
		return std::nullopt;
	}
	return WriteRequest{.target = target, .where = where, .menu_value = menu};
}

/// The rows a target of @p target's kind and group is a row of: none for a param or a cable, which name no row.
std::span<const plugin::SettingInfo> rows_named_by(const Target& target) {
	switch (target.kind) {
	case Target::Kind::MODEL:
		return project::table_of(target.group);
	case Target::Kind::SOUND:
		return instruments::classic::kSettings;
	case Target::Kind::EFFECT:
		return effects::kEffectSettings;
	case Target::Kind::NONE:
	case Target::Kind::PARAM:
	case Target::Kind::CABLE:
		break;
	}
	return {};
}

} // namespace

std::optional<Target> concrete(const Target& target, const Addresses& where) {
	if (!target.source_indexed) {
		return target;
	}
	if (!where.source_index) {
		return std::nullopt;
	}
	const size_t index = *where.source_index;
	for (const plugin::SettingInfo& row : rows_named_by(target)) {
		if (plugin::index_in(target.path, row.path) == index) {
			Target named = target;
			named.path = row.path;
			named.source_indexed = false;
			return named;
		}
	}
	return std::nullopt;
}

std::optional<View> view(const Target& target, const project::Song* model, const Addresses& where, const Ports& ports) {
	const std::optional<Target> named = concrete(target, where);
	return named ? view_of(*named, model, where, ports) : std::nullopt;
}

size_t choice_names(const Target& target, const project::Song* model, const Addresses& where, const Ports& ports,
                    std::span<ChoiceName> out) {
	const std::optional<Target> named = concrete(target, where);
	return named ? choice_names_of(*named, model, where, ports, out) : 0;
}

std::optional<WriteRequest> request_for(const Target& target, const project::Song* model, const Addresses& where,
                                        const Ports& ports, int32_t menu) {
	const std::optional<Target> named = concrete(target, where);
	return named ? request_of(*named, model, where, ports, menu) : std::nullopt;
}

} // namespace deluge::ui::scenes::bind
