// host_effect_settings <song> — a host owner's effects through its chain. For every kit and audio track of a corpus
// song and for its master, every legal value of every effect setting goes through SetEffectSetting: after each the
// owner's state reads the value back, its chain is coherent (each slot the encoding of the owner's state) and its
// render copy is its state; then the old value is restored. A magnitude leg moves the song's tick magnitude on by one
// and edits a kit's and the master's chain: the delay's and sidechain's sync levels must not move. A round-trip leg
// changes a filter mode and a compressor attack on a kit and the master, saves the song, reads it back and finds both.
// Prints `HOST-EFFECTS OK=<n> FAIL=<n>` and each failure as `HOST-EFFECTS-FAIL <song> <owner> <path> <value>: <why>`.
// Exit: 0 every check holds; 1 the file does not load; 2 usage/IO; 3 a check fails.

#include "definitions_cxx.hpp"
#include "effects/mod_fx.h"
#include "effects/plugin.h"
#include "effects/settings.h"
#include "effects/words.h"
#include "memory/general_memory_allocator.h"
#include "memory/heaps.h"
#include "model/edits/edit.h"
#include "model/edits/set_effect_setting.h"
#include "model/fx/chain_params.h"
#include "model/fx/effects_owner.h"
#include "model/fx/master_channel.h"
#include "model/instrument/kit.h"
#include "model/mod_controllable/delay_type.h"
#include "model/output.h"
#include "model/project_bridge/chain_bridge.h"
#include "model/project_bridge/mapping_bridge.h"
#include "model/project_bridge/param_held.h"
#include "model/project_bridge/slot_bridge.h"
#include "model/project_bridge/song_serialization.h"
#include "model/song/song.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param_manager.h"
#include "plugin/types/setting.h"
#include "processing/audio_output.h"
#include "project/fx_chain.h"
#include "project/lane_write_scope.h"
#include "project/song_settings.h"
#include "scenarios/drivers/driver.h"
#include "scenarios/drivers/tree_load.h"
#include "scenarios/slot_coherence.h"
import deluge.serialization.value;
#include "storage/document_format.h"
#include "storage/storage_manager.h"
#include "storage/value_tree_deserializer.h"

#include "support/current_song.h"
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <ratio>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>
import deluge.dsp.core;

using deluge::effects::LpfMode;

using namespace deluge;

namespace {

using deluge::project::ChainAddress;
using deluge::scenarios::driver::Io;
using deluge::serialization::Value;

Io io{};
const char* songName = "";
int ok = 0;
int failed = 0;

/// A song for a file to be loaded into.
Song* freshSong() {
	void* memory = GeneralMemoryAllocator::get().alloc(sizeof(Song));
	Song* song = new (memory) Song();
	song->paramManager.setupUnpatched();
	deluge::model::initGlobalParams(&song->paramManager);
	return song;
}

/// The song in @p bytes (of @p format), loaded as the app loads a song; nullptr on a load failure.
Song* loadSong(std::string_view bytes, deluge::storage::DocumentFormat format) {
	Song* song = freshSong();
	std::optional<deluge::serialization::Value> tree = parseDocument(bytes, format);
	if (!tree) {
		return nullptr;
	}
	deluge::storage::ValueTreeDeserializer adapter(*tree, sourceFormatOf(format));
	Error e = openTreeFile(adapter, "song", format);
	if (e == Error::NONE) {
		e = deluge::bridge::loadSong(*song, adapter);
	}
	if (e != Error::NONE) {
		return nullptr;
	}
	deluge::test::make_current(song);
	song->setCurrentClip(nullptr);
	return song;
}

/// One host owner of the song: its chain's address and a name for the prints.
struct HostOwner {
	ChainAddress address;
	std::string name;
};

/// The song's kits and audio tracks, then its master.
std::vector<HostOwner> hostOwners(Song& song) {
	std::vector<HostOwner> owners;
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		if ((output->type == OutputType::KIT || output->type == OutputType::AUDIO) && output->id()) {
			owners.push_back(
			    {.address = {.kind = ChainAddress::Kind::OUTPUT, .id = *output->id()},
				 .name = (output->type == OutputType::KIT ? "kit " : "audio ") + std::to_string(*output->id())});
		}
	}
	owners.push_back({.address = {.kind = ChainAddress::Kind::SONG}, .name = "master"});
	return owners;
}

