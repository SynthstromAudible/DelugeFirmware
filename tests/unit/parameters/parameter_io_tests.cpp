#include "CppUTest/TestHarness.h"
#include "model/mod_controllable/mod_controllable_audio.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/params/patch_cable_preset_values.h"
#include "modulation/patch/patch_cable.h"
#include "modulation/patch/patch_cable_set.h"
#include "processing/sound/sound_drum.h"
#include "storage/parameter_value_io.h"
#include "storage/storage_manager.h"
#include "util/functions.h"
#include <array>
#include <string>
#include <utility>
#include <vector>

namespace params = deluge::modulation::params;

TEST_GROUP(ParameterIOTests){};

// The modulators' pulse widths are saved and found by name, and the params after them, whose numbers they moved, are
// still found by theirs.
TEST(ParameterIOTests, ModulatorPulseWidthsRoundTripByName) {
	using params::Kind;
	STRCMP_EQUAL("modulator1PulseWidth",
	             params::paramNameForFile(Kind::PATCHED, params::LOCAL_MODULATOR_0_PHASE_WIDTH));
	STRCMP_EQUAL("modulator2PulseWidth",
	             params::paramNameForFile(Kind::PATCHED, params::LOCAL_MODULATOR_1_PHASE_WIDTH));
	CHECK_EQUAL(params::LOCAL_MODULATOR_0_PHASE_WIDTH,
	            params::fileStringToParam(Kind::PATCHED, "modulator1PulseWidth", true));
	CHECK_EQUAL(params::LOCAL_MODULATOR_1_PHASE_WIDTH,
	            params::fileStringToParam(Kind::PATCHED, "modulator2PulseWidth", true));
	CHECK_EQUAL(params::LOCAL_PAN, params::fileStringToParam(Kind::PATCHED, "pan", true));
}

// A JSON parameter table reads every value across the full 32-bit range of IDs and values, and leaves the reader at the
// field after it, so the rest of the song or preset still loads.
TEST(ParameterIOTests, JsonParameterTablesReadValuesAndLeaveFollowingSibling) {
	std::string json = R"({"presetMidiValues":{"p0":-2147483648,"p255":2147483647,"p4294967295":42},"next":17})";
	JsonDeserializer reader(reinterpret_cast<uint8_t*>(json.data()), json.size());
	CHECK(reader.match('{'));
	STRCMP_EQUAL("presetMidiValues", reader.readNextTagOrAttributeName());
	std::array<int32_t, 256> values{};
	bool read_full_width_id = false;
	readParameterValueObject(reader, "presetMidiValues", [&](uint32_t id, int32_t value) {
		if (id < values.size()) {
			values[id] = value;
		}
		else {
			UNSIGNED_LONGS_EQUAL(UINT32_MAX, id);
			CHECK_EQUAL(42, value);
			read_full_width_id = true;
		}
	});
	CHECK(read_full_width_id);
	CHECK_EQUAL(INT32_MIN, values[0]);
	CHECK_EQUAL(INT32_MAX, values[255]);
	STRCMP_EQUAL("next", reader.readNextTagOrAttributeName());
	CHECK_EQUAL(17, reader.readTagOrAttributeValueInt());
}

// An empty JSON parameter table stores nothing and doesn't consume the field after it, which would otherwise be lost or
// misread.
TEST(ParameterIOTests, EmptyJsonParameterTableDoesNotConsumeNextValue) {
	std::string json = R"({"presetMidiValues":{},"next":17})";
	JsonDeserializer reader(reinterpret_cast<uint8_t*>(json.data()), json.size());
	CHECK(reader.match('{'));
	STRCMP_EQUAL("presetMidiValues", reader.readNextTagOrAttributeName());
	readParameterValueObject(reader, "presetMidiValues", [](uint32_t, int32_t) { FAIL("Empty table"); });
	STRCMP_EQUAL("next", reader.readNextTagOrAttributeName());
	CHECK_EQUAL(17, reader.readTagOrAttributeValueInt());
}

