#include "CppUTest/TestHarness.h"
#include "mocks/attribute_io.h"
#include "mocks/memory.h"
#include "modulation/automation/auto_param_snapshot.h"
#include "modulation/midi/midi_param.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "storage/preset_save_values.h"
#include "storage/storage_manager.h"
#include <cstring>
#include <functional>
#include <string>
#include <utility>

namespace {
// Records what's written, and lets a test change parameters at a chosen point during the write, as playback and MIDI
// input may when writing services the SD card.
class ScriptedSerializer final : public Serializer {
public:
	std::string bytes;
	std::function<void(char const*)> on_name;
	std::function<void()> on_write;
	Error reported = Error::NONE;

	void writeAttribute(char const* name, int32_t number, bool /*onNewLine*/) override {
		named(name);
		bytes += std::string(" ") + name + "=" + std::to_string(number);
	}
	void writeAttribute(char const* name, char const* value, bool /*onNewLine*/) override {
		named(name);
		bytes += std::string(" ") + name + "=" + value;
	}
	void writeAttributeHex(char const* name, int32_t number, int32_t /*numChars*/, bool /*onNewLine*/) override {
		writeAttribute(name, number, false);
	}
	void writeAttributeHexBytes(char const* name, uint8_t* /*data*/, int32_t numBytes, bool /*onNewLine*/) override {
		writeAttribute(name, numBytes, false);
	}
	void writeTagNameAndSeperator(char const* tag) override {
		named(tag);
		bytes += std::string(" ") + tag + ":";
	}
	void writeTag(char const* tag, int32_t number, bool /*box*/) override {
		named(tag);
		bytes += std::string(" <") + tag + ">" + std::to_string(number);
	}
	void writeTag(char const* tag, char const* contents, bool /*box*/, bool /*quote*/) override {
		named(tag);
		bytes += std::string(" <") + tag + ">" + contents;
	}
	void writeOpeningTag(char const* tag, bool /*startNewLineAfter*/, bool /*box*/) override {
		named(tag);
		bytes += std::string(" <") + tag + ">";
	}
	void writeOpeningTagBeginning(char const* tag, bool /*box*/, bool /*newLineBefore*/) override {
		named(tag);
		bytes += std::string(" <") + tag;
	}
	void writeOpeningTagEnd(bool /*startNewLineAfter*/) override { bytes += ">"; }
	void closeTag(bool /*box*/) override { bytes += "/>"; }
	void writeClosingTag(char const* tag, bool /*shouldPrintIndents*/, bool /*box*/) override {
		bytes += std::string(" </") + tag + ">";
	}
	void writeArrayStart(char const* tag, bool /*startNewLineAfter*/, bool /*box*/) override { named(tag); }
	void writeArrayEnding(char const* /*tag*/, bool /*shouldPrintIndents*/, bool /*box*/) override {}
	void printIndents() override {}
	void insertCommaIfNeeded() override {}
	void write(char const* output) override {
		bytes += output;
		if (on_write) {
			on_write();
		}
	}
	Error closeFileAfterWriting(char const* /*path*/, char const* /*beginningString*/,
	                            char const* /*endString*/) override {
		return Error::NONE;
	}
	void reset() override {}
	void reportError(Error error) override { reported = error; }

private:
	void named(char const* name) {
		if (on_name) {
			on_name(name);
		}
	}
};

// The production JSON writer, keeping what it writes instead of writing a file.
class CapturedJsonSerializer final : public JsonSerializer {
public:
	std::string bytes;
	void write(char const* output) override { bytes += output; }
};

// Adds a route to a clip's cables with a strength, returning its ID.
int32_t addRoute(PatchCableSet& cables, PatchSource source, ParamDescriptor destination, int32_t strength) {
	uint8_t c = cables.getPatchCableIndex(source, destination, nullptr, true);
	CHECK(c != 255);
	int32_t id = PatchCableSet::getParamId(destination, source);
	cables.getClipValueStorage(id)->setValue(strength);
	return id;
}

size_t occurrences(std::string const& text, std::string const& part) {
	size_t count = 0;
	for (size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + 1)) {
		++count;
	}
	return count;
}
} // namespace

