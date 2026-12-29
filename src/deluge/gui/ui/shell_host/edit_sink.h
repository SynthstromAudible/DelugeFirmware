#pragma once

/// @file
/// @brief The host's WriteSink and controls::Sink, built in `shell_host/edit_sink.cpp`.

#include "plugin/types/sync.h"
#include "project/controller_mapping.h"
#include "project/fx_chain.h"
#include "project/mapping_table.h"
#include "project/midi_command.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include "project/setting_group.h"
#include "ui/controls/knob_focus.h"
#include "ui/controls/sink.h"
#include "ui/scenes/bind/ports/write_sink.h"
#include "ui/scenes/bind/target.h"
import std.compat;
import deluge.serialization.value;

namespace deluge::edits {
class Edit;
} // namespace deluge::edits

namespace deluge::gui::shell_host {

/// @brief The host's WriteSink and controls::Sink: the menus' writes and the knobs', applied to the current song as
///        Edits.
///
/// A sound target's request becomes SetEngineSetting on the sound's slot, and its partner row's value a second one;
/// with affect-entire held on a kit, one SetKitSetting over the kit's sound drums the target's fan-out rule picks,
/// read in each drum's own context, as legacy's loop picks them (and its partner a second); a drum that refuses the
/// value is left as it was, as legacy's loop writes it harmlessly. A sample's loop mode set to play once ends the kit
/// arpeggiator's note first. An effect target's request is the same on a sound's slot, and on a host chain (the whole
/// kit's, an audio track's, the master's) SetEffectSetting on the chain, its partner second. A request whose slot or
/// chain does not resolve, or a sound with no slot, is refused: logged and counted, never applied through the
/// runtime's setter alone.
class HostEditSink final : public deluge::ui::scenes::bind::WriteSink, public deluge::ui::controls::Sink {
public:
	bool write(const deluge::ui::scenes::bind::WriteRequest& request) override;
	bool delete_automation(const project::ParamAddress& address) override;
	std::expected<void, deluge::ui::scenes::bind::ResetRefusal>
	reset_param_values(const project::OwnerKey& set) override;
	bool
	write_text(const deluge::ui::scenes::bind::Target& target, const deluge::ui::scenes::bind::Addresses& where,
	           std::string_view text,
	           deluge::ui::scenes::bind::WriteCause cause = deluge::ui::scenes::bind::WriteCause::Gesture) override;
	void end_run() override;
	void set_default_audio_input_channel(int32_t channel) override;
	void set_song_threshold_recording(int32_t mode) override;
	void set_reverb_sidechain_sync_type(plugin::SyncType type) override;

	bool write_param(const project::ParamAddress& address, int32_t value, int32_t pos, int32_t length,
	                 deluge::ui::controls::Resolution resolution) override;
	void learned_written(const project::ParamAddress& address, int32_t knob_pos) override;
	std::optional<uint32_t> take_for(uint32_t output_id) override;
	bool make_param(const project::ParamAddress& address) override;
	void knob_absolute(const project::OwnerParamTarget& target, const project::MidiCommand& source) override;
	bool knob_mode(project::KnobModeOwner owner, uint8_t mode) override;
	bool chain_view(project::ChainAddress chain, std::string_view key, std::string_view word) override;
	bool write_controls(project::ControlsAddress owner, std::vector<project::ControllerMapping> controls) override;
	bool stutter(const deluge::ui::controls::KnobFocus& focus, bool begin) override;
	bool grab_region(const deluge::ui::controls::KnobFocus& focus, uint32_t pos) override;
	bool write_effect(const deluge::ui::scenes::bind::EffectOwner& owner, std::string_view path,
	                  const serialization::Value& value) override;
	std::optional<deluge::ui::controls::MidiCcChoice> midi_cc_select(const deluge::ui::controls::KnobFocus& focus,
	                                                                 int32_t knob, bool on) override;
	bool delete_knob_automation(const project::ParamAddress& address) override;
	bool instrument_edited(const deluge::ui::controls::KnobFocus& focus) override;

	/// @brief How many writes this sink has refused since start-up.
	/// @return The count: a request whose slot does not resolve, a sound with no slot, or a value its Edit refused.
	[[nodiscard]] uint32_t refusals() const { return refusals_; }

private:
	/// @brief Apply @p request, counting a refusal.
	void apply(const deluge::ui::scenes::bind::WriteRequest& request);
	/// @brief A PARAM target's write: SetParamValue by its address, or SetKitParamValue under affect-entire on a kit
	///        row; then MIDI follow's feedback.
	void write_param_target(const deluge::ui::scenes::bind::WriteRequest& request);
	/// @brief A CABLE target's write: SetPatchCable by its address, or, polarity only, SetCablePolarity.
	void write_cable_target(const deluge::ui::scenes::bind::WriteRequest& request);
	/// @brief Apply @p edit to the current song, counting a refusal.
	/// @return Whether it applied.
	bool counted_apply(edits::Edit& edit);
	/// @brief As counted_apply(), as a menu's setting write of run @p run: an undo step (setting_applied()).
	bool counted_setting(edits::Edit& edit, uint64_t run);

	uint32_t refusals_{0}; ///< the writes refused since start-up
};

/// @brief The host's HostEditSink: both `Ports::writes` and `Ports::controls_sink`.
[[nodiscard]] HostEditSink& edit_sink();

/// @brief How many menu writes the host's edit sink has refused since start-up. Each is also logged.
/// @return HostEditSink::refusals of @ref edit_sink.
[[nodiscard]] uint32_t edit_refusals();

} // namespace deluge::gui::shell_host