// Fields of a JSON parameter table which aren't valid IDs, e.g. a later format's nested object, a negative, malformed
// or overflowing ID, are skipped whole, so the parameters and fields after them still load.
TEST(ParameterIOTests, UnknownJsonFieldsAreSkippedWithoutLosingNextParameter) {
	std::string json = R"({"values":{"future":{"nested":1},"p-1":2,"p1x":3,"p4294967296":9,"p2":4},"next":17})";
	JsonDeserializer reader(reinterpret_cast<uint8_t*>(json.data()), json.size());
	CHECK(reader.match('{'));
	STRCMP_EQUAL("values", reader.readNextTagOrAttributeName());
	int count = 0;
	readParameterValueObject(reader, "values", [&](uint32_t id, int32_t value) {
		CHECK_EQUAL(2, id);
		CHECK_EQUAL(4, value);
		++count;
	});
	CHECK_EQUAL(1, count);
	STRCMP_EQUAL("next", reader.readNextTagOrAttributeName());
}

// Skipping an unknown field ignores braces and escaped quotes inside its strings; counting them would end the skip in
// the wrong place, losing the parameters and fields after it.
TEST(ParameterIOTests, UnknownJsonValuesIgnoreBracesAndQuotesInStrings) {
	std::string json = R"({"values":{"future":{"nested":"}","escaped":"\"{"},"note":"a\"}b","p2":4},"next":17})";
	JsonDeserializer reader(reinterpret_cast<uint8_t*>(json.data()), json.size());
	CHECK(reader.match('{'));
	STRCMP_EQUAL("values", reader.readNextTagOrAttributeName());
	int count = 0;
	readParameterValueObject(reader, "values", [&](uint32_t id, int32_t value) {
		CHECK_EQUAL(2, id);
		CHECK_EQUAL(4, value);
		++count;
	});
	CHECK_EQUAL(1, count);
	STRCMP_EQUAL("next", reader.readNextTagOrAttributeName());
	CHECK_EQUAL(17, reader.readTagOrAttributeValueInt());
}

// An unknown field whose value is true, false or null is skipped whole, without consuming the parameter or field after
// it.
TEST(ParameterIOTests, UnknownJsonLiteralsDoNotConsumeFollowingParameters) {
	std::string json = R"({"values":{"enabled":true,"disabled":false,"optional":null,"p2":4},"next":17})";
	JsonDeserializer reader(reinterpret_cast<uint8_t*>(json.data()), json.size());
	CHECK(reader.match('{'));
	STRCMP_EQUAL("values", reader.readNextTagOrAttributeName());
	int count = 0;
	readParameterValueObject(reader, "values", [&](uint32_t id, int32_t value) {
		CHECK_EQUAL(2, id);
		CHECK_EQUAL(4, value);
		++count;
	});
	CHECK_EQUAL(1, count);
	STRCMP_EQUAL("next", reader.readNextTagOrAttributeName());
	CHECK_EQUAL(17, reader.readTagOrAttributeValueInt());
}

// An unknown field's number is skipped whole, in any form, not only as an integer.
TEST(ParameterIOTests, UnknownJsonNumbersDoNotConsumeFollowingParameters) {
	std::string json = R"({"values":{"future":1.5,"later":-2.5e+3,"other":4E-2,"p2":4},"next":17})";
	JsonDeserializer reader(reinterpret_cast<uint8_t*>(json.data()), json.size());
	CHECK(reader.match('{'));
	STRCMP_EQUAL("values", reader.readNextTagOrAttributeName());
	int count = 0;
	readParameterValueObject(reader, "values", [&](uint32_t id, int32_t value) {
		CHECK_EQUAL(2, id);
		CHECK_EQUAL(4, value);
		++count;
	});
	CHECK_EQUAL(1, count);
	STRCMP_EQUAL("next", reader.readNextTagOrAttributeName());
	CHECK_EQUAL(17, reader.readTagOrAttributeValueInt());
}

