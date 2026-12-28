#pragma once

/// @file
/// @brief An arp's param set: its sixteen params (`note_devices::arp::params::kParams`), in its owner's ParamManager,
/// for any owner.

import deluge.note_devices.arp.params;
#include "definitions_cxx.hpp"
#include "modulation/automation/auto_param.h"
#include "modulation/params/param.h"
#include "modulation/params/param_collection.h"
#include "modulation/params/param_set.h"
#include "plugin/types/param.h"
#include "processing/players/set_kind.h"

import std.compat;

/// @brief The runtime store of one arp's params: a sound's, a kit's, a kit row's, or a MIDI or CV clip's. It sits in
///        its owner's ParamManager as the last main collection, so playback, undo, cloning and stealing carry it as
///        they carry the others. It lives in external memory: every MIDI and CV clip holds one.
class ArpParamSet final : public ParamSet {
public:
	/// @param summary Its slot's summary.
	/// @param owner   Who holds the arp; it decides the starting values (set_to_defaults).
	ArpParamSet(ParamCollectionSummary* summary, deluge::note_devices::arp::params::Owner owner);
	ArpParamSet(ArpParamSet const& other);
	Error clone(ParamCollection*& result, bool copy_automation,
	            int32_t reverse_direction_with_length = 0) const override;
	deluge::modulation::params::Kind getParamKind() const override { return deluge::modulation::params::Kind::Arp; }

	/// @brief An arp set (a sound's rate is the base of the matrix's arp-rate destination: model::onLaneChanged
	/// repatches
	///        it while the sound plays the clip).
	[[nodiscard]] deluge::players::SetKind kind() const override { return deluge::players::SetKind::ARP; }

	/// @brief Give every param its owner's starting word (`note_devices::arp::params::default_value`).
	void set_to_defaults();

	/// @brief The words the arp plays by now.
	[[nodiscard]] deluge::note_devices::arp::params::Values values() const;

	/// @brief The word of @p id now.
	[[nodiscard]] int32_t word(deluge::plugin::ParamId id) const;

	/// @brief Set @p id's base word, as a load or a setting write does (no automation recorded).
	void set_word(deluge::plugin::ParamId id, int32_t word);

	/// @brief Set every param's base word from @p values, as seeding an arp from its owner's loaded values does.
	void set_words(const deluge::note_devices::arp::params::Values& values);

	/// @brief Who holds the arp.
	[[nodiscard]] deluge::note_devices::arp::params::Owner owner() const { return owner_; }

private:
	deluge::note_devices::arp::params::Owner owner_;
	std::array<AutoParam, deluge::note_devices::arp::params::kParamCount> params_{};
};
