module;
/// @file
/// @brief What a host still decides around the shell's routing while the shell reads the board.

export module deluge.ui.shell.host_forwards;
import std.compat;
export import deluge.ui.shell.scene;

export namespace deluge::ui::shell {

/// @brief A host's own arms for the input a scene over the root takes, asked before the scene: what its legacy UI
///        ran around feeding the shell, until each is the scenes' and services' own.
class HostForwards {
public:
	HostForwards() = default;
	HostForwards(const HostForwards&) = delete;
	HostForwards& operator=(const HostForwards&) = delete;
	HostForwards(HostForwards&&) = delete;
	HostForwards& operator=(HostForwards&&) = delete;
	virtual ~HostForwards() = default;

	/// @brief What became of an event the host was asked about.
	enum class Taken : uint8_t {
		No,        ///< Not the host's: the scenes and services see it as usual.
		Yes,       ///< The host's: no scene and no service sees it.
		TailOnly,  ///< The host acted and left the rest to the global controls alone, as legacy's tail ran after a UI
		           ///< that did not deal with a button.
		SceneOnly, ///< The input top sees it and no service does, as a legacy UI that fed it to the shell and then
		           ///< answered for it kept legacy's tail from running.
	};

	/// @brief Asked for each lowered event but a pad while a scene stacked over the root takes input, after the stacked
	///        scenes' hand-on (`Scene::hand_on`) and before the input top.
	/// @param event The event. @param now_ms The wall clock.
	/// @return What became of it.
	virtual Taken take(const UiEvent& event, uint32_t now_ms) = 0;

	/// @brief After a pad arriving under a scene stacked over the root went to the root, or a shortcut it pressed was
	///        taken: either can move the root between its views (the automation view's editor and overview, a kit row).
	constexpr virtual void root_may_have_moved() {}
};

} // namespace deluge::ui::shell