// CppUTest macros generate owning factories, static registration, and assertion
// branches. These diagnostics describe framework expansion rather than test logic.
// NOLINTBEGIN(cppcoreguidelines-owning-memory,bugprone-throwing-static-initialization,readability-function-cognitive-complexity)
TEST_GROUP(ParameterSaveTests){};

// A route's layered strength can exceed what rendering plays, e.g. after a shared baseline change. A preset saves,
// and records as its baseline, the strength heard.
TEST(ParameterSaveTests, APresetSavesARoutesStrengthAsHeard) {
	ParamManager manager;
	CHECK(manager.setupWithPatching() == Error::NONE);
	PatchCableSet& cables = *manager.getPatchCableSet();
	ParamDescriptor destination;
	destination.setToHaveParamOnly(deluge::modulation::params::LOCAL_LPF_FREQ);
	int32_t id = addRoute(cables, PatchSource::LFO_GLOBAL_2, destination, 0x60000000);

	PresetSaveValues saved;
	ScriptedSerializer writer;
	cables.writePatchCablesToFile(writer, false);
	CHECK(saved.find(&cables, id).has_value());
	CHECK_EQUAL(PatchCable::kMaxStrength, saved.find(&cables, id).value_or(0));
	CHECK(writer.bytes.contains("0x40000000"));
	CHECK_FALSE(writer.bytes.contains("0x60000000"));
}

// A preset loads a route controlling the depth of a route without strength as nothing, so the save records it at
// zero, as reloading the preset would give.
TEST(ParameterSaveTests, APresetRecordsADepthRouteOfARouteWithoutStrengthAtZero) {
	ParamManager manager;
	CHECK(manager.setupWithPatching() == Error::NONE);
	PatchCableSet& cables = *manager.getPatchCableSet();
	ParamDescriptor destination;
	destination.setToHaveParamOnly(deluge::modulation::params::LOCAL_LPF_FREQ);
	addRoute(cables, PatchSource::LFO_GLOBAL_2, destination, 0);
	ParamDescriptor depth_destination = destination;
	depth_destination.addSource(PatchSource::LFO_GLOBAL_2);
	int32_t depth = addRoute(cables, PatchSource::ENVELOPE_1, depth_destination, 1 << 28);

	PresetSaveValues saved;
	ScriptedSerializer writer;
	cables.writePatchCablesToFile(writer, false);
	CHECK(saved.find(&cables, depth).has_value());
	CHECK_EQUAL(0, saved.find(&cables, depth).value_or(-1));
}

// A route can lose its primary route, e.g. turned down to zero, while a route controlling its depth keeps automation.
// A song keeps the depth route under its primary route marked absent, which reloads as no route, taking no cable, so
// a clip with every other cable slot used keeps the curve too.
TEST(ParameterSaveTests, ASongKeepsADepthRouteWhosePrimaryRouteIsMissing) {
	for (bool full : {false, true}) {
		ParamManager manager;
		CHECK(manager.setupWithPatching() == Error::NONE);
		PatchCableSet& cables = *manager.getPatchCableSet();
		ParamDescriptor destination;
		destination.setToHaveParamOnly(deluge::modulation::params::LOCAL_LPF_FREQ);
		ParamDescriptor depth_destination = destination;
		depth_destination.addSource(PatchSource::LFO_GLOBAL_2);
		int32_t depth = addRoute(cables, PatchSource::ENVELOPE_1, depth_destination, 1 << 28);
		CHECK(cables.getParam(depth)->setNodeAtPos(0, 1 << 27, false) >= 0);
		CHECK(cables.getParam(depth)->setNodeAtPos(16, 1 << 29, true) >= 0);
		for (int32_t p = deluge::modulation::params::LOCAL_OSC_A_VOLUME;
		     full && cables.numPatchCables < kMaxNumPatchCables; ++p) {
			ParamDescriptor other;
			other.setToHaveParamOnly(p);
			addRoute(cables, PatchSource::VELOCITY, other, 1 << 26);
		}

		CapturedJsonSerializer written;
		cables.writePatchCablesToFile(written, true);
		std::string json = "{" + written.bytes + "}";
		JsonDeserializer reader(reinterpret_cast<uint8_t*>(json.data()), json.size());
		CHECK(reader.match('{'));
		STRCMP_EQUAL("patchCables", reader.readNextTagOrAttributeName());
		ParamManager loaded;
		CHECK(loaded.setupWithPatching() == Error::NONE);
		PatchCableSet& read = *loaded.getPatchCableSet();
		read.readPatchCablesFromFile(reader, 32);
		CHECK_EQUAL(cables.numPatchCables, read.numPatchCables);
		AutoParam* curve = read.getParam(depth);
		CHECK(curve != nullptr);
		CHECK_EQUAL(2, curve != nullptr ? curve->nodeCount() : 0);
		CHECK(read.getClipValueStorage(PatchCableSet::getParamId(destination, PatchSource::LFO_GLOBAL_2)) == nullptr);
	}
}