// Only route IDs naming a real parameter and source, directly or as a route's depth, are valid
// (PatchCableSet::isValidParamId()), so an ID read from a file with a reserved bit cleared, or naming no parameter or
// source, or a parameter alone, isn't loaded as a route patching would misclassify.
TEST(ParameterIOTests, OnlyCanonicalRouteIdsAreValid) {
	ParamDescriptor direct;
	direct.setToHaveParamAndSource(0, static_cast<PatchSource>(1));
	ParamDescriptor range;
	range.setToHaveParamAndTwoSources(0, static_cast<PatchSource>(1), static_cast<PatchSource>(2));
	CHECK(PatchCableSet::isValidParamId(static_cast<uint32_t>(direct.data)));
	CHECK(PatchCableSet::isValidParamId(static_cast<uint32_t>(range.data)));
	// A reserved bit changes how patching classifies the route.
	CHECK_FALSE(PatchCableSet::isValidParamId(static_cast<uint32_t>(direct.data) & 0x7FFFFFFFU));
	CHECK_FALSE(PatchCableSet::isValidParamId(static_cast<uint32_t>(range.data) & 0x7FFFFFFFU));
	ParamDescriptor no_parameter;
	no_parameter.setToHaveParamAndSource(deluge::modulation::params::kNumParams, static_cast<PatchSource>(1));
	CHECK_FALSE(PatchCableSet::isValidParamId(static_cast<uint32_t>(no_parameter.data)));
	ParamDescriptor no_source;
	no_source.setToHaveParamAndSource(0, static_cast<PatchSource>(kNumPatchSources));
	CHECK_FALSE(PatchCableSet::isValidParamId(static_cast<uint32_t>(no_source.data)));
	ParamDescriptor parameter_only;
	parameter_only.setToHaveParamOnly(0);
	CHECK_FALSE(PatchCableSet::isValidParamId(static_cast<uint32_t>(parameter_only.data)));
}

// NOLINTBEGIN(cppcoreguidelines-owning-memory,bugprone-throwing-static-initialization,readability-function-cognitive-complexity)
// A known parameter's value which is an object or array, as a later format might write, is skipped whole: read as a
// number, it would leave the reader inside it, losing the parameters and fields after it.
TEST(ParameterIOTests, ANestedJsonParameterValueIsSkippedWhole) {
	std::string json = R"({"presetMidiValues":{"p2":{"future":3},"p3":4,"p4":[1,{"x":2}],"p5":5},"next":17})";
	// NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
	JsonDeserializer reader(reinterpret_cast<uint8_t*>(json.data()), json.size());
	CHECK(reader.match('{'));
	STRCMP_EQUAL("presetMidiValues", reader.readNextTagOrAttributeName());
	std::array<int32_t, 8> values{};
	std::array<bool, 8> read{};
	readParameterValueObject(reader, "presetMidiValues", [&](uint32_t id, int32_t value) {
		if (id < values.size()) {
			values.at(id) = value;
			read.at(id) = true;
		}
	});
	CHECK_FALSE(read.at(2));
	CHECK_FALSE(read.at(4));
	CHECK_EQUAL(4, values.at(3));
	CHECK_EQUAL(5, values.at(5));
	STRCMP_EQUAL("next", reader.readNextTagOrAttributeName());
	CHECK_EQUAL(17, reader.readTagOrAttributeValueInt());
}

// A value of another type than a table holds, e.g. a later format's string or a boolean, or one of an ID the table
// doesn't hold, is skipped whole: read as an integer it would leave the rest of the value for the next name, losing the
// parameters and fields after it. A number with a fraction or exponent reads as its integer digits.
TEST(ParameterIOTests, AJsonParameterValueOfAnotherTypeIsSkippedWhole) {
	std::string json =
	    R"({"presetMidiValues":{"p999":"future","p1":true,"p2":1.5,"p3":null,"p4":"x","p5":4,"p6":-2e3},"next":17})";
	// NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
	JsonDeserializer reader(reinterpret_cast<uint8_t*>(json.data()), json.size());
	CHECK(reader.match('{'));
	STRCMP_EQUAL("presetMidiValues", reader.readNextTagOrAttributeName());
	std::array<int32_t, 8> values{};
	std::array<bool, 8> read{};
	readParameterValueObject(
	    reader, "presetMidiValues", [&](uint32_t id) { return id < values.size(); },
	    [&](uint32_t id, int32_t value) {
		    values.at(id) = value;
		    read.at(id) = true;
	    });
	CHECK_FALSE(read.at(1));
	CHECK(read.at(2));
	CHECK_EQUAL(1, values.at(2));
	CHECK_FALSE(read.at(3));
	CHECK_FALSE(read.at(4));
	CHECK_EQUAL(4, values.at(5));
	CHECK_EQUAL(-2, values.at(6));
	STRCMP_EQUAL("next", reader.readNextTagOrAttributeName());
	CHECK_EQUAL(17, reader.readTagOrAttributeValueInt());
}