void fail(const HostOwner& owner, std::string_view path, const Value& value, const std::string& why) {
	std::fprintf(io.err, "HOST-EFFECTS-FAIL %s %s %.*s %s: %s\n", songName, owner.name.c_str(),
	             static_cast<int>(path.size()), path.data(), value.is_scalar() ? value.str().c_str() : "?",
	             why.c_str());
	failed++;
}

/// @brief Set @p path of @p owner's effects to @p value through its Edit, as the app applies an Edit in a job of its
///        own: the job's end publishes the lanes the Edit marked and clears the marks, so a later Edit matches only
///        the collections it marks.
Error setEffect(Song& song, const HostOwner& owner, std::string_view path, const Value& value) {
	deluge::edits::Context ctx{song, song.project};
	deluge::edits::SetEffectSetting edit{owner.address, std::string(path), value};
	const Error error = deluge::edits::apply(ctx, edit);
	deluge::modulation::publishDirtyLanes(true);
	return error;
}

/// The legal values of @p row worth setting, given the owner's @p current value: an integer row's ends and the current
/// value, a choice row's every name, a bool's both.
std::vector<Value> legalValues(const deluge::plugin::SettingInfo& row, const std::optional<Value>& current) {
	using Kind = deluge::plugin::SettingKind;
	std::vector<Value> values;
	switch (row.kind) {
	case Kind::Integer:
		values.push_back(Value::make_integer(row.min));
		values.push_back(Value::make_integer(row.max));
		if (current) {
			values.push_back(*current);
		}
		break;
	case Kind::Choice:
		for (std::string_view name : row.choices) {
			values.push_back(Value::make_text(std::string(name)));
		}
		break;
	case Kind::Bool:
		values.push_back(Value::make_integer(0));
		values.push_back(Value::make_integer(1));
		break;
	case Kind::Structured:
	case Kind::Text:
		break;
	}
	return values;
}

/// Every legal value of every effect setting on @p owner, each restored after.
void settingLegs(Song& song, const HostOwner& owner) {
	std::optional<deluge::model::EffectsOwner> runtime = deluge::bridge::chainAt(owner.address, song);
	if (!runtime) {
		fail(owner, "-", Value::make_text("-"), "no owner at its address");
		return;
	}
	for (const deluge::plugin::SettingInfo& row : deluge::effects::kEffectSettings) {
		const std::optional<Value> original = deluge::effects::effect_setting_value(runtime->effects(), row.path);
		for (const Value& value : legalValues(row, original)) {
			if (const Error error = setEffect(song, owner, row.path, value); error != Error::NONE) {
				fail(owner, row.path, value, "refused (" + std::to_string(static_cast<int>(error)) + ")");
				continue;
			}
			const std::optional<Value> landed = deluge::effects::effect_setting_value(runtime->effects(), row.path);
			if (!landed || landed->str() != value.str()) {
				fail(owner, row.path, value, "reads back " + (landed ? landed->str() : std::string("nothing")));
			}
			else if (const std::string what = deluge::harness::chainIncoherence(song); !what.empty()) {
				fail(owner, row.path, value, what);
			}
			else if (!(runtime->binding->renderEffects() == runtime->effects())) {
				fail(owner, row.path, value, "the render copy differs");
			}
			else {
				ok++;
			}
		}
		if (original && setEffect(song, owner, row.path, *original) != Error::NONE) {
			fail(owner, row.path, *original, "the old value is refused");
		}
	}
}

