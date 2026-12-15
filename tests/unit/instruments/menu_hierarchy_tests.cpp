// The menus the firmware shows in each of its sound editor's contexts, walked as its submenus show them: each item
// whose isRelevant() is true, by its l10n name and the names getName() shows it by, with a selection's options. Each
// context is walked again with each selection it shows set to each of its values, so what an item shows in any of them
// counts. The website's menu hierarchies page (website/scripts/generate-menu-hierarchies.mjs) is checked against this
// by website/scripts/verify-menu-hierarchies.mjs: run the test with DELUGE_MENU_HIERARCHY_DUMP set to a file to write.
#include "CppUTest/TestHarness.h"
#include "firmware_host.h"
#include "gui/l10n/l10n.h"
#include "gui/menu_item/enumeration.h"
#include "gui/menu_item/selection.h"
#include "gui/menu_item/submenu.h"
#include "gui/ui/menus.h"
#include "gui/ui/sound_editor.h"
#include "gui/ui/ui.h"
#include "gui/views/audio_clip_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/performance_view.h"
#include "gui/views/session_view.h"
#include "instruments.h"
#include "model/instrument/cv_instrument.h"
#include "storage/storage_manager.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

using deluge::gui::MenuItem;
using deluge::gui::menu_item::Enumeration;
using deluge::gui::menu_item::Selection;
using deluge::gui::menu_item::Submenu;

namespace {
// A submenu's items, which only it and its subclasses name.
struct SubmenuItems : Submenu {
	using Submenu::items;
};
// What an enumeration writes when its value is set, which only it and its subclasses call.
struct EnumerationWrite : Enumeration {
	using Enumeration::writeCurrentValue;
};
void write(Enumeration& enumeration) {
	(enumeration.*(&EnumerationWrite::writeCurrentValue))();
}

std::string quoted(std::string_view text) {
	std::string out = "\"";
	for (char c : text) {
		if (c == '"' || c == '\\') {
			out += '\\';
		}
		out += c;
	}
	return out + "\"";
}

// What the firmware shows of an item in any of the states walked: its name as its l10n string gives it (label), the
// names it was shown by (getName(), which some items work out from what they edit), and a submenu's relevant items or
// a selection's options.
struct Shown {
	std::string label;
	std::vector<std::string> names;
	std::vector<std::string> options;
	std::vector<Shown> children;
	bool submenu = false;

