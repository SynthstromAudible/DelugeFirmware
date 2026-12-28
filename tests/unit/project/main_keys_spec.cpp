#include "project/main_keys.h"
#include "serialization/parse_xml.h"
#include "serialization/schema/extras.h"
import deluge.serialization.value;

#include <initializer_list>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <cppspec.hpp>

using namespace deluge::project;
using deluge::serialization::Value;
using deluge::serialization::schema::Extras;

namespace {
/// The element @p name at the root of the XML @p text.
Value element(std::string_view text, std::string_view name) {
	return *deluge::serialization::parse_xml(text)->find(name);
}
std::string text_at(const Extras& kept, std::string_view key) {
	for (const auto& [k, v] : kept.entries()) {
		if (k == key) {
			return v.is_scalar() ? v.str() : std::string{"<not a scalar>"};
		}
	}
	return "<none>";
}
std::vector<std::string> keys_of(const Extras& kept) {
	std::vector<std::string> keys;
	for (const auto& entry : kept.entries()) {
		keys.push_back(entry.first);
	}
	return keys;
}
std::vector<std::string> keys_of(const Value& map) {
	std::vector<std::string> keys;
	for (const auto& entry : map.entries()) {
		keys.push_back(entry.first);
	}
	return keys;
}
} // namespace