/// The song's first kit, if it has one, and its master: the owners the magnitude and round-trip legs edit.
std::vector<HostOwner> kitAndMaster(const std::vector<HostOwner>& owners) {
	std::vector<HostOwner> chosen;
	for (const HostOwner& owner : owners) {
		if (owner.name.starts_with("kit")) {
			chosen.push_back(owner);
			break;
		}
	}
	chosen.push_back(owners.back());
	return chosen;
}

/// The song's tick magnitude moves on by one, as a tempo-scale change moves it; an edit of a kit's and the master's
/// chain then leaves their delay's and sidechain's sync levels as they were.
void magnitudeLeg(Song& song, const std::vector<HostOwner>& owners) {
	{
		const deluge::project::DefaultWriteScope seed{
		    deluge::project::LaneWrite::Load}; // the song's seed: no step holds it
		deluge::project::SongSettings written = song.settings();
		written.clock_scale++;
		song.writeSettings(written);
	}
	for (const HostOwner& owner : kitAndMaster(owners)) {
		std::optional<deluge::model::EffectsOwner> runtime = deluge::bridge::chainAt(owner.address, song);
		const deluge::effects::EffectStates before = runtime->effects();
		const Value level = Value::make_integer(static_cast<int32_t>(before.delay.sync_level));
		const Value sidechain = Value::make_integer(static_cast<int32_t>(before.sidechain.sync_level));
		const Value mode = *deluge::effects::effect_setting_value(before, "lpfMode");
		if (setEffect(song, owner, "delay/syncLevel", level) != Error::NONE
		    || setEffect(song, owner, "sidechain/syncLevel", sidechain) != Error::NONE
		    || setEffect(song, owner, "lpfMode", mode) != Error::NONE) {
			fail(owner, "magnitude", level, "refused");
		}
		else if (runtime->effects().delay.sync_level != before.delay.sync_level
		         || runtime->effects().sidechain.sync_level != before.sidechain.sync_level) {
			fail(owner, "magnitude", level, "a sync level moved with the magnitude");
		}
		else if (const std::string what = deluge::harness::chainIncoherence(song); !what.empty()) {
			// Each slot is written at the magnitude it records, whatever the song's is now.
			fail(owner, "magnitude", level, what);
		}
		else {
			ok++;
		}
	}
	{
		const deluge::project::DefaultWriteScope seed{
		    deluge::project::LaneWrite::Load}; // the song's seed: no step holds it
		deluge::project::SongSettings written = song.settings();
		written.clock_scale--;
		song.writeSettings(written);
	}
}

/// @p song saved as JSON and read back, as the app saves and loads a song; nullptr (after printing why) when the save
/// writes nothing or does not load.
Song* savedAndReloaded(Song& song) {
	constexpr uint32_t kCap = 16u * 1024 * 1024;
	std::vector<char> saved(kCap);
	song.setCurrentClip(nullptr);
	deluge::scenarios::driver::beginCapture(smJsonSerializer);
	deluge::bridge::saveSong(song, smJsonSerializer);
	const long length = deluge::scenarios::driver::endCapture(smJsonSerializer, saved.data(), kCap);
	if (length <= 0) {
		std::fprintf(io.err, "HOST-EFFECTS-FAIL %s: the save wrote nothing\n", songName);
		return nullptr;
	}
	Song* reloaded =
	    loadSong(std::string_view(saved.data(), static_cast<size_t>(length)), deluge::storage::DocumentFormat::JSON);
	if (reloaded == nullptr) {
		std::fprintf(io.err, "HOST-EFFECTS-FAIL %s: the save does not load\n", songName);
	}
	return reloaded;
}