	static void addOnce(std::vector<std::string>& into, std::string_view value) {
		for (auto const& existing : into) {
			if (existing == value) {
				return;
			}
		}
		into.emplace_back(value);
	}
	Shown& child(std::string_view child_label) {
		for (Shown& existing : children) {
			if (existing.label == child_label) {
				return existing;
			}
		}
		children.push_back(Shown{.label = std::string{child_label}});
		return children.back();
	}
	[[nodiscard]] std::string json() const {
		std::string out = "{\"label\":" + quoted(label) + ",\"names\":[";
		for (size_t i = 0; i < names.size(); i++) {
			out += (i != 0 ? "," : "") + quoted(names[i]);
		}
		out += "]";
		if (submenu) {
			out += ",\"children\":[";
			for (size_t i = 0; i < children.size(); i++) {
				out += (i != 0 ? "," : "") + children[i].json();
			}
			out += "]";
		}
		else if (!options.empty()) {
			out += ",\"options\":[";
			for (size_t i = 0; i < options.size(); i++) {
				out += (i != 0 ? "," : "") + quoted(options[i]);
			}
			out += "]";
		}
		return out + "}";
	}
};

// Walks item as the firmware shows it now into shown, and lists the enumerations it shows, whose values can change
// what else it shows. A submenu reached again inside itself, as the patch cable menus reach each other, isn't entered
// again.
// NOLINTNEXTLINE(misc-no-recursion)
void walk(MenuItem* item, Shown& shown, std::vector<MenuItem*>& path, std::vector<Enumeration*>* enumerations) {
	Shown::addOnce(shown.names, item->getName());
	for (MenuItem* above : path) {
		if (above == item) {
			return;
		}
	}
	if (item->isSubmenu()) {
		shown.submenu = true;
		path.push_back(item);
		// Where the sound editor is once this submenu is entered, which some items' relevance reads
		const auto depth =
		    static_cast<uint8_t>(std::min<size_t>(path.size() - 1, SoundEditor::kNavigationRecordSize - 1));
		soundEditor.navigationDepth = depth;
		soundEditor.menuItemNavigationRecord[depth] = item;
		auto& items = static_cast<Submenu&>(*item).*(&SubmenuItems::items);
		for (MenuItem* child : items) {
			if (!child->isRelevant(soundEditor.currentModControllable, soundEditor.currentSourceIndex)) {
				continue;
			}
			// Items made at runtime, e.g. the community features', have no l10n name: they're known by getName(). Items
			// sharing one, e.g. "Record to sample *", are told apart by their place among those sharing it.
			std::string label{deluge::l10n::getView(child->name)};
			if (label.empty()) {
				label = child->getName();
			}
			else if (std::ranges::count_if(items, [&](MenuItem* other) { return other->name == child->name; }) > 1) {
				label += " #"
				         + std::to_string(
				             std::ranges::count_if(items.begin(), std::ranges::find(items, child),
				                                   [&](MenuItem* other) { return other->name == child->name; }));
			}
			walk(child, shown.child(label), path, enumerations);
		}
		path.pop_back();
		soundEditor.navigationDepth = path.empty() ? 0 : static_cast<uint8_t>(path.size() - 1);
		return;
	}
	if (auto* selection = dynamic_cast<Selection*>(item)) {
		bool offers_wavetable = false;
		for (std::string_view option : selection->getOptions()) {
			Shown::addOnce(shown.options, option);
			offers_wavetable =
			    offers_wavetable || option == deluge::l10n::getView(deluge::l10n::String::STRING_FOR_WAVETABLE);
		}
		// An oscillator's type is set directly (MenuDump::addEachSound()): writing DX7 starts the DX engine, which
		// takes memory the tests' allocator doesn't give (allocMaxSpeed()).
		if (offers_wavetable) {
			return;
		}
	}
	if (auto* enumeration = dynamic_cast<Enumeration*>(item); enumeration != nullptr && enumerations != nullptr) {
		for (Enumeration* listed : *enumerations) {
			if (listed == enumeration) {
				return;
			}
		}
		enumerations->push_back(enumeration);
	}
}

// The grain and trio mod-FX, whose processors a sound frees with delete: the firmware's delete gives the memory back
// to its allocator (memory/operators.cpp), which the tests don't build, so the tests' allocator would count it as kept.
bool isFreedWithDelete(Selection& selection, int32_t option) {
	auto options = selection.getOptions();
	if (option >= static_cast<int32_t>(options.size())) {
		return false;
	}
	using enum deluge::l10n::String;
	return options[option] == deluge::l10n::getView(STRING_FOR_GRAIN)
	       || options[option] == deluge::l10n::getView(STRING_FOR_TRIO);
}

// The firmware's menus in each context the sound editor opens in, as the JSON the website's check reads.
class MenuDump {
public:
	// The root menu the sound editor opens on for clip in the current UI and UI mode, as pressing SELECT opens it, and
	// what it shows with each value of each enumeration it shows set in turn, as a user could set it.
	// The settings aren't set in turn: some act on the hardware as they're written, e.g. the emulated display.
	void add(char const* tree, Clip* clip, bool setEachValue = true) {
		CHECK(soundEditor.setup(clip, nullptr, 0));
		MenuItem* root = soundEditor.menuItemNavigationRecord[0];
		Shown& shown = treeFor(tree, root);
		std::vector<MenuItem*> path;
		std::vector<Enumeration*> enumerations;
		walk(root, shown, path, setEachValue ? &enumerations : nullptr);
		for (Enumeration* enumeration : enumerations) {
			enumeration->readCurrentValue();
			const int32_t value = enumeration->getValue();
			const auto size = static_cast<int32_t>(enumeration->size());
			auto* selection = dynamic_cast<Selection*>(enumeration);
			for (int32_t other = 0; other < size; other++) {
				if (other == value || (selection != nullptr && isFreedWithDelete(*selection, other))) {
					continue;
				}
				enumeration->setValue(other);
				write(*enumeration);
				walk(root, shown, path, nullptr);
			}
			enumeration->setValue(value);
			write(*enumeration);
		}
	}
	// A sound's menus in each synth mode, with both its oscillators of each type.
	void addEachSound(char const* tree, Clip* clip, Sound& sound) {
		const SynthMode synth_mode = sound.synthMode;
		const OscType types[] = {sound.sources[0].oscType, sound.sources[1].oscType};
		for (int32_t mode = 0; mode < kNumSynthModes; mode++) {
			for (int32_t type = 0; type < kNumOscTypes; type++) {
				sound.synthMode = static_cast<SynthMode>(mode);
				sound.sources[0].oscType = static_cast<OscType>(type);
				sound.sources[1].oscType = static_cast<OscType>(type);
				add(tree, clip);
			}
		}
		sound.synthMode = synth_mode;
		sound.sources[0].oscType = types[0];
		sound.sources[1].oscType = types[1];
	}
	[[nodiscard]] std::string json() const {
		std::string out = "{\"trees\":{\n";
		for (size_t i = 0; i < trees_.size(); i++) {
			out += (i != 0 ? ",\n" : "") + quoted(trees_[i].first) + ":" + trees_[i].second.json();
		}
		return out + "\n}}\n";
	}

private:
	Shown& treeFor(char const* tree, MenuItem* root) {
		for (auto& [name, shown] : trees_) {
			if (name == tree) {
				return shown;
			}
		}
		trees_.emplace_back(tree, Shown{.label = std::string{deluge::l10n::getView(root->name)}});
		return trees_.back().second;
	}
	std::vector<std::pair<std::string, Shown>> trees_;
};

void openOn(UI* root, Song* song, Clip* clip, uint32_t mode = UI_MODE_NONE) {
	firmware_host::showNoUI();
	deluge::gui::setRootUILowLevel(root);
	song->setCurrentClip(clip);
	currentUIMode = mode;
}
} // namespace