// A song's baselines which aren't the integers they're written as, e.g. a later format's strings, are skipped whole,
// keeping the baselines and fields after them (ModControllableAudio::readPresetValuesTag()).
TEST(ParameterIOTests, ASongsJsonBaselineOfAnotherTypeIsSkippedWhole) {
	auto key = [](int32_t p) { return std::string(params::paramKeyForFile(params::Kind::PATCHED, p)); };
	std::string json = R"({"presetPatchedParams":{")" + key(params::LOCAL_VOLUME) + R"(":"loud",")"
	                   + key(params::LOCAL_PAN) + R"(":true,")" + key(params::LOCAL_OSC_A_VOLUME)
	                   + R"(":123},"next":17})";
	SoundDrum sound;
	// NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
	JsonDeserializer reader(reinterpret_cast<uint8_t*>(json.data()), json.size());
	CHECK(reader.match('{'));
	char const* tag = reader.readNextTagOrAttributeName();
	CHECK(sound.readPresetValuesTag(reader, tag) == Error::NONE);
	CHECK_EQUAL(123, sound.getPresetValue(params::Kind::PATCHED, params::LOCAL_OSC_A_VOLUME));
	CHECK_EQUAL(0, sound.getPresetValue(params::Kind::PATCHED, params::LOCAL_PAN));
	STRCMP_EQUAL("next", reader.readNextTagOrAttributeName());
	CHECK_EQUAL(17, reader.readTagOrAttributeValueInt());
}

// A song's route strengths and polarities which aren't of the type they're written as, e.g. a later format's string
// strength or numeric polarity, are skipped whole and give the route no baseline, keeping the routes and fields after
// them (ModControllableAudio::readPresetValuesTag()).
TEST(ParameterIOTests, ASongsJsonRouteBaselineOfAnotherTypeIsSkippedWhole) {
	auto key = [](PatchSource source, int32_t param) {
		return std::string(params::paramNameForFile(params::Kind::UNPATCHED_SOUND, param)) + "."
		       + sourceToString(source);
	};
	const std::string skipped = key(PatchSource::LFO_GLOBAL_1, params::LOCAL_PAN);
	const std::string kept = key(PatchSource::LFO_GLOBAL_2, params::LOCAL_LPF_FREQ);
	ParamDescriptor route;
	route.setToHaveParamAndSource(params::LOCAL_LPF_FREQ, PatchSource::LFO_GLOBAL_2);
	std::string json = R"({"presetPatchCables":{")" + skipped + R"(":"strong",")" + kept
	                   + R"(":1000},"presetPatchCablePolarities":{")" + skipped + R"(":5,")" + kept + R"(":")"
	                   + std::string(polarityToString(Polarity::UNIPOLAR)) + R"("},"next":17})";
	SoundDrum sound;
	// NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
	JsonDeserializer reader(reinterpret_cast<uint8_t*>(json.data()), json.size());
	CHECK(reader.match('{'));
	for (int32_t field = 0; field < 2; ++field) {
		char const* tag = reader.readNextTagOrAttributeName();
		CHECK(sound.readPresetValuesTag(reader, tag) == Error::NONE);
	}
	const PatchCablePresetValues& routes = sound.getPresetPatchCableValues();
	CHECK_EQUAL(1, routes.count);
	CHECK_EQUAL(route.data, routes.entries.at(0).id);
	CHECK_EQUAL(1000, routes.entries.at(0).value);
	CHECK(routes.polarity(route.data) == Polarity::UNIPOLAR);
	STRCMP_EQUAL("next", reader.readNextTagOrAttributeName());
	CHECK_EQUAL(17, reader.readTagOrAttributeValueInt());
}

