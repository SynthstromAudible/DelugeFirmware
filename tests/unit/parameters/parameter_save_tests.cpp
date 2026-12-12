#include "CppUTest/TestHarness.h"
#include "mocks/attribute_io.h"
#include "mocks/memory.h"
#include "modulation/automation/auto_param_snapshot.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "storage/storage_manager.h"
#include <cstring>
#include <functional>
#include <string>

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
} // namespace

// CppUTest macros generate owning factories, static registration, and assertion
// branches. These diagnostics describe framework expansion rather than test logic.
// NOLINTBEGIN(cppcoreguidelines-owning-memory,bugprone-throwing-static-initialization,readability-function-cognitive-complexity)
TEST_GROUP(ParameterSaveTests){};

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