// A MIDI CC's curve edited while it saves, as playback or MIDI input during the write may, is written as it was when
// its write began, from one copy, so the file never holds a curve made of two versions.
TEST(ParameterSaveTests, MidiCurveEditedDuringSaveIsWrittenFromOneCopy) {
	ParamManager manager;
	CHECK(manager.setupMIDI() == Error::NONE);
	auto* midi = manager.getMIDIParamCollection();
	auto* entry = midi->params.getOrCreateParamFromCC(74);
	CHECK(entry != nullptr);
	CHECK(entry->param.setNodeAtPos(0, 40, false) >= 0);
	CHECK(entry->param.setNodeAtPos(16, 80, true) >= 0);
	ScriptedSerializer expected;
	midi->writeToFile(expected);

	// Change the ramp to a step once the entry's write has begun.
	ScriptedSerializer written;
	written.on_name = [&](char const* name) {
		if (strcmp(name, "valueLayered") == 0) {
			CHECK(midi->params.getParamFromCC(74)->param.setNodeAtPos(16, 64, false) >= 0);
		}
	};
	midi->writeToFile(written);
	STRCMP_EQUAL(expected.bytes.c_str(), written.bytes.c_str());
	CHECK(written.reported == Error::NONE);
}

// A CC added while the MIDI parameters save, even one inserted before the CC being written, is still created, and the
// save writes no CC twice; a moved entry written again would duplicate it in the file.
TEST(ParameterSaveTests, MidiCCAddedDuringSaveIsCreatedAndEachCCIsWrittenOnce) {
	ParamManager manager;
	CHECK(manager.setupMIDI() == Error::NONE);
	auto* midi = manager.getMIDIParamCollection();
	CHECK(midi->params.getOrCreateParamFromCC(74) != nullptr);
	ScriptedSerializer written;
	bool added = false;
	written.on_name = [&](char const* name) {
		if (!added && strcmp(name, "valueLayered") == 0) {
			added = true;
			// One CC below and one above the entry being written; the first moves it.
			CHECK(midi->params.getOrCreateParamFromCC(10) != nullptr);
			CHECK(midi->params.getOrCreateParamFromCC(75) != nullptr);
		}
	};
	midi->writeToFile(written);
	CHECK(added);
	CHECK_EQUAL(3, midi->params.getNumElements());
	CHECK_EQUAL(1, occurrences(written.bytes, "cc=74"));
	CHECK_EQUAL(1, occurrences(written.bytes, "cc=75"));
}