// A song's route baselines keep their polarity through a save: a unipolar one read as "unipolar", from before
// unipolar cables covered the knob's whole range, is unipolar, not bipolar, and every unipolar one is written as
// "unipolar2", which reads back unipolar rather than as the old maths
// (ModControllableAudio::writePresetValuesToFile()).
TEST(ParameterIOTests, ASongsRouteBaselinesKeepTheirPolarityThroughASave) {
	auto key = [](PatchSource source, int32_t param) {
		return std::string(params::paramNameForFile(params::Kind::UNPATCHED_SOUND, param)) + "."
		       + sourceToString(source);
	};
	auto id = [](PatchSource source, int32_t param) {
		ParamDescriptor route;
		route.setToHaveParamAndSource(param, source);
		return route.data;
	};
	const std::string legacy = key(PatchSource::LFO_GLOBAL_1, params::LOCAL_PAN);
	const std::string current = key(PatchSource::LFO_GLOBAL_2, params::LOCAL_LPF_FREQ);
	const std::string bipolar = key(PatchSource::ENVELOPE_1, params::LOCAL_HPF_FREQ);
	auto read = [](SoundDrum& sound, std::string json) {
		// NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
		JsonDeserializer reader(reinterpret_cast<uint8_t*>(json.data()), json.size());
		CHECK(reader.match('{'));
		for (char const* tag = reader.readNextTagOrAttributeName(); *tag != 0;
		     tag = reader.readNextTagOrAttributeName()) {
			CHECK(sound.readPresetValuesTag(reader, tag) == Error::NONE);
		}
	};
	auto check = [&](const SoundDrum& sound) {
		const PatchCablePresetValues& routes = sound.getPresetPatchCableValues();
		CHECK_EQUAL(3, routes.count);
		CHECK(routes.polarity(id(PatchSource::LFO_GLOBAL_1, params::LOCAL_PAN)) == Polarity::UNIPOLAR);
		CHECK(routes.polarity(id(PatchSource::LFO_GLOBAL_2, params::LOCAL_LPF_FREQ)) == Polarity::UNIPOLAR);
		CHECK(routes.polarity(id(PatchSource::ENVELOPE_1, params::LOCAL_HPF_FREQ)) == Polarity::BIPOLAR);
	};

	SoundDrum loaded;
	read(loaded, R"({"presetPatchCables":{")" + legacy + R"(":1000,")" + current + R"(":2000,")" + bipolar
	                 + R"(":3000},"presetPatchCablePolarities":{")" + legacy + R"(":"unipolar",")" + current
	                 + R"(":"unipolar2",")" + bipolar + R"(":"bipolar"}})");
	check(loaded);

	class Captured final : public JsonSerializer {
	public:
		std::string bytes;
		void write(char const* output) override { bytes += output; }
	} written;
	loaded.writePresetValuesToFile(written);
	CHECK(written.bytes.find("\"unipolar\"") == std::string::npos);
	CHECK(written.bytes.find("\"unipolar2\"") != std::string::npos);

	SoundDrum saved;
	read(saved, "{" + written.bytes + "}");
	check(saved);
}

// A song's layered parameter which isn't the string it's written as, e.g. a number, is skipped whole: read as a string
// it would run on to the next quote, into the parameters after it (ModControllableAudio::readParamTagFromFile()).
TEST(ParameterIOTests, ALayeredJsonParameterOfAnotherTypeIsSkippedWhole) {
	auto key = [](int32_t p) {
		return std::string(params::paramKeyForFile(params::Kind::UNPATCHED_SOUND, params::UNPATCHED_START + p));
	};
	std::string json = R"({"layeredUnpatchedParams":{")" + key(params::UNPATCHED_BASS) + R"(":5,")"
	                   + key(params::UNPATCHED_TREBLE) + R"(":"1:0000004D"},"next":17})";
	ParamManagerForTimeline manager;
	CHECK(manager.setupUnpatched() == Error::NONE);
	// NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
	JsonDeserializer reader(reinterpret_cast<uint8_t*>(json.data()), json.size());
	CHECK(reader.match('{'));
	char const* tag = reader.readNextTagOrAttributeName();
	CHECK(ModControllableAudio::readParamTagFromFile(reader, tag, &manager, 0));
	UnpatchedParamSet* set = manager.getUnpatchedParamSet();
	CHECK_EQUAL(0, set->params[params::UNPATCHED_BASS].getCurrentValue());
	CHECK_EQUAL(77, set->params[params::UNPATCHED_TREBLE].getCurrentValue());
	STRCMP_EQUAL("next", reader.readNextTagOrAttributeName());
	CHECK_EQUAL(17, reader.readTagOrAttributeValueInt());
}

// A table keyed by name, as a song's baselines are, skips a nested value whole too, keeping the fields after it.
TEST(ParameterIOTests, ANestedJsonNamedParameterValueIsSkippedWhole) {
	std::string json = R"({"presetPatchedParams":{"volume":{"future":3},"pan":4},"next":17})";
	// NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
	JsonDeserializer reader(reinterpret_cast<uint8_t*>(json.data()), json.size());
	CHECK(reader.match('{'));
	STRCMP_EQUAL("presetPatchedParams", reader.readNextTagOrAttributeName());
	std::vector<std::pair<std::string, int32_t>> read;
	readNamedParameterObject(reader, "presetPatchedParams", [&](char const* name, Deserializer& value) {
		std::string key = name;
		read.emplace_back(key, value.readTagOrAttributeValueInt());
	});
	CHECK_EQUAL(1, static_cast<int>(read.size()));
	STRCMP_EQUAL("pan", read.at(0).first.c_str());
	CHECK_EQUAL(4, read.at(0).second);
	STRCMP_EQUAL("next", reader.readNextTagOrAttributeName());
	CHECK_EQUAL(17, reader.readTagOrAttributeValueInt());
}
// NOLINTEND(cppcoreguidelines-owning-memory,bugprone-throwing-static-initialization,readability-function-cognitive-complexity)

