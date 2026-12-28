/// @file
/// @brief The walk's edges made from typed functions: a scalar codec, an optional's, a list's, a variant's and a
/// plugin's ops, each from functions over the member's own type.
///
/// A descriptor holds its ops as functions over `void*`, so that one copy of the walk serves every record type. The
/// helpers here make those functions from typed ones: each instantiates small functions that cast the walk's pointer
/// to the type the typed function takes, once, and call it. The types are read from the typed functions' own
/// parameters, so a schema names no `void*` and casts nothing.
export module deluge.serialization.schema:typed_ops;

import std.compat;
import deluge.base.contract;
import deluge.serialization.value;
import :descriptor;
import :function_ref;
import :reader;
import :report;
import :walk_context;
import :writer;

using namespace deluge::site::literals;

namespace deluge::serialization::schema::detail {

/// @brief The parameter types of the function @p F points to.
template <auto F>
struct Signature;

template <typename R, typename... Args, R (*F)(Args...)>
struct Signature<F> {
	static constexpr std::size_t kArity = sizeof...(Args);
	template <std::size_t I>
	using Arg = std::tuple_element_t<I, std::tuple<Args...>>;
};

template <typename R, typename... Args, R (*F)(Args...) noexcept>
struct Signature<F> {
	static constexpr std::size_t kArity = sizeof...(Args);
	template <std::size_t I>
	using Arg = std::tuple_element_t<I, std::tuple<Args...>>;
};

/// @brief The object type, with its const, of parameter @p I of @p F (a reference parameter).
template <auto F, std::size_t I>
using Object = std::remove_reference_t<typename Signature<F>::template Arg<I>>;

/// @brief What a FunctionRef parameter hands the function it calls.
template <typename Ref>
struct Visited;

template <typename Item>
struct Visited<FunctionRef<void(Item&)>> {
	using Type = Item;
};

/// @brief The object type, with its const, that parameter @p I of @p F (a FunctionRef) visits.
template <auto F, std::size_t I>
using VisitedObject = Visited<std::remove_cvref_t<typename Signature<F>::template Arg<I>>>::Type;

// The writers' contract messages, made here rather than in their lambdas: clang 23 leaves a consteval `_f` call inside
// a lambda in a function template unevaluated, and the call then fails to link.
/// @brief A caller-context codec written without its context.
inline constexpr auto kCodecWithoutContext = "a codec that takes a caller context is written through one"_f;
/// @brief A plugin node written without its caller context.
inline constexpr auto kNodeWithoutContext = "a plugin node is written through its caller context"_f;

} // namespace deluge::serialization::schema::detail

