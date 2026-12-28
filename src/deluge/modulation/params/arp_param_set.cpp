#include "modulation/params/arp_param_set.h"
#include "definitions_cxx.hpp"
#include "modulation/params/param_set.h"
#include "plugin/types/param.h"
#include "processing/players/playing_value.h"

#include "memory/general_memory_allocator.h"
#include "memory/heaps.h"
#include "model/project_bridge/lane_target.h"
#include "project/param_layers.h"
#include "util/exceptions.h"

import std.compat;
import deluge.note_devices.arp.params;

ArpParamSet::ArpParamSet(ParamCollectionSummary* summary, deluge::note_devices::arp::params::Owner owner)
    : ParamSet(sizeof(ArpParamSet), summary), owner_(owner) {
	params = params_.data();
	numParams_ = static_cast<int32_t>(params_.size());
	topUintToRepParams = (numParams_ - 1) >> 5;
}

ArpParamSet::ArpParamSet(ArpParamSet const& other) : ParamSet(other), owner_(other.owner_), params_(other.params_) {
	params = params_.data();
}

Error ArpParamSet::clone(ParamCollection*& result, bool copy_automation, int32_t reverse_direction_with_length) const {
	void* mem = deluge::memory::alloc_external(sizeof(ArpParamSet), alignof(ArpParamSet));
	if (mem == nullptr) {
		return Error::INSUFFICIENT_RAM;
	}
	ArpParamSet* clone = nullptr;
	try {
		clone = new (mem) ArpParamSet(*this);
	} catch (deluge::exception&) {
		delugeDealloc(mem);
		return Error::INSUFFICIENT_RAM;
	}
	if (!copy_automation) {
		clone->stripAutomationKeeping(*this); // each lane keeps what this set plays
	}
	else if (reverse_direction_with_length != 0) {
		try {
			clone->flattenReverseAutomation(reverse_direction_with_length);
		} catch (deluge::exception&) {
			clone->~ArpParamSet();
			delugeDealloc(mem);
			return Error::INSUFFICIENT_RAM;
		}
	}
	result = clone;
	return Error::NONE;
}

void ArpParamSet::set_to_defaults() {
	for (std::size_t i = 0; i < deluge::note_devices::arp::params::kParamCount; ++i) {
		set_word(deluge::note_devices::arp::params::id_at(i),
		         deluge::note_devices::arp::params::default_value(owner_, deluge::note_devices::arp::params::id_at(i)));
	}
}

deluge::note_devices::arp::params::Values ArpParamSet::values() const {
	deluge::note_devices::arp::params::Values v;
	for (std::size_t i = 0; i < deluge::note_devices::arp::params::kParamCount; ++i) {
		v.words[i] = deluge::players::shownValue(*this, static_cast<int32_t>(i)); // what plays
	}
	return v;
}

int32_t ArpParamSet::word(deluge::plugin::ParamId id) const {
	return deluge::players::shownValue(*this, static_cast<int32_t>(id.value)); // what plays
}

void ArpParamSet::set_words(const deluge::note_devices::arp::params::Values& values) {
	for (std::size_t i = 0; i < deluge::note_devices::arp::params::kParamCount; ++i) {
		set_word(deluge::note_devices::arp::params::id_at(i), values.words[i]);
	}
}

void ArpParamSet::set_word(deluge::plugin::ParamId id, int32_t word) {
	// The arp's params have no baseline: their lanes hold their values
	params_[id.value].setBase(*docForParam(static_cast<int32_t>(id.value)), deluge::project::kUnownedBaseline, word);
}