// clang-format off
describe main_keys("main's keys next does not read", ${
	it("keeps a section's listed key and nothing else", _ {
		Extras kept;
		keep_main_keys(element(R"(<section id="2" colour="3" numRepeats="0"/>)", "section"), MainKeyHome::Section, kept);
		expect(keys_of(kept)).to_equal(std::vector<std::string>{"colour"});
		expect(text_at(kept, "colour")).to_equal(std::string{"3"});
	});

	it("ignores a key listed for another home", _ {
		Extras kept;
		keep_main_keys(element(R"(<section colour="3" chokeGroup="2"/>)", "section"), MainKeyHome::Drum, kept);
		expect(keys_of(kept)).to_equal(std::vector<std::string>{"chokeGroup"});
	});

	it("keeps the last of a key written twice", _ {
		auto section = Value::make_map();
		section.set("colour", Value::make_text("1"));
		section.set("colour", Value::make_text("7"));
		Extras kept;
		keep_main_keys(section, MainKeyHome::Section, kept);
		expect(keys_of(kept)).to_equal(std::vector<std::string>{"colour"});
		expect(text_at(kept, "colour")).to_equal(std::string{"7"});
	});

	it("keeps an empty value as written", _ {
		Extras kept;
		keep_main_keys(element(R"(<section colour=""/>)", "section"), MainKeyHome::Section, kept);
		expect(text_at(kept, "colour")).to_equal(std::string{""});
	});

	it("keeps an element with its children", _ {
		Extras kept;
		keep_main_keys(element(R"(<sampleRange rangeTopNote="60"><roundRobinAlternates><alternate fileName="a.wav"/><alternate fileName="b.wav"/></roundRobinAlternates></sampleRange>)", "sampleRange"),
		               MainKeyHome::SampleRange, kept);
		expect(keys_of(kept)).to_equal(std::vector<std::string>{"roundRobinAlternates"});
		expect(kept.entries()[0].second.is_scalar()).to_equal(false);
	});

	it("writes scalars as attributes and elements into the body, never over a key the piece holds", _ {
		Extras kept;
		kept.keep("colour", Value::make_text("5"));
		kept.keep("roundRobinAlternates", Value::make_map());
		auto attributes = Value::make_map();
		auto body = Value::make_map();
		write_main_keys(kept, MainKeyHome::SampleRange, attributes, body);
		expect(keys_of(attributes)).to_equal(std::vector<std::string>{});
		expect(keys_of(body)).to_equal(std::vector<std::string>{"roundRobinAlternates"});

		auto section_attributes = Value::make_map();
		section_attributes.set("colour", Value::make_text("9"));
		auto section_body = Value::make_map();
		write_main_keys(kept, MainKeyHome::Section, section_attributes, section_body);
		expect(keys_of(section_attributes)).to_equal(std::vector<std::string>{"colour"});
		expect(section_attributes.find("colour")->str()).to_equal(std::string{"9"});
		expect(keys_of(section_body)).to_equal(std::vector<std::string>{});
	});

	it("keeps and writes one element's keys nested under a name", _ {
		Extras kept;
		keep_main_keys_at(element(R"(<osc1 type="sample" loopCrossfadeMs="200"/>)", "osc1"), MainKeyHome::Oscillator, "osc1", kept);
		keep_main_keys_at(element(R"(<osc2 type="saw"/>)", "osc2"), MainKeyHome::Oscillator, "osc2", kept);
		expect(keys_of(kept)).to_equal(std::vector<std::string>{"osc1"});
		auto attributes = Value::make_map();
		auto body = Value::make_map();
		write_main_keys_at(kept, MainKeyHome::Oscillator, "osc1", attributes, body);
		expect(attributes.find("loopCrossfadeMs")->str()).to_equal(std::string{"200"});
		auto none = Value::make_map();
		write_main_keys_at(kept, MainKeyHome::Oscillator, "osc2", none, body);
		expect(keys_of(none)).to_equal(std::vector<std::string>{});
	});

	it("keeps main's value only when the read fell back, and gives it back while the state is the fallback", _ {
		Extras kept;
		keep_main_value("lpfMode", element(R"(<sound lpfMode="LPG"/>)", "sound"), "off", kept);
		expect(main_value_or(kept, "lpfMode", "off")).to_equal(std::string_view{"LPG"});
		expect(main_value_or(kept, "lpfMode", "hpf")).to_equal(std::string_view{"hpf"});

		Extras known;
		keep_main_value("lpfMode", element(R"(<sound lpfMode="off"/>)", "sound"), "off", known);
		expect(known.empty()).to_equal(true);
		Extras absent;
		keep_main_value("lpfMode", element(R"(<sound/>)", "sound"), "off", absent);
		expect(absent.empty()).to_equal(true);
	});

	it("forgets main's value once a write shows the user changed it", _ {
		Extras kept;
		keep_main_value("lpfMode", element(R"(<sound lpfMode="LPG"/>)", "sound"), "off", kept);
		expect(write_main_value(kept, "lpfMode", "hpf")).to_equal(std::string{"hpf"});
		expect(kept.empty()).to_equal(true);
		expect(write_main_value(kept, "lpfMode", "off")).to_equal(std::string{"off"});
	});

	it("drops a home's positional keys and keeps the rest", _ {
		Extras kept;
		kept.keep("noteLocks", Value::make_text("00000001"));
		kept.keep("lockParams", Value::make_map());
		kept.keep("colour", Value::make_text("1"));
		drop_positional(kept, MainKeyHome::NoteRow);
		expect(keys_of(kept)).to_equal(std::vector<std::string>{"colour"});
	});

	it("frees its store when the last entry is erased", _ {
		Extras kept;
		kept.keep("colour", Value::make_text("1"));
		expect(kept.erase("colour")).to_equal(true);
		expect(kept.empty()).to_equal(true);
		expect(kept.erase("colour")).to_equal(false);
	});

	it("lists no key twice within one home", _ {
		std::set<std::pair<MainKeyHome, std::string_view>> seen;
		for (const MainKey& row : kMainKeys) {
			expect(seen.insert({row.home, row.key}).second).to_equal(true);
		}
	});
	it("keeps a sound's oscillator, range and modulator keys and writes each back where it was", _ {
		const Value sound = element(R"(<sound mode="fm"><osc1 type="sample" loopCrossfadeMs="200"><sampleRanges><sampleRange rangeTopNote="60" velocityRangeMax="64" variantVolume="40"><zone startSamplePos="0"/><rrMode>2</rrMode><roundRobinAlternates><alternate fileName="b.wav"/></roundRobinAlternates></sampleRange><sampleRange variantVolume="30"><zone startSamplePos="0"/></sampleRange></sampleRanges></osc1><osc2 type="saw"/><modulator1 warp="3" ratio="0x40000000"/></sound>)", "sound");
		Extras kept;
		keep_sound_keys(sound, kept);

		const auto range = [](const char* top) {
			auto map = Value::make_map();
			if (top != nullptr) {
				map.set("rangeTopNote", Value::make_text(top));
			}
			map.set("fileName", Value::make_text("a.wav"));
			auto zone = Value::make_map();
			zone.set("startSamplePos", Value::make_text("0"));
			map.set("zone", std::move(zone));
			auto box = Value::make_map();
			box.set("sampleRange", std::move(map));
			return box;
		};
		auto osc1 = Value::make_map();
		osc1.set("type", Value::make_text("sample"));
		auto ranges = Value::make_array();
		ranges.append(range("60"));
		ranges.append(range(nullptr));
		osc1.set("sampleRanges", std::move(ranges));
		auto body = Value::make_map();
		body.set("osc1", std::move(osc1));
		body.set("osc2", Value::make_map());
		body.set("modulator1", Value::make_map());
		write_sound_keys(kept, body);

		const Value& written = *body.find("osc1");
		expect(keys_of(written)).to_equal(std::vector<std::string>{"type", "loopCrossfadeMs", "sampleRanges"});
		const Value& low = *written.find("sampleRanges")->items()[0].find("sampleRange");
		expect(keys_of(low)).to_equal(std::vector<std::string>{"rangeTopNote", "fileName", "velocityRangeMax",
		                                                       "variantVolume", "rrMode", "zone",
		                                                       "roundRobinAlternates"});
		const Value& high = *written.find("sampleRanges")->items()[1].find("sampleRange");
		expect(high.find("variantVolume")->str()).to_equal(std::string{"30"});
		expect(keys_of(*body.find("osc2"))).to_equal(std::vector<std::string>{});
		expect(body.find("modulator1")->find("warp")->str()).to_equal(std::string{"3"});
		expect(body.find("modulator1")->find("ratio")->str()).to_equal(std::string{"0x40000000"});
	});

	it("writes no range's keys onto a range whose top note moved", _ {
		const Value sound = element(R"(<sound><osc1 type="sample"><sampleRanges><sampleRange rangeTopNote="60" variantVolume="40"><zone/></sampleRange><sampleRange><zone/></sampleRange></sampleRanges></osc1></sound>)", "sound");
		Extras kept;
		keep_sound_keys(sound, kept);
		auto moved = Value::make_map();
		moved.set("rangeTopNote", Value::make_text("62"));
		auto box = Value::make_map();
		box.set("sampleRange", std::move(moved));
		auto ranges = Value::make_array();
		ranges.append(std::move(box));
		auto osc1 = Value::make_map();
		osc1.set("sampleRanges", std::move(ranges));
		auto body = Value::make_map();
		body.set("osc1", std::move(osc1));
		write_sound_keys(kept, body);
		expect(body.find("osc1")->find("sampleRanges")->items()[0].find("sampleRange")->find("variantVolume")).to_be_null();
	});

	it("writes a single range's keys on its oscillator", _ {
		const Value sound = element(R"(<sound><osc1 type="sample" fileName="a.wav" velocityRangeMin="5" rrMode="1"><zone startSamplePos="0"/></osc1></sound>)", "sound");
		Extras kept;
		keep_sound_keys(sound, kept);
		auto osc1 = Value::make_map();
		osc1.set("fileName", Value::make_text("a.wav"));
		osc1.set("zone", Value::make_map());
		auto body = Value::make_map();
		body.set("osc1", std::move(osc1));
		write_sound_keys(kept, body);
		expect(keys_of(*body.find("osc1"))).to_equal(std::vector<std::string>{"fileName", "velocityRangeMin", "rrMode", "zone"});
	});
	it("keeps a sound's effects keys and its default params' saturation", _ {
		const Value sound = element(R"(<sound distortionMode="1" polyphonic="poly"><defaultParams saturation="0x20000000" volume="0x10000000"/></sound>)", "sound");
		Extras kept;
		keep_sound_keys(sound, kept);
		auto attributes = Value::make_map();
		write_main_keys(kept, MainKeyHome::Effects, attributes, attributes);
		expect(keys_of(attributes)).to_equal(std::vector<std::string>{"distortionMode"});
		auto params = Value::make_map();
		write_main_keys_at(kept, MainKeyHome::Params, "defaultParams", params, params);
		expect(keys_of(params)).to_equal(std::vector<std::string>{"saturation"});
	});

	it("drops a nested set's timed keys and leaves the rest", _ {
		const Value clip = element(R"(<params saturation="0x10000000"/>)", "params");
		Extras kept;
		keep_main_keys_at(clip, MainKeyHome::Params, "params", kept);
		kept.keep("other", Value::make_text("1"));
		drop_positional_at(kept, MainKeyHome::Params, "params");
		expect(kept.holds("params")).to_equal(false);
		expect(kept.holds("other")).to_equal(true);
	});
	it("names main's own new values of the keys next reads with a fallback, and nothing else", _ {
		expect(is_main_value(MainKeyHome::Sound, "mode", "va")).to_equal(true);
		expect(is_main_value(MainKeyHome::Sound, "lpfMode", "LPG")).to_equal(true);
		expect(is_main_value(MainKeyHome::Effects, "modFXType", "trio")).to_equal(true);
		expect(is_main_value(MainKeyHome::Oscillator, "loopMode", "4")).to_equal(true);
		expect(is_main_value(MainKeyHome::Sound, "lpfMode", "an")).to_equal(false);
		expect(is_main_value(MainKeyHome::Sound, "lpfMode", "\t\t")).to_equal(false);
		expect(is_main_value(MainKeyHome::Sound, "mode", "trio")).to_equal(false);
		expect(is_main_value(MainKeyHome::Effects, "distortionMode", "1")).to_equal(false);
	});
	context("a sample range's kept keys follow its span", _ {
		const char* two_ranges = R"(<sound><osc1 type="sample"><sampleRanges><sampleRange rangeTopNote="60" variantVolume="40"><zone/></sampleRange><sampleRange variantVolume="30"><zone/></sampleRange></sampleRanges></osc1></sound>)";
		const auto written = [](std::initializer_list<const char*> tops) {
			auto ranges = Value::make_array();
			for (const char* top : tops) {
				auto map = Value::make_map();
				if (top != nullptr) {
					map.set("rangeTopNote", Value::make_text(top));
				}
				map.set("zone", Value::make_map());
				auto box = Value::make_map();
				box.set("sampleRange", std::move(map));
				ranges.append(std::move(box));
			}
			auto osc1 = Value::make_map();
			osc1.set("sampleRanges", std::move(ranges));
			auto body = Value::make_map();
			body.set("osc1", std::move(osc1));
			return body;
		};
		const auto volumes = [](const Value& body) {
			std::vector<std::string> found;
			for (const Value& item : body.find("osc1")->find("sampleRanges")->items()) {
				const Value* volume = item.find("sampleRange")->find("variantVolume");
				found.emplace_back(volume != nullptr ? volume->str() : "-");
			}
			return found;
		};

		it("gives a range inserted above the top range none of the top range's keys", _ {
			Extras kept;
			keep_sound_keys(element(two_ranges, "sound"), kept);
			Value body = written({"60", "72", nullptr});
			write_sound_keys(kept, body);
			expect(volumes(body)).to_equal(std::vector<std::string>{"40", "-", "-"});
		});

		it("gives the range below a deleted top range none of its keys", _ {
			Extras kept;
			keep_sound_keys(element(R"(<sound><osc1 type="sample"><sampleRanges><sampleRange rangeTopNote="48" variantVolume="20"><zone/></sampleRange><sampleRange rangeTopNote="60" variantVolume="40"><zone/></sampleRange><sampleRange variantVolume="30"><zone/></sampleRange></sampleRanges></osc1></sound>)", "sound"), kept);
			Value body = written({"48", nullptr});
			write_sound_keys(kept, body);
			expect(volumes(body)).to_equal(std::vector<std::string>{"20", "-"});
		});

		it("keeps an inline range's keys off the ranges a split makes", _ {
			Extras kept;
			keep_sound_keys(element(R"(<sound><osc1 type="sample" fileName="a.wav" variantVolume="40"><zone/></osc1></sound>)", "sound"), kept);
			Value body = written({"60", nullptr});
			write_sound_keys(kept, body);
			expect(volumes(body)).to_equal(std::vector<std::string>{"-", "-"});
			expect(body.find("osc1")->find("variantVolume")).to_be_null();
		});

		it("writes the keys of two ranges sharing a top note on each", _ {
			Extras kept;
			keep_sound_keys(element(R"(<sound><osc1 type="sample"><sampleRanges><sampleRange rangeTopNote="60" variantVolume="20"><zone/></sampleRange><sampleRange rangeTopNote="60" variantVolume="40"><zone/></sampleRange><sampleRange><zone/></sampleRange></sampleRanges></osc1></sound>)", "sound"), kept);
			Value body = written({"60", "60", nullptr});
			write_sound_keys(kept, body);
			expect(volumes(body)).to_equal(std::vector<std::string>{"20", "40", "-"});
		});
	});
});

CPPSPEC_SPEC(main_keys)