/// A filter mode and a compressor attack changed on a kit and the master survive a save and a reload. A kit's
/// compressor threshold, whose render follows its param, saves as its setting whatever the render last applied.
int roundTripLeg(Song& song, const std::vector<HostOwner>& owners) {
	const std::vector<HostOwner> edited = kitAndMaster(owners);
	constexpr int32_t kAttack = 0x23456789;
	for (const HostOwner& owner : edited) {
		if (setEffect(song, owner, "lpfMode", Value::make_text("SVF_Notch")) != Error::NONE
		    || setEffect(song, owner, "audioCompressor/attack", Value::make_integer(kAttack)) != Error::NONE) {
			fail(owner, "round trip", Value::make_text("-"), "refused");
		}
	}
	// The kit's render threshold moved off its setting, as the render moves it to the param each block.
	std::vector<std::pair<HostOwner, int32_t>> thresholds;
	for (const HostOwner& owner : edited) {
		std::optional<deluge::model::EffectsOwner> runtime = deluge::bridge::chainAt(owner.address, song);
		if (owner.address.kind == ChainAddress::Kind::OUTPUT && runtime.has_value()) {
			const int32_t setting = runtime->effects().compressor.threshold.raw();
			runtime->core->compressor().dsp().set_threshold(
			    deluge::dsp::Q<31>::from_raw(setting == 0x40000000 ? 0x20000000 : 0x40000000));
			thresholds.emplace_back(owner, setting);
		}
	}
	Song* reloaded = savedAndReloaded(song);
	if (reloaded == nullptr) {
		return 3;
	}
	for (const HostOwner& owner : edited) {
		std::optional<deluge::model::EffectsOwner> runtime = deluge::bridge::chainAt(owner.address, *reloaded);
		if (!runtime) {
			fail(owner, "round trip", Value::make_text("-"), "gone after the reload");
		}
		else if (runtime->effects().filter.lpf_mode != LpfMode::SvfNotch
		         || runtime->effects().compressor.attack.raw() != kAttack) {
			fail(owner, "round trip", Value::make_text("-"), "a change did not survive the reload");
		}
		else {
			ok++;
		}
	}
	for (const auto& [owner, setting] : thresholds) {
		std::optional<deluge::model::EffectsOwner> runtime = deluge::bridge::chainAt(owner.address, *reloaded);
		if (!runtime || runtime->effects().compressor.threshold.raw() != setting) {
			fail(owner, "round trip", Value::make_integer(setting),
			     "the compressor threshold saved is not its setting");
		}
		else {
			ok++;
		}
	}
	return 0;
}

/// The cost of a host Edit on the host: 1,000 SetEffectSetting applies on the master, alternating a filter mode, as
/// `HOST-EFFECTS-COST us_per_edit=<n>` (evidence, not checked).
void costLeg(Song& song) {
	const HostOwner owner{.address = {.kind = ChainAddress::Kind::SONG}, .name = "master"};
	const Value modes[] = {Value::make_text("SVF_Notch"), Value::make_text("24dB")};
	constexpr int kEdits = 1000;
	const auto start = std::chrono::steady_clock::now();
	for (int i = 0; i < kEdits; ++i) {
		std::ignore = setEffect(song, owner, "lpfMode", modes[i % 2]);
	}
	const auto elapsed = std::chrono::steady_clock::now() - start;
	std::fprintf(io.out, "HOST-EFFECTS-COST us_per_edit=%.1f\n",
	             std::chrono::duration<double, std::micro>(elapsed).count() / kEdits);
}