// In JSON, each MIDI CC's layered value is written as a string which reads back as the same clip value and curve, so a
// song's MIDI automation survives saving and loading.
TEST(ParameterSaveTests, JsonMidiCCsAreWrittenAsReadableStrings) {
	ParamManager manager;
	CHECK(manager.setupMIDI() == Error::NONE);
	auto* midi = manager.getMIDIParamCollection();
	auto* entry = midi->params.getOrCreateParamFromCC(74);
	CHECK(entry != nullptr);
	CHECK(entry->param.setNodeAtPos(0, 40, false) >= 0);
	CHECK(entry->param.setNodeAtPos(16, 80, true) >= 0);
	CHECK(midi->params.getOrCreateParamFromCC(10) != nullptr);
	CapturedJsonSerializer written;
	midi->writeToFile(written);

	std::string json = "{" + written.bytes + "}";
	JsonDeserializer reader(reinterpret_cast<uint8_t*>(json.data()), json.size());
	CHECK(reader.match('{'));
	STRCMP_EQUAL("midiParams", reader.readNextTagOrAttributeName());
	CHECK(reader.match('{'));
	for (int32_t cc : {10, 74}) {
		STRCMP_EQUAL("param", reader.readNextTagOrAttributeName());
		CHECK(reader.match('{'));
		STRCMP_EQUAL("cc", reader.readNextTagOrAttributeName());
		CHECK_EQUAL(cc, reader.readTagOrAttributeValueInt());
		STRCMP_EQUAL("valueLayered", reader.readNextTagOrAttributeName());
		ClipParamValue loaded_clip;
		AutoParam loaded;
		loaded.bindClipValue(&loaded_clip);
		CHECK(loaded.readLayeredFromFile(reader, 32) == Error::NONE);
		ScriptedSerializer expected;
		midi->params.getParamFromCC(cc)->param.writeLayeredToFile(expected);
		ScriptedSerializer read_back;
		loaded.writeLayeredToFile(read_back);
		STRCMP_EQUAL(expected.bytes.c_str(), read_back.bytes.c_str());
		loaded.deleteAutomationBasicForSetup();
		CHECK(reader.match('}'));
	}
	CHECK(reader.match('}'));
	CHECK(reader.match('}'));
}

// Expression automation started once its parameter has been chosen to write is left out of the save, which writes the
// parameter as it was then, while the automation itself is kept.
TEST(ParameterSaveTests, ExpressionAutomationStartedDuringSaveIsWrittenFromOneCopy) {
	ParamManager manager;
	CHECK(manager.setupWithPatching() == Error::NONE);
	CHECK(manager.ensureExpressionParamSetExists());
	auto* expression = manager.getExpressionParamSet();
	expression->getClipValueStorage(0)->setValue(10);
	ScriptedSerializer expected;
	CHECK(expression->writeToFile(expected, false));

	// Automation starts once the pitch bend has been chosen to write.
	ScriptedSerializer written;
	written.on_name = [&](char const* name) {
		if (strcmp(name, "pitchBendLayered") == 0) {
			CHECK(expression->params[0].setNodeAtPos(0, 80, false) >= 0);
		}
	};
	CHECK(expression->writeToFile(written, false));
	STRCMP_EQUAL(expected.bytes.c_str(), written.bytes.c_str());
	CHECK(expression->params[0].isAutomated());
}