export namespace deluge::serialization::schema {

/// @brief The object itself: the getter of an optional or a variant whose held value, or whose kinds' fields, describe
/// the member itself.
/// @param object The member.
/// @return @p object.
template <typename T>
[[nodiscard]] const T& itself(const T& object) {
	return object; // NOLINT(bugprone-return-const-ref-from-parameter): the walk hands it a member that outlives the
	               // call
}

/// @brief The object itself, as made: the emplace of a variant whose list's append already made it of its kind.
/// @param object The member.
/// @return @p object.
template <typename T>
[[nodiscard]] T& itself_made(T& object, std::size_t /*kind*/) {
	return object;
}

/// @brief A scalar codec from typed functions, made for members of type T. A codec whose functions take a caller
/// context as well writes and reads through the walk's; a walk without one reads such a value as
/// LoadError::Kind::NoCallerContext, and a debug build stops on writing one.
/// @tparam Write `void(const T&, const ScalarRule&, Writer&)`, or `void(const T&, const ScalarRule&, Writer&, const
///         Context&)`: writes the member.
/// @tparam Read `std::expected<void, LoadError::Kind>(T&, const ScalarRule&, Reader&, WalkContext&)`, or the same with
/// a
///         last `const Context&`: reads the next value into the member.
/// @param form What the schema lock records for it.
/// @return The codec.
template <auto Write, auto Read>
[[nodiscard]] consteval ScalarCodec scalar_codec_of(std::string_view form) {
	using ConstT = detail::Object<Write, 0>;
	using T = detail::Object<Read, 0>;
	static_assert(std::same_as<std::remove_const_t<ConstT>, T>, "a codec writes and reads one member type");
	constexpr bool kTakesCaller = detail::Signature<Read>::kArity == 5;
	static_assert(kTakesCaller == (detail::Signature<Write>::kArity == 4),
	              "a codec's write and read both take the caller context, or neither does");
	if constexpr (kTakesCaller) {
		using Context = std::remove_const_t<detail::Object<Read, 4>>;
		static_assert(std::same_as<Context, std::remove_const_t<detail::Object<Write, 3>>>,
		              "a codec's write and read take one caller context type");
		return {.form = form,
		        .write =
		            [](const void* member, const ScalarRule& rule, Writer& out, const WalkContext& context) {
			            const Context* caller = context.caller<Context>();
			            deluge::contract::audit(caller != nullptr, detail::kCodecWithoutContext);
			            if (caller == nullptr) {
				            out.null();
				            return;
			            }
			            Write(*static_cast<ConstT*>(member), rule, out, *caller);
		            },
		        .read = [](void* member, const ScalarRule& rule, Reader& in,
		                   WalkContext& context) -> std::expected<void, LoadError::Kind> {
			        const Context* caller = context.caller<Context>();
			        if (caller == nullptr) {
				        return std::unexpected(LoadError::Kind::NoCallerContext);
			        }
			        return Read(*static_cast<T*>(member), rule, in, context, *caller);
		        },
		        .type = &kTypeTag<T>,
		        .takes_caller = true};
	}
	else {
		return {.form = form,
		        .write = [](const void* member, const ScalarRule& rule, Writer& out,
		                    const WalkContext& /*context*/) { Write(*static_cast<ConstT*>(member), rule, out); },
		        .read = [](void* member, const ScalarRule& rule, Reader& in,
		                   WalkContext& context) { return Read(*static_cast<T*>(member), rule, in, context); },
		        .type = &kTypeTag<T>,
		        .takes_caller = false};
	}
}

/// @brief An optional's ops from typed functions over the member that holds it.
/// @tparam HasValue `bool(const Owner&)`: whether it holds a value.
/// @tparam Held `const T&(const Owner&)`: the held value.
/// @tparam Emplace `T&(Owner&)`: makes it hold a default value, and returns that value.
/// @tparam Reset `void(Owner&)`: makes it hold none.
/// @return The ops.
template <auto HasValue, auto Held, auto Emplace, auto Reset>
[[nodiscard]] consteval OptionalOps optional_ops_of() {
	using ConstOwner = detail::Object<HasValue, 0>;
	using Owner = detail::Object<Reset, 0>;
	return {.has_value = [](const void* member) { return HasValue(*static_cast<ConstOwner*>(member)); },
	        .value = [](const void* member) -> const void* { return &Held(*static_cast<ConstOwner*>(member)); },
	        .emplace = [](void* member) -> void* { return &Emplace(*static_cast<Owner*>(member)); },
	        .reset = [](void* member) { Reset(*static_cast<Owner*>(member)); }};
}

/// @brief A list's ops from typed functions over the member that holds it. The items it visits and those it fills may
/// be of different types (a view read from, and a view written into).
/// @tparam ForEach `void(const List&, FunctionRef<void(const Item&)>)`: visits each item, in order.
/// @tparam Clear `void(List&)`: empties it.
/// @tparam Append `Appended(List&, std::size_t index, std::size_t alternative, FunctionRef<void(Item&)> fill)`: makes
///         item @p index, of alternative @p alternative, and fills it, unless the list is full.
/// @param capacity The most items it holds.
/// @return The ops.
template <auto ForEach, auto Clear, auto Append>
[[nodiscard]] consteval ListOps list_ops_of(std::size_t capacity = std::numeric_limits<std::size_t>::max()) {
	using ConstList = detail::Object<ForEach, 0>;
	using List = detail::Object<Clear, 0>;
	using ConstItem = detail::VisitedObject<ForEach, 1>;
	using Item = detail::VisitedObject<Append, 3>;
	return {.for_each =
	            [](const void* list, FunctionRef<void(const void*)> visit) {
		            ForEach(*static_cast<ConstList*>(list), [&](ConstItem& item) { visit(&item); });
	            },
	        .clear = [](void* list) { Clear(*static_cast<List*>(list)); },
	        .append =
	            [](void* list, std::size_t index, std::size_t alternative, FunctionRef<void(void*)> fill) {
		            return Append(*static_cast<List*>(list), index, alternative, [&](Item& item) { fill(&item); });
	            },
	        .capacity = capacity};
}

/// @brief A variant's descriptor from typed functions over its member.
/// @tparam Index `std::size_t(const Member&)`: which alternative it is.
/// @tparam Get `const Described&(const Member&)`: the object the alternative's fields describe.
/// @tparam Emplace `Described&(Member&, std::size_t index)`: makes it alternative @p index with default values, and
///         returns the object its fields describe.
/// @param alternatives Its alternatives, in index order.
/// @return The descriptor.
template <auto Index, auto Get, auto Emplace>
[[nodiscard]] consteval VariantDesc variant_ops_of(std::span<const Alternative> alternatives) {
	using ConstMember = detail::Object<Index, 0>;
	using Member = detail::Object<Emplace, 0>;
	return {.alternatives = alternatives,
	        .index = [](const void* member) { return Index(*static_cast<ConstMember*>(member)); },
	        .get = [](const void* member) -> const void* { return &Get(*static_cast<ConstMember*>(member)); },
	        .emplace = [](void* member, std::size_t index) -> void* {
		        return &Emplace(*static_cast<Member*>(member), index);
	        }};
}

} // namespace deluge::serialization::schema

