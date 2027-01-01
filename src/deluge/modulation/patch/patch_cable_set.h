/*
 * Copyright © 2016-2023 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once
#include "definitions_cxx.hpp"
#include "modulation/params/param_collection.h"
#include "modulation/patch/patch_cable.h"
#include "modulation/warble_compat.h"
#include <algorithm>
#include <array>
#include <optional>

class Song;
struct PatchCablePresetValues;
class ModelStackWithParamCollection;
class ParamManager;
class ModelStackWithThreeMainThings;
class LearnedMIDI;
class MIDICable;

struct CableGroup {
	uint8_t first;
	uint8_t end;
};

struct Destination {
	ParamDescriptor destinationParamDescriptor;
	uint32_t sources;
	uint8_t firstCable;
	uint8_t endCable;
};

/// What rendering needs of a cable besides its strength, packed so that eight cables share a cache line.
struct CableRoute {
	PatchSource source;
	SourceForm form;
	uint8_t rangeSlot;
	uint8_t unused;
};

/// For some params, we square the cable strength, to make it slope up more slowly at first, so we have access to small
/// effects as well as big
[[gnu::always_inline]] constexpr bool hasSquaredCableStrength(int32_t p) {
	namespace params = deluge::modulation::params;
	return (p >= params::LOCAL_PITCH_ADJUST && p <= params::LOCAL_MODULATOR_1_PITCH_ADJUST)
	       || p == params::GLOBAL_DELAY_RATE;
}

/// A cable's strength to a param hasSquaredCableStrength() is true of
[[gnu::always_inline]] inline int32_t squaredCableStrength(int32_t amount, int32_t p, PatchSource from) {
	int32_t output = (amount >> 15) * (amount >> 16);
	if (amount < 0) {
		output = -output;
	}
	if (p == deluge::modulation::params::LOCAL_PITCH_ADJUST) {
		// If patching to master pitch, adjust range so that, on max range, the velocity-editing steps correspond with
		// whole semitones. Otherwise, divide by square root of 2, which gives us 3 octaves of shifting rather than 4.
		output = multiply_32x32_rshift32_rounded(output, (from == PatchSource::VELOCITY) ? 1431655765 : 1518500250)
		         << 1;
	}
	return output;
}

class PatchCableSet;

// Destination tables reserved ahead for the patch cable sets an operation will add routes to or delete routes from,
// so rebuilding their patching can't fail midway for memory. While it lives, a reserved set rebuilds into one pair of
// full-size tables, which the reservation shortens to fit when it ends.
class PatchingReservation {
public:
	PatchingReservation();
	~PatchingReservation();
	PatchingReservation(const PatchingReservation&) = delete;
	PatchingReservation& operator=(const PatchingReservation&) = delete;
	PatchingReservation(PatchingReservation&&) = delete;
	PatchingReservation& operator=(PatchingReservation&&) = delete;
	// False without memory for the set's tables. A set an enclosing reservation holds needs nothing more.
	bool add(PatchCableSet* set);
	// As add(), for an operation which will create a route in the set: TOO_MANY_PATCH_CABLES if, with the routes
	// reserved already, it has no free cable slot, and INSUFFICIENT_RAM without the memory.
	Error addRoute(PatchCableSet* set);
	// As add(), for an operation which will delete a route from the set before those after it create theirs, giving
	// them its slot.
	bool removeRoute(PatchCableSet* set);
	// Distinguishes this reservation from earlier ones, e.g. for an operation which must count something once.
	[[nodiscard]] uint32_t serial() const { return serial_; }

private:
	friend class PatchCableSet;
	struct Entry {
		PatchCableSet* set;
		std::array<Destination*, 2> tables;
		bool installed;
		int32_t routes;
	};
	static Entry* find(const PatchCableSet* set);
	Entry* entries_{nullptr};
	int32_t count_{0};
	int32_t capacity_{0};
	PatchingReservation* previous_;
	uint32_t serial_;
	inline static PatchingReservation* active = nullptr;
	inline static uint32_t next_serial = 1;
};

class PatchCableSet final : public ParamCollection {
public:
	// A summary word past the cables' marks whether any cable patching can't use now keeps a curve, so the collection
	// counts as automated for edits of the clip's timeline, though only usable cables play.
	static constexpr int32_t kDormantCurvesWord = kNumUnsignedIntegersToRepPatchCables;
	static_assert(kDormantCurvesWord < kMaxNumUnsignedIntegerstoRepAllParams);
	PatchCableSet(ParamCollectionSummary* summary);
	~PatchCableSet() override;

	ClipParamValue* getClipValueStorage(int32_t paramId) override;
	using ParamCollection::getValueForControl;
	int32_t getValueForControl(int32_t paramId, ModelStackWithThreeMainThings const* modelStack) override;
	void bindPresetValues(const PatchCablePresetValues* values);
	void detachPresetSlot(const int32_t* slot);
	// False without memory, leaving no patching, or, if keepPatchingOnFailure, the patching as it was. A set a
	// PatchingReservation holds can't fail.
	bool setupPatching(ModelStackWithParamCollection const* modelStack, bool keepPatchingOnFailure = false);
	bool doesDestinationDescriptorHaveAnyCables(ParamDescriptor destinationParamDescriptor);
	uint8_t getPatchCableIndex(PatchSource from, ParamDescriptor destinationParamDescriptor,
	                           ModelStackWithParamCollection const* modelStack = nullptr,
	                           bool createIfNotFound = false);
	// False without memory to rebuild the patching, leaving the cable and the patching as they were.
	bool deletePatchCable(ModelStackWithParamCollection const* modelStack, uint8_t c);
	// Delete a route and recalculate patching to its destination, for undoing the route's creation.
	// False if the route is still there, without memory to rebuild the patching.
	bool deleteRoute(ModelStackWithParamCollection const* modelStack, int32_t paramId);
	bool patchCableIsUsable(uint8_t c, ModelStackWithThreeMainThings const* modelStack);
	int32_t getModifiedPatchCableAmount(int32_t c, int32_t p) const;
	// Bring the strengths and routes rendering uses up to date: one compare while no value has changed outside
	// playback.
	[[gnu::always_inline]] void resolveForRender() const {
		if (resolvedVersion_ != parameter_value_epoch) [[unlikely]] {
			refreshResolved();
		}
	}
	// The strength rendering uses. Call resolveForRender() first.
	[[gnu::always_inline]] [[nodiscard]] int32_t resolvedStrength(int32_t c) const {
#ifdef PARAMETER_RESOLVED_VERIFY
		parameterVerifyReads = parameterVerifyReads + 1;
		// A held ramp is left held, as in verifyRenderValue().
		if (patchCables[c].param.holdsRampIn(&resolvedStrengths_[c])) {
			parameterVerifyHeldReads = parameterVerifyHeldReads + 1;
		}
		else if (std::clamp(resolvedStrengths_[c], -PatchCable::kMaxStrength, PatchCable::kMaxStrength)
		         != patchCables[c].getValue()) {
			parameterVerifyMismatches = parameterVerifyMismatches + 1;
			parameterVerifyLastMismatch = 0xC0000000U | static_cast<uint32_t>(c);
		}
#endif
		return std::clamp(resolvedStrengths_[c], -PatchCable::kMaxStrength, PatchCable::kMaxStrength);
	}
	// Likewise the cable's route
	[[gnu::always_inline]] [[nodiscard]] CableRoute resolvedRoute(int32_t c) const {
#ifdef PARAMETER_RESOLVED_VERIFY
		CableRoute const& route = resolvedRoutes_[c];
		PatchCable const& cable = patchCables[c];
		if (route.source != cable.from || route.form != cable.sourceForm() || route.rangeSlot != cable.rangeSlot) {
			parameterVerifyMismatches = parameterVerifyMismatches + 1;
			parameterVerifyLastMismatch = 0x80000000U | static_cast<uint32_t>(c);
		}
#endif
		return resolvedRoutes_[c];
	}
	// Likewise, a bit per cable: whether it's PatchCable::isAdditiveUnipolar(), and whether another controls its depth
	[[nodiscard]] uint32_t resolvedAdditiveUnipolar() const { return resolvedAdditiveUnipolar_; }
	[[nodiscard]] uint32_t resolvedDepthControlled() const { return resolvedDepthControlled_; }
	[[nodiscard]] int32_t getStrengthForRender(int32_t c) const {
		resolveForRender();
		return resolvedStrength(c);
	}
	void removeAllPatchingToParam(ModelStackWithParamCollection* modelStack, uint8_t p);
	bool isSourcePatchedToSomething(PatchSource s);
	bool isSourcePatchedToSomethingManuallyCheckCables(PatchSource s);
	bool doesParamHaveSomethingPatchedToIt(int32_t p) const { return ((patchedParams_[p >> 5] >> (p & 31)) & 1) != 0; }

	void tickSamples(int32_t numSamples, ModelStackWithParamCollection* modelStack) override;
	void clipValueChanged(ModelStackWithAutoParam const* modelStack) override;
	int32_t* resolvedValueSlot(int32_t paramId) override;
	void tickTicks(int32_t numSamples, ModelStackWithParamCollection* modelStack) override {};
	void setPlayPos(uint32_t pos, ModelStackWithParamCollection* modelStack, bool reversed) override;
	void playbackHasEnded(ModelStackWithParamCollection* modelStack) override;
	void grabValuesFromPos(uint32_t pos, ModelStackWithParamCollection* modelStack) override;
	void generateRepeats(ModelStackWithParamCollection* modelStack, uint32_t oldLength, uint32_t newLength,
	                     bool shouldPingpong) override;
	void appendParamCollection(ModelStackWithParamCollection* modelStack,
	                           ModelStackWithParamCollection* otherModelStack, int32_t oldLength,
	                           int32_t reverseThisRepeatWithLength, bool pingpongingGenerally) override;
	void trimToLength(uint32_t newLength, ModelStackWithParamCollection* modelStack, Action* action,
	                  bool maySetupPatching) override;
	void shiftHorizontally(ModelStackWithParamCollection* modelStack, int32_t amount, int32_t effectiveLength) override;
	void processCurrentPos(ModelStackWithParamCollection* modelStack, int32_t ticksSkipped, bool reversed,
	                       bool didPingpong, bool mayInterpolate) override;
	void beenCloned(bool copyAutomation, int32_t reverseDirectionWithLength) override;
	ParamManagerForTimeline* getParamManager();

	void writePatchCablesToFile(Serializer& writer, bool writeAutomation);
	void readPatchCablesFromFile(Deserializer& reader, int32_t readAutomationUpToPos);
	/// Converts cables read as legacy unipolar ("unipolar", or aftertouch from before polarity was saved) to the
	/// current unipolar maths, so they sound the same. Call once the ParamManager has finished loading: it needs the
	/// destination params' values and automation. Only touches UNIPOLAR_LEGACY cables, so it's safe to call again.
	/// @param effectiveLength the loop length the automation wraps at
	void convertLegacyUnipolarCables(ParamManager& paramManager, int32_t effectiveLength);
	/// Whether a unipolar cable adds to param p, so it can rise above its knob: a param whose knob is at its minimum
	/// can still be heard. Counts every cable, usable or not and whatever its amount, so it can decide usability.
	/// Voices ask every render about whatever is turned off.
	[[nodiscard]] bool hasAdditiveUnipolarCableTo(int32_t p) const {
		resolveForRender();
		return ((resolvedAdditiveUnipolarParams_ >> p) & 1) != 0;
	}
	/// A legacy unipolar cable's amount to param p, converted, for a knob at knobValue (ignoring automation)
	static int32_t convertLegacyUnipolarAmount(int32_t p, int32_t amount, int32_t knobValue);
	/// Marks unipolar cables from firstCable on as legacy, for default cables whose amounts are in the old maths.
	void markUnipolarAsLegacy(int32_t firstCable);
	/// The amount of a cable from an old warble LFO, scaled so its effect is, and how far its destination's knob moves
	/// to make up for it. A unipolar cable to a destination without a knob is left as it was.
	static deluge::modulation::warble::Rescaled rescaledWarbleDepth(ParamDescriptor destination, Polarity polarity,
	                                                                int32_t amount, double scale);
	/// Scales the depth of every cable from source, an old warble LFO, moving the knobs its unipolar cables go to. A
	/// unipolar cable whose depth another controls is left as it was, as its centre moves with that depth.
	/// Call once, after convertLegacyUnipolarCables().
	/// @param effectiveLength the loop length the automation wraps at
	void scaleWarbleDepths(PatchSource source, double scale, ParamManager& paramManager, int32_t effectiveLength);
	void deleteAllAutomation(Action* action, ModelStackWithParamCollection* modelStack) override;
	void nudgeNonInterpolatingNodesAtPos(int32_t pos, int32_t offset, int32_t lengthBeforeLoop, Action* action,
	                                     ModelStackWithParamCollection* modelStack) override;

	void remotelySwapParamState(AutoParamState* state, ModelStackWithParamId* modelStack) override;
	AutoParam* getParam(ModelStackWithParamCollection const* modelStack, PatchSource s,
	                    ParamDescriptor destinationParamDescriptor, bool allowCreation = false);
	ModelStackWithAutoParam* getAutoParamFromId(ModelStackWithParamId* modelStack, bool allowCreation = false) override;
	static int32_t getParamId(ParamDescriptor destinationParamDescriptor, PatchSource s);

	AutoParam* getParam(int32_t paramId);

	void notifyParamValueModified(ModelStackWithAutoParam const* modelStack, int32_t oldValue, int32_t newValue,
	                              bool automationChanged, bool automatedBefore, bool automatedNow) override;
	void notifyPingpongOccurred(ModelStackWithParamCollection* modelStack) override;

	int32_t paramValueToKnobPos(int32_t paramValue, ModelStackWithAutoParam* modelStack) override;
	int32_t knobPosToParamValue(int32_t knobPos, ModelStackWithAutoParam* modelStack) override;
	bool isSourcePatchedToDestinationDescriptorVolumeInspecific(PatchSource s,
	                                                            ParamDescriptor destinationParamDescriptor);
	bool isAnySourcePatchedToParamVolumeInspecific(ParamDescriptor destinationParamDescriptor);
	void grabVelocityToLevelFromMIDIInput(LearnedMIDI* midiInput);
	void grabVelocityToLevelFromMIDICable(MIDICable& cable);
	PatchCable* getPatchCableFromVelocityToLevel();

	Destination* getDestinationForParam(int32_t p);

	deluge::modulation::params::Kind getParamKind() override { return deluge::modulation::params::Kind::PATCH_CABLE; }

	uint32_t sourcesPatchedToAnything[2]; // Only valid after setupPatching()
	// A bit for each param in destinations, not counting cables to another's depth. One bit per param, so the word
	// count follows kMaxNumUnsignedIntegerstoRepAllParams (the Keos params took kNumParams past 64 — bump that
	// constant whenever kNumParams crosses a multiple of 32, as for the other param bitsets).
	uint32_t patchedParams_[kMaxNumUnsignedIntegerstoRepAllParams] = {};

	uint8_t numUsablePatchCables; // Ahead of the cables, with what else is read every render
	uint8_t numPatchCables;

	Destination* destinations[2];

	PatchCable patchCables[kMaxNumPatchCables]; // TODO: store these in dynamic memory.

	bool shouldParamIndicateMiddleValue(ModelStackWithParamId const* modelStack) override { return true; };

	static void dissectParamId(uint32_t paramId, ParamDescriptor* destinationParamDescriptor, PatchSource* s);
	// Whether a route ID, e.g. one read from a file, names a source and destination patching can use.
	static bool isValidParamId(uint32_t paramId);
	// The polarity of the route, if the set has it.
	[[nodiscard]] std::optional<Polarity> routePolarity(int32_t paramId);

private:
	[[gnu::noinline]] void refreshResolved() const;
	// Unclamped cable strengths, refreshed whenever the value version moves; playback
	// loops keep the cables they advance up to date.
	mutable std::array<int32_t, kMaxNumPatchCables> resolvedStrengths_{};
	// What else rendering needs of each cable, refreshed along with the strengths.
	mutable std::array<CableRoute, kMaxNumPatchCables> resolvedRoutes_{};
	static_assert(kMaxNumPatchCables <= 32);
	mutable uint32_t resolvedAdditiveUnipolar_ = 0;
	mutable uint32_t resolvedDepthControlled_ = 0;
	mutable uint64_t resolvedAdditiveUnipolarParams_ = 0; // A bit for each param one goes to, not another's depth
	mutable uint32_t resolvedVersion_ = 0;
	uint32_t tickedBaselineEpoch_ = 0;
	const PatchCablePresetValues* presetValues_ = nullptr;
	void swapCables(int32_t c1, int32_t c2);
	void storeHeldRamps();
	void freeDestinationMemory(bool destructing);
	// Shortens tables a reservation held at full size to fit the destinations, freeing empty ones.
	void fitReservedDestinations();
	friend class PatchingReservation;
};