// A parameter's copy (AutoParamSnapshot) writes the clip value and curve as they were when copied, though each write
// lets playback and MIDI input change the parameter, so the saved string is consistent.
TEST(ParameterSaveTests, LayeredStringIsWrittenFromOneCopyWhileTheParameterChanges) {
	ParamManager manager;
	CHECK(manager.setupWithPatching() == Error::NONE);
	auto* unpatched = manager.getUnpatchedParamSet();
	unpatched->getClipValueStorage(0)->setValue(10);
	CHECK(unpatched->params[0].setNodeAtPos(0, 40, false) >= 0);
	CHECK(unpatched->params[0].setNodeAtPos(16, 80, true) >= 0);
	ScriptedSerializer expected;
	unpatched->params[0].writeLayeredToFile(expected);

	AutoParamSnapshot copy;
	CHECK(copy.take(unpatched->params[0], unpatched->getClipValueStorage(0)));
	ScriptedSerializer written;
	written.on_write = [&] {
		// Each write can run playback and MIDI input.
		CHECK(unpatched->params[0].setNodeAtPos(16, 64, false) >= 0);
		CHECK(unpatched->params[0].setNodeAtPos(24, 20, true) >= 0);
		unpatched->getClipValueStorage(0)->setValue(20);
	};
	copy.param().writeLayeredToFile(written);
	STRCMP_EQUAL(expected.bytes.c_str(), written.bytes.c_str());
}
// A route replaced while a song saves, e.g. by MIDI input the write runs, is saved as one cable: the polarity written
// is from the cable whose strength is.
TEST(ParameterSaveTests, ASongSavesARoutesPolarityWithItsStrength) {
	ParamManager manager;
	CHECK(manager.setupWithPatching() == Error::NONE);
	PatchCableSet& cables = *manager.getPatchCableSet();
	ParamDescriptor destination;
	destination.setToHaveParamOnly(deluge::modulation::params::LOCAL_LPF_FREQ);
	int32_t route = addRoute(cables, PatchSource::LFO_GLOBAL_1, destination, 1 << 28);
	uint8_t c = cables.getPatchCableIndex(PatchSource::LFO_GLOBAL_1, destination);
	cables.patchCables[c].polarity = Polarity::BIPOLAR;

	auto layered = [&](int32_t strength) {
		ClipParamValue clip;
		AutoParam param;
		param.bindClipValue(&clip);
		clip.setValue(strength);
		ScriptedSerializer written;
		param.writeLayeredToFile(written);
		return written.bytes;
	};
	ScriptedSerializer written;
	bool replaced = false;
	written.on_name = [&](char const* name) {
		if (!replaced && std::string(name) == "patchCable") {
			replaced = true;
			cables.patchCables[c].polarity = Polarity::UNIPOLAR;
			cables.getClipValueStorage(route)->setValue(1 << 29);
		}
	};
	cables.writePatchCablesToFile(written, true);
	CHECK(replaced);
	bool bipolar_with_first =
	    occurrences(written.bytes, "polarity=bipolar") == 1 && occurrences(written.bytes, layered(1 << 28)) == 1;
	bool unipolar_with_second =
	    occurrences(written.bytes, "polarity=unipolar2") == 1 && occurrences(written.bytes, layered(1 << 29)) == 1;
	CHECK(bipolar_with_first || unipolar_with_second);
}

// Copying a parameter to write it announces no change: the copy is the writer's alone, and an announcement would make
// every collection, e.g. of the clips playing while a song saves, resolve its render values again. The copy writes
// what the parameter would.
TEST(ParameterSaveTests, CopyingAParameterToWriteItAnnouncesNothing) {
	int32_t preset = INT32_MAX - 100;
	ClipParamValue clip;
	clip.bindPreset(&preset);
	clip.setUnclampedValue(int64_t{INT32_MAX} + 1000);
	AutoParam live;
	live.bindClipValue(&clip);
	CHECK(live.setNodeAtPos(0, 40, false) >= 0);
	CHECK(live.setNodeAtPos(16, 80, true) >= 0);
	AutoParam standalone;
	standalone.setCurrentValueBasicForSetup(1234);
	for (auto [param, value] :
	     {std::pair{&live, &clip}, std::pair{&standalone, static_cast<ClipParamValue*>(nullptr)}}) {
		ScriptedSerializer expected;
		param->writeLayeredToFile(expected);
		uint32_t values = parameter_value_epoch;
		uint32_t baselines = parameter_baseline_epoch;
		{
			AutoParamSnapshot copy;
			CHECK(copy.take(*param, value));
			ScriptedSerializer written;
			copy.param().writeLayeredToFile(written);
			STRCMP_EQUAL(expected.bytes.c_str(), written.bytes.c_str());
		}
		CHECK_EQUAL(values, parameter_value_epoch);
		CHECK_EQUAL(baselines, parameter_baseline_epoch);
	}
	live.deleteAutomationBasicForSetup();
}

