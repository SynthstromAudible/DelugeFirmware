#include "CppUTest/TestHarness.h"
#include "modulation/patch/patch_cable_set.h"
#include "storage/parameter_value_io.h"
#include <array>
#include <string>
#include <utility>
#include <vector>

TEST_GROUP(ParameterIOTests){};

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

TEST(ParameterIOTests, EmptyJsonParameterTableDoesNotConsumeNextValue) {
	std::string json = R"({"presetMidiValues":{},"next":17})";
	JsonDeserializer reader(reinterpret_cast<uint8_t*>(json.data()), json.size());
	CHECK(reader.match('{'));
	STRCMP_EQUAL("presetMidiValues", reader.readNextTagOrAttributeName());
	readParameterValueObject(reader, "presetMidiValues", [](uint32_t, int32_t) { FAIL("Empty table"); });
	STRCMP_EQUAL("next", reader.readNextTagOrAttributeName());
	CHECK_EQUAL(17, reader.readTagOrAttributeValueInt());
}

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
