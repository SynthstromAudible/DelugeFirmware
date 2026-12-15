/*
 * Copyright © 2017-2023 Synthstrom Audible Limited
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
#include "io/midi/midi_engine.h"
#include "modulation/midi/midi_param_vector.h"
#include "modulation/params/param_collection.h"

class Clip;
class ModelStackWithParamCollection;
class Serializer;
class Deserializer;

class MIDIParamCollection final : public ParamCollection {
public:
	MIDIParamCollection(ParamCollectionSummary* summary);
	~MIDIParamCollection() override;
	/// to avoid spamming midi we interpolate in ticks instead of in samples like internal synths. This is mostly
	/// unnoticeable but limits the amount of data sent
	void tickTicks(int32_t numSamples, ModelStackWithParamCollection* modelStack) override;

	void tickSamples(int32_t numSamples, ModelStackWithParamCollection* modelStack) override {};
	void setPlayPos(uint32_t pos, ModelStackWithParamCollection* modelStack, bool reversed) override;
	void playbackHasEnded(ModelStackWithParamCollection* modelStack) override {}
	void generateRepeats(ModelStackWithParamCollection* modelStack, uint32_t oldLength, uint32_t newLength,
	                     bool shouldPingpong) override;
	void appendParamCollection(ModelStackWithParamCollection* modelStack,
	                           ModelStackWithParamCollection* otherModelStack, int32_t oldLength,
	                           int32_t reverseThisRepeatWithLength, bool pingpongingGenerally) override;
	void trimToLength(uint32_t newLength, int32_t oldLength, ModelStackWithParamCollection* modelStack, Action* action,
	                  bool maySetupPatching) override;
	void shiftHorizontally(ModelStackWithParamCollection* modelStack, int32_t amount, int32_t effectiveLength) override;
	void processCurrentPos(ModelStackWithParamCollection* modelStack, int32_t ticksSkipped, bool reversed,
	                       bool didPingpong, bool mayInterpolate) override;
	void remotelySwapParamState(AutoParamState* state, ModelStackWithParamId* modelStack) override;
	// While one exists with silent set, a change to a clip not active on its output isn't transmitted.
	class InactiveClipsSilent {
	public:
		explicit InactiveClipsSilent(bool silence) : previous_(silent) { silent = previous_ || silence; }
		~InactiveClipsSilent() { silent = previous_; }
		InactiveClipsSilent(const InactiveClipsSilent&) = delete;
		InactiveClipsSilent& operator=(const InactiveClipsSilent&) = delete;

	private:
		friend class MIDIParamCollection;
		inline static bool silent = false;
		bool previous_;
	};
	void deleteAllAutomation(Action* action, ModelStackWithParamCollection* modelStack) override;
	Error makeInterpolatedCCsGoodAgain(int32_t clipLength);
	void grabValuesFromPos(uint32_t pos, ModelStackWithParamCollection* modelStack) override;
	void nudgeNonInterpolatingNodesAtPos(int32_t pos, int32_t offset, int32_t lengthBeforeLoop, Action* action,
	                                     ModelStackWithParamCollection* modelStack) override;
	ModelStackWithAutoParam* getAutoParamFromId(ModelStackWithParamId* modelStack, bool allowCreation = true) override;
	static int32_t autoparamValueToCC(int32_t newValue);
	// Reads a parameter of this collection's clip from its saved layers. Its current value stays its clip value, as a
	// song saved without layers loads it, rather than the curve's start. What an external synth last received is
	// unknown, so the first playback start after loading sends each automated CC's value, even an unchanged one.
	Error readLayeredParam(AutoParam& param, Deserializer& reader, int32_t readAutomationUpToPos);
	// Reads a parameter of this collection's clip saved in the format before layers. Its first playback after loading
	// sends it too.
	Error readLegacyParam(AutoParam& param, Deserializer& reader, int32_t readAutomationUpToPos);
	// Whether the next playback start sends each automated CC's value, as none has been sent since loading.
	[[nodiscard]] bool sendsEveryValueOnPlay() const { return unsent_since_load_; }

	void cloneFrom(ParamCollection* otherParamSet, bool copyAutomation);
	void beenCloned(bool copyAutomation, int32_t reverseDirectionWithLength) override;
	void sendMIDI(MIDISource source, int32_t channel, int32_t cc, int32_t newValue, int32_t midiOutputFilter);
	void notifyParamValueModified(ModelStackWithAutoParam const* modelStack, int32_t oldValue, int32_t newValue,
	                              bool automationChanged, bool automatedBefore, bool automatedNow) override;
	bool mayParamInterpolate(int32_t paramId) override;
	int32_t knobPosToParamValue(int32_t knobPos, ModelStackWithAutoParam* modelStack) override;
	void notifyPingpongOccurred(ModelStackWithParamCollection* modelStack) override;

	void writeToFile(Serializer& writer);
	int32_t moveAutomationToDifferentCC(int32_t oldCC, int32_t newCC, ModelStackWithParamCollection* modelStack);

	deluge::modulation::params::Kind getParamKind() override { return deluge::modulation::params::Kind::MIDI; }

	ClipParamValue* getClipValueStorage(int32_t cc) override;
	// Only the CC's own curve reads its clip value, and the collection holds no resolved render values.
	void clipValueChanged(ModelStackWithAutoParam const* modelStack) override;
	using ParamCollection::getValueForControl;
	int32_t getValueForControl(int32_t cc, ModelStackWithThreeMainThings const* modelStack) override;
	// Delete a CC's entry and any automation, for undoing the entry's creation.
	void deleteParam(int32_t cc);
	MIDIParamVector params;

private:
	void deleteAllParams(Action* action = NULL, bool deleteStorageToo = true);
	bool unsent_since_load_ = false;
	// While playback starts after a load: every value an automated CC takes is sent.
	bool sending_every_value_ = false;
	// Whether that start sent anything: one which can't, e.g. with the output muted, leaves them all to the next.
	bool sent_every_value_ = false;
};