/// A mod FX type whose ring cannot be allocated, set on the master by its Edit: the Edit takes it, the record and the
/// owner's state both name it (the audio passes through until a later effects edit takes a ring), and the song stays
/// coherent.
void ringFailureLeg(Song& song) {
	const HostOwner owner{.address = {.kind = ChainAddress::Kind::SONG}, .name = "master"};
	deluge::model::MasterChannel& master = song.live.master_channel;
	const Value none = Value::make_text("none");
	if (setEffect(song, owner, "modFXType", none) != Error::NONE) {
		fail(owner, "modFXType", none, "refused");
		return;
	}
	constexpr std::size_t kRingBytes = deluge::effects::ModFx::Kernel::kRingFrames * sizeof(deluge::dsp::StereoSample);
	deluge::memory::failNextAllocationOfSize(kRingBytes);
	const Value chorus = Value::make_text("chorus");
	const Error error = setEffect(song, owner, "modFXType", chorus);
	const bool injected = !deluge::memory::allocationFailurePending();
	if (!injected) {
		fail(owner, "modFXType", chorus, "no ring allocation was attempted");
	}
	else if (error != Error::NONE) {
		fail(owner, "modFXType", chorus, "refused when its ring could not be allocated");
	}
	else if (master.effectsOwner()->effects().mod_fx.type != ModFxType::Chorus
	         || master.effectsOwner()->core->mod_fx().holds_ring()) {
		fail(owner, "modFXType", chorus, "the type is not held, or a ring is");
	}
	else if (const std::string what = deluge::harness::chainIncoherence(song); !what.empty()) {
		fail(owner, "modFXType", chorus, what);
	}
	else {
		ok++;
	}
	std::ignore = setEffect(song, owner, "modFXType", none);
}

/// An audio track whose delay ping-pong was turned off, duplicated as the clone gesture duplicates it: the clone's
/// record holds the delay as the clone rule copies it, and the song stays coherent. Nothing when the song has no audio
/// track.
void cloneLeg(Song& song) {
	AudioOutput* source = nullptr;
	for (Output* output = song.live.media.first_output; output != nullptr && source == nullptr; output = output->next) {
		if (output->type == OutputType::AUDIO && output->id()) {
			source = static_cast<AudioOutput*>(output);
		}
	}
	if (source == nullptr) {
		return;
	}
	const HostOwner from{.address = {.kind = ChainAddress::Kind::OUTPUT, .id = *source->id()}, .name = "clone source"};
	// A value main added (project/main_keys.h) is the user's to change: setting the mod FX type, even to the none it
	// was read as, forgets main's "trio" for good
	{
		auto kept = Value::make_map();
		kept.set("main", Value::make_text("trio"));
		kept.set("as", Value::make_text("none"));
		source->effectsOwner()->binding->main_keys.keep("modFXType", std::move(kept));
		if (setEffect(song, from, "modFXType", Value::make_text("none")) != Error::NONE
		    || source->effectsOwner()->binding->main_keys.holds("modFXType")) {
			fail(from, "modFXType", Value::make_text("none"), "setting it kept main's trio");
		}
	}
	if (setEffect(song, from, "delay/pingPong", Value::make_integer(0)) != Error::NONE) {
		fail(from, "delay/pingPong", Value::make_integer(0), "refused");
		return;
	}
	// A main key the source keeps (its distortion mode, project/main_keys.h) goes with the clone
	source->effectsOwner()->binding->main_keys.keep("distortionMode", Value::make_text("1"));
	AudioOutput* clone = song.createNewAudioOutput();
	if (clone == nullptr) {
		fail(from, "-", Value::make_text("-"), "no new audio track");
		return;
	}
	clone->cloneFrom(source);
	deluge::bridge::cloneOutputMappings(*source, *clone, song);
	if (!clone->effectsOwner()->binding->main_keys.holds("distortionMode")) {
		fail(from, "distortionMode", Value::make_text("1"), "the clone lost main's kept distortion mode");
	}
	const HostOwner to{.address = {.kind = ChainAddress::Kind::OUTPUT, .id = clone->id().value_or(0)}, .name = "clone"};
	const deluge::project::FxChain* record = song.project.resolveChain(to.address);
	const deluge::effects::EffectStates* held =
	    record != nullptr ? record->effects.as<deluge::effects::DelugeEffects>() : nullptr;
	if (held == nullptr || held->delay.ping_pong) {
		fail(to, "delay/pingPong", Value::make_integer(0), "the clone's record does not hold the source's delay");
	}
	else if (const std::string what = deluge::harness::chainIncoherence(song); !what.empty()) {
		fail(to, "-", Value::make_text("-"), what);
	}
	else {
		ok++;
	}
}

