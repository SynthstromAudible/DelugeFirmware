export module deluge.ui.shell.loading_scene;
import deluge.ui.widgets.core.state;
import deluge.ui.widgets.oled.frame;
export import deluge.ui.shell.profile;
export import deluge.ui.shell.scene;
import std.compat;

export namespace deluge::ui::shell {

/// @brief The stack while a song load has taken every scene down (`Shell::song_loading`): the load's own window.
///
/// LOAD and SELECT's push answer the load (arming the swap), and a SELECT turn sets the armed swap's loop count,
/// through the hooks the application installs (`set_hooks`); a pad does nothing; every other event is left to the
/// services after it (the transport, the tempo, the gold knobs and mod buttons), as `main`'s dispatch left them with
/// every UI down. Drawn as the "busy" corner animation when the shell renders it.
class LoadingScene final : public Scene {
public:
	/// @brief What the load does with LOAD's or SELECT's press (@p on) or release.
	using LoadButton = void (*)(bool on);
	/// @brief What the load does with a SELECT turn of @p delta.
	using SelectTurn = void (*)(int8_t delta);
	/// @brief The load's answers; either may be null, which leaves that input unanswered.
	constexpr void set_hooks(LoadButton load_button, SelectTurn select_turn) {
		load_button_ = load_button;
		select_turn_ = select_turn;
	}

	[[nodiscard]] constexpr SceneKind kind() const override { return SceneKind::Loading; }

	/// @brief Restart the working animation from its first frame on every (re-)entry, the same
	///        "zero re-arms" idiom `WorkingScene::arm()` uses for the same `Blink`.
	bool on_enter(const SceneId&) override;

	void render_oled(SurfaceRole role, ui::widgets::oled::OledFrame& frame) override;

	/// @brief The input-taking bottom of the stack while loading, not a passive overlay.
	[[nodiscard]] constexpr bool input_transparent() const override { return false; }
	Result handle(const UiEvent& event, const UiContext& ctx) override;

private:
	widgets::core::Blink blink_{};
	LoadButton load_button_ = nullptr;
	SelectTurn select_turn_ = nullptr;
};

} // namespace deluge::ui::shell