namespace deluge::serialization::schema::detail {

/// Whether @p Read is plugin_ops_of's in-stream form, over member @p Member and caller context @p Context.
template <auto Read, typename Member, typename Context>
inline constexpr bool kReadsInStream = std::is_invocable_r_v<std::expected<PluginOutcome, LoadError>, decltype(Read),
                                                             Member&, Reader&, const Context&, WalkContext&>;

/// What @p Read, the Value form, made of @p in's node, as the in-stream form says it.
template <auto Read, typename Member, typename Context>
std::expected<PluginOutcome, LoadError> read_through_value(Member& member, Reader& in, const Context& caller,
                                                           WalkContext& context) {
	Value node = in.value();
	switch (Read(member, node, caller, context)) {
	case PluginRead::Decoded:
		return PluginDecoded{};
	case PluginRead::Keep:
		return PluginKept{std::move(node)};
	case PluginRead::Bad:
		break;
	}
	return std::unexpected(context.error(LoadError::Kind::BadPluginState));
}

} // namespace deluge::serialization::schema::detail

export namespace deluge::serialization::schema {

/// @brief A plugin's ops from typed functions over its state member and the caller context it writes and reads
/// through. A walk without that context refuses the node it reads (NoCallerContext); a debug build stops on writing
/// one, and a release build writes it as null.
/// @tparam HasState `bool(const Member&)`: whether the member holds a state of its own.
/// @tparam Write `void(const Member&, Writer&, const Context&)`: writes the member's node.
/// @tparam Read  Reads a node into the member, in one of two forms:
///               `std::expected<PluginOutcome, LoadError>(Member&, Reader&, const Context&, WalkContext&)` reads it in
///               stream and consumes it whole; `PluginRead(Member&, const Value&, const Context&, WalkContext&)` reads
///               it as a Value (transitional, removed by C, as PluginRead is).
/// @tparam Ready `bool(const Member&)`: whether the member can read its node yet; one that is not is read after the
///               record's other keys. Omitted: an in-stream read is always ready, and a Value-form read never is (it
///               reads after the record's other keys, as the Value form always has).
/// @param name What the schema lock records.
/// @param version The node version it writes.
/// @return The ops.
template <auto HasState, auto Write, auto Read, auto Ready = nullptr>
[[nodiscard]] consteval PluginOps plugin_ops_of(std::string_view name, uint32_t version) {
	using ConstMember = detail::Object<HasState, 0>;
	using Member = detail::Object<Read, 0>;
	using Context = std::remove_const_t<detail::Object<Write, 2>>;
	constexpr bool kInStream = detail::kReadsInStream<Read, Member, Context>;
	bool (*ready)(const void*) = nullptr;
	if constexpr (!std::is_null_pointer_v<decltype(Ready)>) {
		ready = [](const void* member) { return Ready(*static_cast<ConstMember*>(member)); };
	}
	else if constexpr (!kInStream) {
		ready = [](const void* /*member*/) { return false; };
	}
	return {.name = name,
	        .version = version,
	        .has_state = [](const void* member) { return HasState(*static_cast<ConstMember*>(member)); },
	        .write =
	            [](const void* member, Writer& out, const WalkContext& context) {
		            const Context* caller = context.caller<Context>();
		            deluge::contract::audit(caller != nullptr, detail::kNodeWithoutContext);
		            if (caller == nullptr) {
			            out.null();
			            return;
		            }
		            Write(*static_cast<ConstMember*>(member), out, *caller);
	            },
	        .read = [](void* member, Reader& in, WalkContext& context) -> std::expected<PluginOutcome, LoadError> {
		        const Context* caller = context.caller<Context>();
		        if (caller == nullptr) {
			        (void)in.value();
			        return std::unexpected(context.error(LoadError::Kind::NoCallerContext));
		        }
		        if constexpr (kInStream) {
			        return Read(*static_cast<Member*>(member), in, *caller, context);
		        }
		        else {
			        return detail::read_through_value<Read>(*static_cast<Member*>(member), in, *caller, context);
		        }
	        },
	        .ready = ready,
	        .takes_caller = true};
}

} // namespace deluge::serialization::schema