/// A kit added to the song, its chain edited, then hibernated (as replacing an edited instrument hibernates it): it
/// keeps its record, an Edit on its chain reaches it there, and the song stays coherent. Revived (as choosing it again
/// revives it), it holds both edits; saved and read back, so does the file.
void hibernationLeg(Song& song) {
	ParamManagerForTimeline paramManager;
	Instrument* kit = StorageManager::createNewInstrument(OutputType::KIT, &paramManager);
	if (kit == nullptr) {
		std::fprintf(io.err, "HOST-EFFECTS-FAIL %s hibernation: no new kit\n", songName);
		failed++;
		return;
	}
	deluge::bridge::hold_params(*kit, nullptr, &paramManager, true);
	song.addOutput(kit);
	const HostOwner owner{.address = {.kind = ChainAddress::Kind::OUTPUT, .id = kit->id().value_or(0)},
	                      .name = "hibernating kit"};
	if (setEffect(song, owner, "delay/pingPong", Value::make_integer(0)) != Error::NONE) {
		fail(owner, "delay/pingPong", Value::make_integer(0), "refused while live");
		return;
	}
	kit->editedByUser = true;
	song.deleteOrHibernateOutput(kit);
	if (song.live.parked.parked().head() != kit) {
		fail(owner, "-", Value::make_text("-"), "did not hibernate");
		return;
	}
	if (setEffect(song, owner, "lpfMode", Value::make_text("SVF_Notch")) != Error::NONE) {
		fail(owner, "lpfMode", Value::make_text("SVF_Notch"), "refused while hibernating");
		return;
	}
	auto* runtime = static_cast<Kit*>(kit);
	if (runtime->effectsOwner()->effects().filter.lpf_mode != LpfMode::SvfNotch
	    || runtime->effectsOwner()->effects().delay.ping_pong) {
		fail(owner, "-", Value::make_text("-"), "an edit did not reach the hibernating kit");
		return;
	}
	if (const std::string what = deluge::harness::chainIncoherence(song); !what.empty()) {
		fail(owner, "-", Value::make_text("-"), what);
		return;
	}
	song.removeInstrumentFromHibernationList(kit);
	song.addOutput(kit);
	if (runtime->effectsOwner()->effects().filter.lpf_mode != LpfMode::SvfNotch
	    || runtime->effectsOwner()->effects().delay.ping_pong) {
		fail(owner, "-", Value::make_text("-"), "the revived kit lost an edit");
		return;
	}
	if (const std::string what = deluge::harness::chainIncoherence(song); !what.empty()) {
		fail(owner, "revived", Value::make_text("-"), what);
		return;
	}
	Song* reloaded = savedAndReloaded(song);
	const std::optional<deluge::model::EffectsOwner> read =
	    reloaded == nullptr ? std::nullopt : deluge::bridge::chainAt(owner.address, *reloaded);
	if (!read || read->effects().filter.lpf_mode != LpfMode::SvfNotch || read->effects().delay.ping_pong) {
		fail(owner, "saved", Value::make_text("-"), "the revived kit's edits did not survive a save");
		return;
	}
	ok++;
}

/// Right after the load, each host owner's delay holds the reserve its settings and params need in the song (as a
/// tempo change or a rate edit would set it), not the neutral tape's.
void reserveLeg(Song& song, const std::vector<HostOwner>& owners) {
	for (const HostOwner& owner : owners) {
		std::optional<deluge::model::EffectsOwner> runtime = deluge::bridge::chainAt(owner.address, song);
		if (!runtime || !runtime->core->delay().counted()) {
			continue;
		}
		const deluge::effects::Delay& delay = runtime->core->delay();
		const std::size_t want =
		    delay.reserve_for(deluge::model::delayReserveFrames(song, *runtime->core, runtime->effects().delay, false));
		if (delay.reserve() != want) {
			fail(owner, "delay reserve", Value::make_integer(static_cast<int32_t>(want)),
			     "the load left reserve " + std::to_string(delay.reserve()));
		}
		else {
			ok++;
		}
	}
}