TEST_GROUP(MenuHierarchyTests){};

TEST(MenuHierarchyTests, EachContextsMenusAreWalkedAsTheFirmwareShowsThem) {
	Instruments instruments;
	Song* song = instruments.song;
	MenuDump dump;
	Drum* midi_drum = StorageManager::createNewDrum(DrumType::MIDI);
	Drum* gate_drum = StorageManager::createNewDrum(DrumType::GATE);
	CHECK(midi_drum != nullptr);
	CHECK(gate_drum != nullptr);
	instruments.kit->addDrum(midi_drum);
	instruments.kit->addDrum(gate_drum);
	InstrumentClip* midi_clip = instruments.addMidiClip();
	InstrumentClip* cv_clip = instruments.addCvClip();

	auto* cv = static_cast<CVInstrument*>(cv_clip->output);
	const int32_t cv_channel = cv->getChannel();
	const AudioInputChannel audio_input = instruments.audio->inputChannel;

	// As a new song has them with nothing connected, then with what shows the rest: a USB host in a multitrack session
	// (the tracks' USB bus), the line input plugged in (each input channel as an oscillator), a CV instrument on both
	// channels (its CV 2 source) and the audio clip recording another track (which track).
	for (bool alternate : {false, true}) {
		firmware_host::usbMultitrackSession() = alternate;
		AudioEngine::lineInPluggedIn = alternate;
		cv->setChannel(alternate ? CVInstrumentMode::both : cv_channel);
		instruments.audio->inputChannel = alternate ? AudioInputChannel::SPECIFIC_OUTPUT : audio_input;

		openOn(&instrumentClipView, song, instruments.synth_clip);
		dump.addEachSound("synthSoundMenu", instruments.synth_clip, *instruments.synth);

		instruments.kit->selectedDrum = instruments.drum;
		instruments.kit_clip->affectEntire = false;
		soundEditor.setupKitGlobalFXMenu = false;
		openOn(&instrumentClipView, song, instruments.kit_clip);
		dump.addEachSound("kitSoundDrumMenu", instruments.kit_clip, *instruments.drum);

		instruments.kit_clip->affectEntire = true;
		soundEditor.setupKitGlobalFXMenu = true;
		dump.add("kitFxMenu", instruments.kit_clip);
		instruments.kit_clip->affectEntire = false;
		soundEditor.setupKitGlobalFXMenu = false;

		instruments.kit->selectedDrum = midi_drum;
		dump.add("kitMidiDrumMenu", instruments.kit_clip);
		instruments.kit->selectedDrum = gate_drum;
		dump.add("kitGateDrumMenu", instruments.kit_clip);
		instruments.kit->selectedDrum = instruments.drum;

		openOn(&instrumentClipView, song, instruments.synth_clip, UI_MODE_NOTES_PRESSED);
		dump.add("noteEditorMenu", instruments.synth_clip);
		// The row editor edits the row whose audition pad is held
		openOn(&instrumentClipView, song, instruments.synth_clip, UI_MODE_AUDITIONING);
		soundEditor.selectedNoteRow = true;
		dump.add("noteRowEditorMenu", instruments.synth_clip);
		soundEditor.selectedNoteRow = false;

		openOn(&instrumentClipView, song, midi_clip);
		dump.add("midiInstrumentMenu", midi_clip);
		openOn(&instrumentClipView, song, cv_clip);
		dump.add("cvInstrumentMenu", cv_clip);

		openOn(&audioClipView, song, instruments.audio_clip);
		dump.add("audioClipMenu", instruments.audio_clip);

		openOn(&sessionView, song, nullptr);
		dump.add("songMenu", nullptr);
		openOn(&performanceView, song, nullptr);
		dump.add("performFxMenu", nullptr);
		openOn(&instrumentClipView, song, instruments.synth_clip);
		firmware_host::showNoUI();
		dump.add("settingsMenu", nullptr, false);
	}
	firmware_host::usbMultitrackSession() = false;
	AudioEngine::lineInPluggedIn = false;
	cv->setChannel(cv_channel);
	instruments.audio->inputChannel = audio_input;

	firmware_host::showNoUI();
	currentUIMode = UI_MODE_NONE;
	soundEditor.currentSound = nullptr;
	soundEditor.currentModControllable = nullptr;
	soundEditor.currentParamManager = nullptr;
	soundEditor.currentArpSettings = nullptr;
	soundEditor.currentMultiRange = nullptr;
	soundEditor.menuItemNavigationRecord[0] = nullptr;
	soundEditor.navigationDepth = 0;

	if (char const* file = std::getenv("DELUGE_MENU_HIERARCHY_DUMP")) {
		FILE* out = std::fopen(file, "w");
		CHECK(out != nullptr);
		const std::string json = dump.json();
		std::fwrite(json.data(), 1, json.size(), out);
		std::fclose(out);
	}
}
