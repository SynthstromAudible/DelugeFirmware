/// @file
/// @brief What a walk carries: where it is, what a decode did, and the caller's own data.
export module deluge.serialization.schema:walk_context;

import std.compat;
import :report;

export namespace deluge::serialization::schema {

/// @brief A tag per type, so that a type-erased pointer can be handed back only as the type it was made from (a
/// scalar field's member type, a walk's caller context).
template <typename T>
inline constexpr char kTypeTag = 0;

/// @brief What a walk carries: the path to the value it is at, the report a decode builds, and the caller's own
/// context, which plugin nodes read (the codecs they decode through, for one).
class WalkContext {
public:
	/// @brief A context at the document's root, with no caller context.
	WalkContext() = default;

	/// @brief A context at the document's root, carrying @p caller for plugin nodes.
	/// @tparam C The caller context's type; caller<C>() hands it back.
	/// @param caller The caller's context; it outlives the walk.
	template <typename C>
	requires(!std::same_as<C, WalkContext>)
	explicit WalkContext(const C& caller) : caller_{&caller}, caller_type_{&kTypeTag<C>} {
		static_assert(!std::is_pointer_v<C>, "pass the caller context itself, not its address");
	}

	/// @brief The caller's context, if it is a @p C.
	/// @tparam C The type asked for.
	/// @return The context given at construction; nullptr (the non-owning "absent") when there was none, or it was of
	///         another type.
	template <typename C>
	[[nodiscard]] const C* caller() const {
		return caller_type_ == &kTypeTag<C> ? static_cast<const C*>(caller_) : nullptr;
	}

	/// @brief A caller context for a part of the walk: while it lives, caller<C>() answers @p caller, and after it the
	/// caller before it. The path and the report stay the walk's.
	class CallerScope {
	public:
		/// @brief Make @p caller the walk's caller context until this scope ends.
		/// @tparam C The caller context's type.
		/// @param walk   The walk; it outlives the scope.
		/// @param caller The caller's context; it outlives the scope.
		template <typename C>
		requires(!std::same_as<C, WalkContext>)
		CallerScope(WalkContext& walk, const C& caller)
		    : walk_{walk}, caller_{walk.caller_}, caller_type_{walk.caller_type_} {
			static_assert(!std::is_pointer_v<C>, "pass the caller context itself, not its address");
			walk.caller_ = &caller;
			walk.caller_type_ = &kTypeTag<C>;
		}
		CallerScope(const CallerScope&) = delete;
		CallerScope& operator=(const CallerScope&) = delete;
		CallerScope(CallerScope&&) = delete;
		CallerScope& operator=(CallerScope&&) = delete;
		constexpr ~CallerScope() {
			walk_.caller_ = caller_;
			walk_.caller_type_ = caller_type_;
		}

	private:
		WalkContext& walk_;
		const void* caller_;      ///< the caller before this scope
		const char* caller_type_; ///< its type's tag
	};

	/// @brief Step into the value at @p key.
	/// @param key The key; it outlives the step.
	constexpr void enter(std::string_view key) { push(key); }
	/// @brief Step into the value at @p key, keeping a copy of it.
	/// @param key The key; it may end before the step does, as a key a plugin read built for its own path does.
	constexpr void enter_copy(std::string_view key) { push(std::string{key}); }
	/// @brief Step into a list's item @p index.
	/// @param index The item's index.
	constexpr void enter(std::size_t index) { push(index); }
	/// @brief Step back out of the value entered last.
	constexpr void leave() { path_.pop_back(); }
	/// @brief Where the walk is.
	/// @return The keys and indices entered, joined by `/`; empty at the root.
	[[nodiscard]] std::string path() const;
	/// @brief Note that the decode did something the document did not say, here.
	/// @param kind What it did.
	constexpr void note(LoadNote::Kind kind) { report_.notes.push_back({.kind = kind, .path = path()}); }
	/// @brief An error here.
	/// @param kind What is wrong.
	/// @return The error, with this path.
	[[nodiscard]] constexpr LoadError error(LoadError::Kind kind) const { return {.kind = kind, .path = path()}; }
	/// @brief The report built so far.
	/// @return The report.
	[[nodiscard]] constexpr LoadReport take_report() && { return std::move(report_); }

private:
	const void* caller_{nullptr};      ///< erased; read only through caller<C>()
	const char* caller_type_{nullptr}; ///< &kTypeTag<C> of the caller's type C
	/// One step of the path: a key (a view of the descriptor's key or the reader's current key, both of which outlive
	/// the step), a key the step keeps itself (enter_copy()), or a list index.
	using Step = std::variant<std::string_view, std::size_t, std::string>;
	/// The depth the path is made room for at once, on its first step, so that a walk's steps allocate nothing more
	/// below it and an encode, which takes none, nothing at all.
	static constexpr std::size_t kDepth = 16;

	constexpr void push(Step step) {
		if (path_.capacity() == 0) {
			path_.reserve(kDepth);
		}
		path_.push_back(std::move(step));
	}

	std::vector<Step> path_;
	LoadReport report_;
};

} // namespace deluge::serialization::schema