// An XML parameter table is read by the same reader as JSON, getting the same values and leaving the following element
// to be read, so both formats load a song's parameters alike.
TEST(ParameterIOTests, XmlParameterTablesUseTheSameReaderAndPreserveSiblings) {
	std::string xml = "<values p0=\"-100\" p255=\"200\"/><next>17</next>";
	XMLDeserializer reader;
	reader.fileClusterBuffer = xml.data();
	reader.fileReadBufferCurrentPos = 0;
	reader.currentReadBufferEndPos = xml.size();
	STRCMP_EQUAL("values", reader.readNextTagOrAttributeName());
	std::array<int32_t, 256> values{};
	readParameterValueObject(reader, "values", [&](uint32_t id, int32_t value) {
		if (id < values.size()) {
			values[id] = value;
		}
	});
	CHECK_EQUAL(-100, values[0]);
	CHECK_EQUAL(200, values[255]);
	STRCMP_EQUAL("next", reader.readNextTagOrAttributeName());
	CHECK_EQUAL(17, reader.readTagOrAttributeValueInt());
}

// A caller which reads an XML attribute name it doesn't know and neither reads its value nor exits it (as songs from
// other firmwares hit, e.g. a song-level <delay regen="..."/>) gets the next attribute, then the tag's children and
// siblings, as if it had exited it. This used to freeze alpha builds (E365), and desync the rest of the file otherwise.
TEST(ParameterIOTests, XmlAttributeLeftUnreadIsSkipped) {
	std::string xml = "<delay rate=\"5\" regen=\"0x80000001\" feedback=\"7\" /><next>17</next>";
	XMLDeserializer reader;
	reader.fileClusterBuffer = xml.data();
	reader.fileReadBufferCurrentPos = 0;
	reader.currentReadBufferEndPos = xml.size();
	STRCMP_EQUAL("delay", reader.readNextTagOrAttributeName());
	STRCMP_EQUAL("rate", reader.readNextTagOrAttributeName());
	CHECK_EQUAL(5, reader.readTagOrAttributeValueInt());
	reader.exitTag("rate");
	STRCMP_EQUAL("regen", reader.readNextTagOrAttributeName());
	// Left unread and not exited
	STRCMP_EQUAL("feedback", reader.readNextTagOrAttributeName());
	CHECK_EQUAL(7, reader.readTagOrAttributeValueInt());
	reader.exitTag("feedback");
	STRCMP_EQUAL("", reader.readNextTagOrAttributeName());
	reader.exitTag("delay", true);
	STRCMP_EQUAL("next", reader.readNextTagOrAttributeName());
	CHECK_EQUAL(17, reader.readTagOrAttributeValueInt());
}

// The same when the unread attribute is the tag's last one and the tag has children.
TEST(ParameterIOTests, XmlLastAttributeLeftUnreadIsSkipped) {
	std::string xml = "<delay rate=\"5\" regen=\"1\"><child>3</child></delay><next>17</next>";
	XMLDeserializer reader;
	reader.fileClusterBuffer = xml.data();
	reader.fileReadBufferCurrentPos = 0;
	reader.currentReadBufferEndPos = xml.size();
	STRCMP_EQUAL("delay", reader.readNextTagOrAttributeName());
	STRCMP_EQUAL("rate", reader.readNextTagOrAttributeName());
	reader.exitTag("rate");
	STRCMP_EQUAL("regen", reader.readNextTagOrAttributeName());
	STRCMP_EQUAL("child", reader.readNextTagOrAttributeName());
	CHECK_EQUAL(3, reader.readTagOrAttributeValueInt());
	reader.exitTag("child");
	STRCMP_EQUAL("", reader.readNextTagOrAttributeName());
	reader.exitTag("delay", true);
	STRCMP_EQUAL("next", reader.readNextTagOrAttributeName());
	CHECK_EQUAL(17, reader.readTagOrAttributeValueInt());
}