// Reading a layered string without memory for its nodes reports running out of memory and leaves the parameter
// unautomated, rather than loading a partial curve silently.
TEST(ParameterSaveTests, LayeredStringReportsNodesItCouldNotHold) {
	ClipParamValue clip;
	AutoParam saved;
	saved.bindClipValue(&clip);
	CHECK(saved.setNodeAtPos(0, 40, false) >= 0);
	CHECK(saved.setNodeAtPos(16, 80, true) >= 0);
	ScriptedSerializer written;
	saved.writeLayeredToFile(written);
	saved.deleteAutomationBasicForSetup();

	ClipParamValue loaded_clip;
	AutoParam loaded;
	loaded.bindClipValue(&loaded_clip);
	// Neither reserving room for the nodes nor inserting the first finds memory.
	parameter_test::failAllocationsAfter(0, 2);
	MemoryDeserializer reader;
	reader.bytes = written.bytes;
	CHECK(loaded.readLayeredFromFile(reader, 32) == Error::INSUFFICIENT_RAM);
	CHECK_FALSE(loaded.isAutomated());
}

// A curve which can't be held fully, without memory for its nodes, fails the song's load rather than loading without
// it: the fixed-parameter and patch-cable readers report the error, which the load returns once the file is read.
TEST(ParameterSaveTests, ACurveWithoutMemoryForItsNodesFailsTheLoad) {
	ClipParamValue clip;
	AutoParam saved;
	saved.bindClipValue(&clip);
	CHECK(saved.setNodeAtPos(0, 1 << 27, false) >= 0);
	CHECK(saved.setNodeAtPos(16, 1 << 29, true) >= 0);
	ScriptedSerializer layered;
	saved.writeLayeredToFile(layered);
	saved.deleteAutomationBasicForSetup();
	size_t reported = 0;
	for (size_t attempts = 0; attempts < 20; ++attempts) {
		ParamManager manager;
		CHECK(manager.setupWithPatching() == Error::NONE);
		CHECK(manager.ensureExpressionParamSetExists());
		auto* expression = manager.getExpressionParamSet();
		std::string json = R"({"expressionData":{"yExpressionLayered":")" + layered.bytes + R"("}})";
		JsonDeserializer reader(reinterpret_cast<uint8_t*>(json.data()), json.size());
		CHECK(reader.match('{'));
		STRCMP_EQUAL("expressionData", reader.readNextTagOrAttributeName());
		parameter_test::failAllocationAfter(attempts);
		expression->readFromFile(reader, manager.getExpressionParamSetSummary(), 32);
		parameter_test::resetAllocator();
		Error error = reader.takeReportedError();
		CHECK(error == Error::NONE || error == Error::INSUFFICIENT_RAM);
		CHECK(error != Error::NONE || expression->params[1].nodeCount() == 2);
		reported += static_cast<size_t>(error != Error::NONE);
	}
	for (size_t attempts = 0; attempts < 20; ++attempts) {
		ParamManager manager;
		CHECK(manager.setupWithPatching() == Error::NONE);
		PatchCableSet& cables = *manager.getPatchCableSet();
		ParamDescriptor destination;
		destination.setToHaveParamOnly(deluge::modulation::params::LOCAL_LPF_FREQ);
		int32_t route = addRoute(cables, PatchSource::ENVELOPE_1, destination, 1 << 28);
		CHECK(cables.getParam(route)->setNodeAtPos(0, 1 << 27, false) >= 0);
		CHECK(cables.getParam(route)->setNodeAtPos(16, 1 << 29, true) >= 0);
		CapturedJsonSerializer written;
		cables.writePatchCablesToFile(written, true);
		std::string json = "{" + written.bytes + "}";
		JsonDeserializer reader(reinterpret_cast<uint8_t*>(json.data()), json.size());
		CHECK(reader.match('{'));
		STRCMP_EQUAL("patchCables", reader.readNextTagOrAttributeName());
		ParamManager loaded;
		CHECK(loaded.setupWithPatching() == Error::NONE);
		PatchCableSet& read = *loaded.getPatchCableSet();
		parameter_test::failAllocationAfter(attempts);
		read.readPatchCablesFromFile(reader, 32);
		parameter_test::resetAllocator();
		Error error = reader.takeReportedError();
		AutoParam* curve = read.getParam(route);
		CHECK(error != Error::NONE || (curve != nullptr && curve->nodeCount() == 2));
		reported += static_cast<size_t>(error != Error::NONE);
	}
	CHECK(reported >= 2);
}