int host_effect_settings_main(int argc, char** argv, Io driverIo) {
	io = driverIo;
	if (argc < 2) {
		std::fprintf(io.err, "usage: %s <song>\n", argv[0]);
		return 2;
	}
	FILE* f = std::fopen(argv[1], "rb");
	if (f == nullptr) {
		std::fprintf(io.err, "cannot open %s\n", argv[1]);
		return 2;
	}
	std::string bytes;
	char chunk[4096];
	for (size_t n; (n = std::fread(chunk, 1, sizeof chunk, f)) > 0;) {
		bytes.append(chunk, n);
	}
	std::fclose(f);
	songName = argv[1];
	Song* song = loadSong(bytes, deluge::storage::formatOfPath(argv[1]));
	if (song == nullptr) {
		std::fprintf(io.err, "LOADFAIL\n");
		return 1;
	}
	const std::vector<HostOwner> owners = hostOwners(*song);
	// Straight out of the load, whose delays settled while the song was not yet current: each owner plays its
	// record, which holds what the load settled.
	if (const std::string what = deluge::harness::chainIncoherence(*song); !what.empty()) {
		fail(owners.back(), "-", Value::make_text("load"), what);
	}
	else {
		ok++;
	}
	reserveLeg(*song, owners);
	// Every typed write checked against the tree way: the setting legs, then a kit's and the master's again with the
	// song's tick magnitude two steps on, where a sync level's file form differs.
	deluge::bridge::typedWriteAudit() = {.enabled = true};
	for (const HostOwner& owner : owners) {
		settingLegs(*song, owner);
	}
	{
		const deluge::project::DefaultWriteScope seed{
		    deluge::project::LaneWrite::Load}; // the song's seed: no step holds it
		deluge::project::SongSettings written = song->settings();
		written.clock_scale += 2;
		song->writeSettings(written);
	}
	for (const HostOwner& owner : kitAndMaster(owners)) {
		settingLegs(*song, owner);
	}
	{
		const deluge::project::DefaultWriteScope seed{
		    deluge::project::LaneWrite::Load}; // the song's seed: no step holds it
		deluge::project::SongSettings written = song->settings();
		written.clock_scale -= 2;
		song->writeSettings(written);
	}
	magnitudeLeg(*song, owners);
	{
		const deluge::bridge::TypedWriteAudit& audit = deluge::bridge::typedWriteAudit();
		std::fprintf(io.err, "EFFECT-WRITE-AUDIT writes=%u mismatches=%u %s\n", static_cast<unsigned>(audit.writes),
		             static_cast<unsigned>(audit.mismatches), audit.first.c_str());
		if (audit.writes == 0 || audit.mismatches != 0) {
			fail(owners.back(), "audit", Value::make_integer(static_cast<int32_t>(audit.mismatches)),
			     audit.writes == 0 ? "no effect write was audited" : audit.first);
		}
		else {
			ok++;
		}
		deluge::bridge::typedWriteAudit() = {}; // the cost leg times the write alone
	}
	hibernationLeg(*song);
	ringFailureLeg(*song);
	costLeg(*song);
	cloneLeg(*song);
	if (int r = roundTripLeg(*song, owners)) {
		return r;
	}
	std::fprintf(io.out, "HOST-EFFECTS OK=%d FAIL=%d\n", ok, failed);
	return failed == 0 ? 0 : 3;
}

} // namespace

DELUGE_DRIVER_SCENARIO(host_effect_settings, host_effect_settings_main)