// A string this firmware doesn't read, from a later version or corrupt, is read past, so the parameters after it load.
constexpr char const* kUnreadableExpressionStrings[] = {
    "pitchBendLayered", "2:00000010", "yExpressionLayered", "1:0000000500000004w7FFFFFFFFFFFFFFF0000000800000001",
    "pressureLayered",  "1:0000004D"};

// Unreadable layered strings in a JSON song's expression data are read past, loading no curve from them, so the
// parameters and fields after them still load.
TEST(ParameterSaveTests, UnreadableJsonStringsLeaveFollowingParametersReadable) {
	ParamManager manager;
	CHECK(manager.setupWithPatching() == Error::NONE);
	CHECK(manager.ensureExpressionParamSetExists());
	auto* expression = manager.getExpressionParamSet();
	std::string json = R"({"expressionData":{)";
	for (size_t i = 0; i < std::size(kUnreadableExpressionStrings); i += 2) {
		json += std::string(i != 0 ? "," : "") + "\"" + kUnreadableExpressionStrings[i] + "\":\""
		        + kUnreadableExpressionStrings[i + 1] + "\"";
	}
	json += R"(},"next":17})";
	JsonDeserializer reader(reinterpret_cast<uint8_t*>(json.data()), json.size());
	CHECK(reader.match('{'));
	STRCMP_EQUAL("expressionData", reader.readNextTagOrAttributeName());
	expression->readFromFile(reader, manager.getExpressionParamSetSummary(), 32);
	CHECK_EQUAL(0, expression->params[0].getCurrentValue());
	CHECK_EQUAL(5, expression->params[1].getCurrentValue());
	CHECK_FALSE(expression->params[1].isAutomated());
	CHECK_EQUAL(77, expression->params[2].getCurrentValue());
	STRCMP_EQUAL("next", reader.readNextTagOrAttributeName());
	CHECK_EQUAL(17, reader.readTagOrAttributeValueInt());
}

// Unreadable layered strings in an XML song's expression data are passed over as in JSON, so the parameters and
// elements after them still load.
TEST(ParameterSaveTests, UnreadableXmlStringsLeaveFollowingParametersReadable) {
	ParamManager manager;
	CHECK(manager.setupWithPatching() == Error::NONE);
	CHECK(manager.ensureExpressionParamSetExists());
	auto* expression = manager.getExpressionParamSet();
	std::string xml = "<expressionData";
	for (size_t i = 0; i < std::size(kUnreadableExpressionStrings); i += 2) {
		xml += std::string(" ") + kUnreadableExpressionStrings[i] + "=\"" + kUnreadableExpressionStrings[i + 1] + "\"";
	}
	xml += "/><next>17</next>";
	XMLDeserializer reader;
	reader.fileClusterBuffer = xml.data();
	reader.fileReadBufferCurrentPos = 0;
	reader.currentReadBufferEndPos = static_cast<int32_t>(xml.size());
	STRCMP_EQUAL("expressionData", reader.readNextTagOrAttributeName());
	expression->readFromFile(reader, manager.getExpressionParamSetSummary(), 32);
	CHECK_EQUAL(0, expression->params[0].getCurrentValue());
	CHECK_EQUAL(5, expression->params[1].getCurrentValue());
	CHECK_EQUAL(77, expression->params[2].getCurrentValue());
	STRCMP_EQUAL("next", reader.readNextTagOrAttributeName());
	CHECK_EQUAL(17, reader.readTagOrAttributeValueInt());
}
// NOLINTEND(cppcoreguidelines-owning-memory,bugprone-throwing-static-initialization,readability-function-cognitive-complexity)
