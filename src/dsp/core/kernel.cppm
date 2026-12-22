/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

/// @file
/// @brief The kernel concepts: the shape of a stateless type holding a component's arithmetic.
///
/// A kernel declares `value_type` (a block's sample), `step_type` (what `step` takes and returns: a sample or a
/// vector of them), `Settings` (what the owner sets), `Coefficients` and `State` (plain value structs; `State{}` is
/// the reset state), and optionally `Block`, `Mode` and `Modes`. It provides a pure `coefficients(settings)`, an
/// optional once-per-block `prepare`, and either a `step` at one of three arities, or, for block-staged arithmetic,
/// a `process`, or, for a block-rate control signal, an `advance`. The wrappers (`Mono`, `Linked`, with `Stereo` as
/// `Linked<K, 2>`, and `Control`, and the `Poly` and `Bank` adaptors over a kernel's copies) are the only loops; a
/// kernel holds no data of its own. A wrapper calls a kernel only through @ref kernel_ops, which passes the
/// coefficients as a const reference so that the call resolves to the form's own signature; a composed kernel calls its
/// parts through the same functions.
///
/// **One form per kernel.** A kernel takes exactly one of five forms: `step(c, b, s)` (generator),
/// `step(c, b, s, x)` (processor), `step(c, b, s, a, b2)` (mixer), `process(c, s, in, out)` (staged), or
/// `advance(c, s, n)` (control). Each form concept counts the forms a class provides and requires that count to be
/// one, so a class providing two (say a processor `step` overloaded with a mixer `step`) satisfies no form and no
/// `kernel`, and a wrapper never has to choose between them. The partial-step overloads take their count as an @ref
/// ActiveLanes tag rather than an integer, so a counted processor step `step(c, b, s, x, ActiveLanes)` never reads as a
/// mixer step, whatever the step type converts to.
///
/// **Context.** A kernel may declare `Context`, a plain value its owner passes to each block (the synth's noise stream,
/// say). Its step form then takes the context last: `step(c, b, s, Context&)`, `step(c, b, s, x, Context&)` or
/// `step(c, b, s, a, b2, Context&)`, the counted partial step taking it after the ActiveLanes tag. The wrapper copies
/// the owner's context into a local before the block, hands that local to every step of every lane in order (lane 0
/// then lane 1 within each frame), and writes it back once after the block, so it can stay in registers. `prepare`
/// never sees it, and a staged or control kernel may not declare one.
///
/// **Checked at one mode.** A moded kernel's `step` (or `process`) is checked at the first mode of its `Modes` only.
/// A step that is ill-formed at another mode is reported where the wrapper instantiates it, when `Mono` or `Linked`
/// (`Stereo` among them) is built for the kernel. A control kernel's `advance` is checked at every listed mode: its
/// exact signature is checked by taking its address, which costs nothing per mode.
///
/// **Step types.** What the framework knows of a kernel's step type, without naming a vector type: the primary
/// @ref detail::step_traits says a step is not a vector; deluge.dsp.vector, which defines the vector types,
/// specialises it for the kernels that step them. A kernel whose step type is a vector imports that module, so its
/// specialisation is always visible where the kernel is.
export module deluge.dsp.core:kernel;

import std.compat;
import :fixed_point;
import :blocks;
import :frame;
import :mode;
import :pack;
import :stereo_pair;

namespace deluge::dsp::detail {

/// @brief Whether @p T is a Q31 sample.
export template <typename T>
concept q31_sample = std::same_as<T, Q<31>>;

/// @brief Whether @p T is a 32-bit fixed-point sample a kernel steps: Q<F> of any format.
export template <typename T>
concept q_sample = std::same_as<T, Q<T::kFractionalBits>>;

/// @brief What a driver knows of K's step type. The primary: K does not step a vector.
export template <typename K>
struct step_traits {
	static constexpr bool kVector = false; ///< K steps a vector that Mono's vector loops take.
};

} // namespace deluge::dsp::detail

export namespace deluge::dsp {

/// @brief A kernel's per-block values when it declares none.
struct EmptyBlock {};

/// @brief The active lane count of a partial last vector, passed to a kernel's counted step.
/// @details A kernel declaring `kPartialStepAdvancesByCount` provides `step(c, b, s, x, ActiveLanes)` (processor) or
/// `step(c, b, s, ActiveLanes)` (generator), which the wrapper calls for the partial last vector so that the state
/// advances by @ref n lanes rather than a whole vector. It is a tag, not an integer, so no step type converts to it.
struct ActiveLanes {
	std::size_t n; ///< How many leading lanes of the vector are live: at least 1, fewer than the vector's lanes.
};

} // namespace deluge::dsp

namespace deluge::dsp::detail {

/// @brief Resolves to K::Block when K declares one.
template <typename K>
struct kernel_block {
	using type = EmptyBlock; ///< K declares no Block.
};

/// @brief Resolves to K::Block when K declares one.
template <typename K>
requires requires { typename K::Block; }
struct kernel_block<K> {
	using type = typename K::Block; ///< K's own per-block values.
};

/// @brief Whether @p T is a ModeList.
template <typename T>
inline constexpr bool is_mode_list_v = false;

/// @brief Whether @p T is a ModeList.
template <auto... Ms>
inline constexpr bool is_mode_list_v<ModeList<Ms...>> = true;

/// @brief The first mode of a ModeList: the one the kernel concepts check `step` at.
template <typename List>
struct first_mode;

/// @brief The first mode of a ModeList: the one the kernel concepts check `step` at.
template <auto M0, auto... Ms>
struct first_mode<ModeList<M0, Ms...>> {
	static constexpr auto value = M0; ///< The list's first mode.
};

/// @brief The first mode of the ModeList @p List.
export template <typename List>
inline constexpr auto first_mode_v = first_mode<List>::value;

/// @brief Whether @p mode is one of the modes of the ModeList passed as the first argument.
export template <auto... Ms, typename Mode>
constexpr bool lists_mode(ModeList<Ms...> /*list*/, Mode mode) {
	return ((mode == Ms) || ...);
}

/// @brief Whether moded K's default `Coefficients{}` names a mode in K's `Modes`, evaluated at compile time.
/// @details A default-constructed wrapper holds value-initialised Coefficients and dispatches on their `mode` at its
/// first block, so that mode must be listed: an unlisted one reaches the dispatch's unreachable fallthrough. A
/// `Coefficients{}` that is not a constant expression fails this too, since its mode cannot be checked.
export template <typename K>
concept default_mode_listed = requires {
	typename std::bool_constant<lists_mode(typename K::Modes{}, typename K::Coefficients{}.mode)>;
} && lists_mode(typename K::Modes{}, typename K::Coefficients{}.mode);

} // namespace deluge::dsp::detail

export namespace deluge::dsp {

/// @brief A plain value struct: default-constructible and trivially copyable, so it can be reset, copied and slotted
/// as bytes.
template <typename T>
concept plain_value = std::default_initializable<T> && std::is_trivially_copyable_v<T>;

/// @brief Whether K has modes: K::Modes is a ModeList, and K::Coefficients has a `mode` member of the list's
/// mode type (an enumeration, or a structural class such as a chain's), which carries the mode chosen by
/// `coefficients()` to the wrapper's per-block dispatch.
template <typename K>
concept has_modes = requires {
	typename K::Modes;
	typename K::Coefficients;
} && detail::is_mode_list_v<typename K::Modes> && requires {
	requires std::same_as<std::remove_cv_t<decltype(K::Coefficients::mode)>,
	                      std::remove_cv_t<decltype(detail::first_mode_v<typename K::Modes>)>>;
};

/// @brief K declares a per-block context: a plain value its owner passes to each block, which every step of every
/// lane draws on in turn (see the **Context** paragraph above).
template <typename K>
concept has_context = requires { typename K::Context; } && plain_value<typename K::Context>;

/// @brief K declares `Memory`: a plain-value view of storage its owner holds and hands over with the wrapper's
/// `set_memory`, outside the render. The step takes it as its last argument, by const reference; the wrapper never
/// reads, writes or frees what it points at. A kernel declaring it declares no Context. Under Poly one Memory serves
/// every lane and the kernel defines the layout (a region per lane, or interleaved), locating its lane's share with
/// @ref lane_index.
template <typename K>
concept has_memory = requires { typename K::Memory; } && plain_value<typename K::Memory>;

} // namespace deluge::dsp

namespace deluge::dsp::detail {

/// @brief What a wrapper passes its loops for a kernel that declares no Context: never handed to the kernel.
export struct NoContext {};

/// @brief K's Context when it declares one, else @ref NoContext: the type a wrapper's context-taking members name.
export template <typename K>
struct context_of {
	using type = NoContext; ///< No context.
};

/// @brief K's Context when it declares one, else @ref NoContext: the type a wrapper's context-taking members name.
template <typename K>
requires has_context<K>
struct context_of<K> {
	using type = typename K::Context; ///< K's Context.
};

/// @brief A `prepare` every probe has, so that naming `prepare` in a class derived from both it and a kernel is
/// ambiguous exactly when the kernel declares one.
struct PrepareFallback {
	/// @brief Never defined or called; it exists only to collide with a kernel's own `prepare`.
	static void prepare();
};

/// @brief Derives from a kernel and the fallback, so that `&PrepareProbe<K>::prepare` is ill-formed exactly when K
/// declares a member named `prepare`.
template <typename K>
struct PrepareProbe : K, PrepareFallback {};

/// @brief Whether K declares a member named `prepare`, of any kind: a function, an overload set, a template or a
/// non-static member.
/// @details It detects the name rather than a call, so a `prepare` of the wrong shape is seen here and rejected by
/// kernel_base, never skipped. The wrappers call `prepare` exactly when this holds. K must be a non-final class.
export template <typename K>
concept declares_prepare = std::is_class_v<K> && !std::is_final_v<K> && !requires { &PrepareProbe<K>::prepare; };

/// @brief A `reset` every probe has, so that naming `reset` in a class derived from both it and a kernel is
/// ambiguous exactly when the kernel declares one.
struct ResetFallback {
	/// @brief Never defined or called; it exists only to collide with a kernel's own `reset`.
	static void reset();
};

/// @brief Derives from a kernel and the fallback, so that `&ResetProbe<K>::reset` is ill-formed exactly when K
/// declares a member named `reset`.
template <typename K>
struct ResetProbe : K, ResetFallback {};

/// @brief Whether K declares a member named `reset`, of any kind, detected by name as @ref declares_prepare is.
/// @details A `reset` of the wrong shape is seen here and rejected by kernel_base, never skipped. The wrappers call
/// `K::reset` exactly when this holds. K must be a non-final class.
export template <typename K>
concept declares_reset = std::is_class_v<K> && !std::is_final_v<K> && !requires { &ResetProbe<K>::reset; };

/// @brief Whether K's `reset` is exactly `static void reset(State&)`.
/// @details Checked by converting `&K::reset` to a pointer to that function type, which picks a static function of
/// exactly that type from an overload set, or a function template whose parameters deduce to exactly that type. A
/// `reset` of any other type is rejected, not converted.
export template <typename K>
concept resets_exactly = requires { static_cast<void (*)(typename K::State&)>(&K::reset); };

/// @brief Whether K's `prepare` is exactly `static kernel_block_t<K> prepare(const Coefficients&, State&,
/// std::size_t)`.
/// @details Checked as @ref resets_exactly is, by converting `&K::prepare` to a pointer to that function type: a
/// static function of exactly that type, or a function template whose parameters deduce to exactly that type, is
/// accepted. A template whose parameters cannot be deduced from it (one on a mode) and a `prepare` taking any other
/// type are rejected, never converted.
export template <typename K>
concept prepares_exactly = requires {
	static_cast<typename kernel_block<K>::type (*)(const typename K::Coefficients&, typename K::State&, std::size_t)>(
	    &K::prepare);
};

/// @brief A `run_length` every probe has, as PrepareFallback.
struct RunLengthFallback {
	/// @brief Never defined or called; it exists only to collide with a kernel's own `run_length`.
	static void run_length();
};
/// @brief Derives from a kernel and the fallback, as PrepareProbe.
template <typename K>
struct RunLengthProbe : K, RunLengthFallback {};
/// @brief A `prepare_run` every probe has, as PrepareFallback.
struct PrepareRunFallback {
	/// @brief Never defined or called; it exists only to collide with a kernel's own `prepare_run`.
	static void prepare_run();
};
/// @brief Derives from a kernel and the fallback, as PrepareProbe.
template <typename K>
struct PrepareRunProbe : K, PrepareRunFallback {};

/// @brief Whether K declares a member named `run_length` or `prepare_run`, of any kind, detected by name as @ref
/// declares_prepare is: a kernel declaring one of them, or one of the wrong shape, is rejected, never run whole.
export template <typename K>
concept declares_runs =
    std::is_class_v<K> && !std::is_final_v<K>
    && (!requires { &RunLengthProbe<K>::run_length; } || !requires { &PrepareRunProbe<K>::prepare_run; });

/// @brief Whether K's hooks are exactly `static std::size_t run_length(const Coefficients&, const State&,
/// std::size_t)` and `static void prepare_run(const Coefficients&, State&, std::size_t)`, checked as @ref
/// prepares_exactly is.
template <typename K>
concept runs_exactly = requires {
	static_cast<std::size_t (*)(const typename K::Coefficients&, const typename K::State&, std::size_t)>(
	    &K::run_length);
	static_cast<void (*)(const typename K::Coefficients&, typename K::State&, std::size_t)>(&K::prepare_run);
};

/// @brief Whether K declares a member named `kLoopState`, of any kind, so that a wrong one is seen and rejected by
/// kernel_base rather than ignored.
export template <typename K>
concept declares_loop_state = requires { K::kLoopState; };

/// @brief The type of the member a pointer to a data member of @p S points at; no `type` for anything else (a member
/// of another class, a member function, a value that is no member pointer).
template <typename P, typename S>
struct state_member {};

/// @brief The type of the member a pointer to a data member of @p S points at.
template <typename M, typename S>
requires std::is_object_v<M>
struct state_member<M S::*, S> {
	using type = M; ///< The member's type.
};

/// @brief Whether K's `kLoopState` is a static constant pointer to a data member of K's State itself.
/// @details Static, so `&K::kLoopState` is an ordinary pointer rather than a pointer to a member of K; constant, so the
/// wrappers' member access folds to a fixed offset rather than loading the pointer at run time.
template <typename K>
concept loop_state_names_member = std::is_pointer_v<decltype(&K::kLoopState)> && requires {
	typename std::bool_constant<(K::kLoopState != nullptr)>;
	typename state_member<std::remove_cv_t<decltype(K::kLoopState)>, typename K::State>::type;
};

/// @brief The part of K's State its step takes: K's State unless K's `kLoopState` names one of its members.
export template <typename K>
struct loop_state_of {
	using type = typename K::State; ///< The whole State.
};

/// @brief The member K's `kLoopState` names.
template <typename K>
requires loop_state_names_member<K>
struct loop_state_of<K> {
	using type = typename state_member<std::remove_cv_t<decltype(K::kLoopState)>, typename K::State>::type; ///< It.
};

/// @brief Whether K's `kLoopState`, if it declares one, names a data member of its State that is a plain value.
template <typename K>
concept loop_state_well_formed =
    !declares_loop_state<K> || (loop_state_names_member<K> && plain_value<typename loop_state_of<K>::type>);

/// @brief Whether moded K's `step<first mode>` is callable with Coefficients, Block and loop-state lvalues followed by
/// @p X, returning @p R.
template <typename K, typename R, typename... X>
concept moded_steps_returning =
    has_modes<K>
    && requires(const K::Coefficients& c, const kernel_block<K>::type& b, loop_state_of<K>::type& s, X... x) {
	       { K::template step<first_mode_v<typename K::Modes>>(c, b, s, x...) } -> std::same_as<R>;
       };

/// @brief Whether K, which has no modes, has a non-template `step` callable with Coefficients, Block and loop-state
/// lvalues followed by @p X, returning @p R.
template <typename K, typename R, typename... X>
concept unmoded_steps_returning =
    !has_modes<K>
    && requires(const K::Coefficients& c, const kernel_block<K>::type& b, loop_state_of<K>::type& s, X... x) {
	       { K::step(c, b, s, x...) } -> std::same_as<R>;
       };

/// @brief Whether K's `step` (at its first mode, when moded) takes @p X and returns @p R.
template <typename K, typename R, typename... X>
concept steps_returning = moded_steps_returning<K, R, X...> || unmoded_steps_returning<K, R, X...>;

/// @brief Whether K's step returns a StereoPair its step type: a stereo-output kernel's two outputs.
template <typename K, typename... X>
concept steps_stereo_with = steps_returning<K, StereoPair<typename K::step_type>, X...>;

/// @brief Whether moded K's `step<first mode>` is callable with Coefficients, Block and loop-state lvalues followed by
/// @p X, returning `step_type` (or, for a stereo-output kernel, StereoPair<step_type>).
template <typename K, typename... X>
concept moded_steps_with = has_modes<K>
                           && (moded_steps_returning<K, typename K::step_type, X...>
                               || moded_steps_returning<K, StereoPair<typename K::step_type>, X...>);

/// @brief Whether K, which has no modes, has a non-template `step` callable with Coefficients, Block and loop-state
/// lvalues followed by @p X, returning `step_type` (or StereoPair<step_type>).
template <typename K, typename... X>
concept unmoded_steps_with = !has_modes<K>
                             && (unmoded_steps_returning<K, typename K::step_type, X...>
                                 || unmoded_steps_returning<K, StereoPair<typename K::step_type>, X...>);

/// @brief Whether K's `step` is callable with Coefficients, Block and loop-state lvalues followed by @p X, returning
/// `step_type`. A moded kernel is checked at its first mode; a kernel without modes at its non-template `step`.
template <typename K, typename... X>
concept steps_with = moded_steps_with<K, X...> || unmoded_steps_with<K, X...>;

/// @brief Whether K's `step` takes @p X, then its Context when K declares one: what @ref steps_with checks for every
/// step form, so that a kernel with a Context provides each form with the context appended.
template <typename K, typename... X>
concept steps_with_context = (!has_context<K> && !has_memory<K> && steps_with<K, X...>)
                             || (has_context<K> && !has_memory<K> && steps_with<K, X..., typename K::Context&>)
                             || (has_memory<K> && !has_context<K> && steps_with<K, X..., const typename K::Memory&>);

/// @brief @ref steps_stereo_with with K's Context or Memory appended, as @ref steps_with_context appends them.
template <typename K, typename... X>
concept steps_stereo_with_context =
    (!has_context<K> && !has_memory<K> && steps_stereo_with<K, X...>)
    || (has_context<K> && !has_memory<K> && steps_stereo_with<K, X..., typename K::Context&>)
    || (has_memory<K> && !has_context<K> && steps_stereo_with<K, X..., const typename K::Memory&>);

/// @brief Whether K provides the generator step: step(c, b, s), with K's Context appended when it declares one.
template <typename K>
concept steps_as_generator = steps_with_context<K>;

/// @brief Whether K provides the processor step: step(c, b, s, x), with K's Context appended when it declares one.
export template <typename K>
concept steps_as_processor = steps_with_context<K, typename K::step_type>;

/// @brief Whether K provides the mixer step: step(c, b, s, a, b2), with K's Context appended when it declares one.
export template <typename K>
concept steps_as_mixer = steps_with_context<K, typename K::step_type, typename K::step_type>;

/// @brief Whether moded K's `process<first mode>(c, s, Signal<value_type>, Buffer<value_type>)` is callable.
template <typename K>
concept moded_processes_blocks = has_modes<K>
                                 && requires(const typename K::Coefficients& c, typename K::State& s,
                                             Signal<typename K::value_type> in, Buffer<typename K::value_type> out) {
	                                    {
		                                    K::template process<first_mode_v<typename K::Modes>>(c, s, in, out)
	                                    } -> std::same_as<void>;
                                    };

/// @brief Whether K, which has no modes, has a non-template `process(c, s, Signal<value_type>, Buffer<value_type>)`.
template <typename K>
concept unmoded_processes_blocks = !has_modes<K>
                                   && requires(const typename K::Coefficients& c, typename K::State& s,
                                               Signal<typename K::value_type> in, Buffer<typename K::value_type> out) {
	                                      { K::process(c, s, in, out) } -> std::same_as<void>;
                                      };

/// @brief Whether K provides the block-staged form: process(c, s, Signal<value_type>, Buffer<value_type>). A moded
/// kernel is checked at its first mode; a kernel without modes at its non-template `process`.
export template <typename K>
concept processes_blocks = moded_processes_blocks<K> || unmoded_processes_blocks<K>;

/// @brief The function type of a control kernel's `advance`: `value_type (const Coefficients&, State&, std::size_t)`.
template <typename K>
using advance_fn = typename K::value_type(const typename K::Coefficients&, typename K::State&, std::size_t);

/// @brief Whether moded K's `advance<M>` is exactly `static value_type advance(const Coefficients&, State&,
/// std::size_t)` at mode @p M: a static function template whose specialisation at @p M has that type.
template <typename K, auto M>
concept advances_exactly_at = requires { static_cast<advance_fn<K>*>(&K::template advance<M>); };

/// @brief Whether moded K's `advance<M>` has the exact signature at every mode of the ModeList @p List.
template <typename K, typename List>
inline constexpr bool advances_at_every_mode_v = false;

/// @brief Whether moded K's `advance<M>` has the exact signature at every mode of the ModeList @p List.
template <typename K, auto... Ms>
inline constexpr bool advances_at_every_mode_v<K, ModeList<Ms...>> = (advances_exactly_at<K, Ms> && ...);

/// @brief Whether moded K's `advance<M>` is exactly `static value_type advance(const Coefficients&, State&,
/// std::size_t)` at every listed mode.
template <typename K>
concept moded_advances_blocks = has_modes<K> && advances_at_every_mode_v<K, typename K::Modes>;

/// @brief Whether K, which has no modes, has exactly `static value_type advance(const Coefficients&, State&,
/// std::size_t)`.
/// @details Checked as @ref prepares_exactly is: a static function of exactly that type, or a function template whose
/// parameters deduce to exactly that type, is accepted; an `advance` taking any other type is rejected.
template <typename K>
concept unmoded_advances_blocks = !has_modes<K> && requires { static_cast<advance_fn<K>*>(&K::advance); };

/// @brief Whether K provides the control form: `advance(c, s, n)`, exactly `static value_type advance(const
/// Coefficients&, State&, std::size_t)`. A moded kernel's `advance` is a template on the mode with that signature at
/// every listed mode; a kernel without modes has an `advance` whose address converts to that exact function type.
template <typename K>
concept advances_blocks = moded_advances_blocks<K> || unmoded_advances_blocks<K>;

/// @brief How many of the five forms K provides; a kernel provides exactly one.
template <typename K>
inline constexpr int kernel_form_count_v =
    static_cast<int>(steps_as_generator<K>) + static_cast<int>(steps_as_processor<K>)
    + static_cast<int>(steps_as_mixer<K>) + static_cast<int>(processes_blocks<K>)
    + static_cast<int>(advances_blocks<K>);

/// @brief Whether K is a non-final class declaring the types every kernel has.
template <typename K>
concept declares_kernel_types = std::is_class_v<K> && !std::is_final_v<K> && requires {
	typename K::value_type;
	typename K::step_type;
	typename K::Settings;
	typename K::Coefficients;
	typename K::State;
};

/// @brief K steps one sample (or frame) at a time: its step type is its value type.
export template <typename K>
concept scalar_step_kernel = std::same_as<typename K::step_type, typename K::value_type>;

/// @brief Whether a wrapper has a loop for K's step type over its value type: the step type is the value type, or a
/// vector whose header specialises @ref step_traits (`QVec<F>` over Q<F>, StereoVector over StereoSample).
template <typename K>
concept supported_step_pair = scalar_step_kernel<K> || step_traits<K>::kVector;

/// @brief Whether K has `static Coefficients coefficients(const Settings&)`.
template <typename K>
concept computes_coefficients = requires(const typename K::Settings& settings) {
	{ K::coefficients(settings) } -> std::same_as<typename K::Coefficients>;
};

/// @brief Whether K declares a `Block`.
template <typename K>
concept declares_block = requires { typename K::Block; };

/// @brief Whether K's `prepare`, if it declares one, is exactly the stated signature, and whether a declared `Block`
/// has a `prepare` to make it.
template <typename K>
concept prepare_well_formed =
    (!declares_prepare<K> || prepares_exactly<K>) && (!declares_block<K> || declares_prepare<K>);

/// @brief Whether K's `reset`, if it declares one, is exactly `static void reset(State&)`.
template <typename K>
concept reset_well_formed = !declares_reset<K> || resets_exactly<K>;

} // namespace deluge::dsp::detail

export namespace deluge::dsp {

/// @brief Whether `Mono` and `Linked` step K's member loop state in place rather than on a local copy.
/// @details False unless K declares `static constexpr bool kStateInPlace` true. The wrappers normally copy the loop
/// state to locals for the block and write it back, so a scalar loop state stays in registers across the loop.
/// Declare the trait when the loop state cannot live in registers (an array or a ring of hundreds of bytes): the copy
/// would then cost a load and a store of all of it per block, and the loop reads and writes the member by index
/// anyway. A declaring kernel behaves identically; only where the loop state lives during the block differs. The
/// output buffer may alias the component, as with any member State, so the compiler cannot assume the buffer and the
/// State are disjoint. A kernel declaring it is never @ref lane_packable.
template <typename K>
inline constexpr bool state_in_place_v = false;

} // namespace deluge::dsp

namespace deluge::dsp {

/// @brief Whether the wrappers step K's member loop state in place; K declares `kStateInPlace` as a `const bool`.
template <typename K>
requires std::same_as<std::remove_cv_t<decltype(K::kStateInPlace)>, bool>
inline constexpr bool state_in_place_v<K> = K::kStateInPlace;

} // namespace deluge::dsp

namespace deluge::dsp::detail {

/// @brief Whether K's runs, if it declares them, are exactly their signatures, on a step of one sample at a time that
/// steps the whole State on a copy.
template <typename K>
concept runs_well_formed =
    !declares_runs<K> || (runs_exactly<K> && scalar_step_kernel<K> && !declares_loop_state<K> && !state_in_place_v<K>);

} // namespace deluge::dsp::detail

export namespace deluge::dsp {

/// @brief K::Block if K declares one, else EmptyBlock.
template <typename K>
using kernel_block_t = typename detail::kernel_block<K>::type;

/// @brief K's per-block values over V: K's `BlockT<V>` when it declares one, else @ref kernel_block_t<K> for every V.
/// @details A float kernel whose per-block values differ per lane (a modal bank's per-mode filter terms) writes its
/// Block over V as it writes its Coefficients and State, with `using Block = BlockT<f32>;` and a `prepare` templated
/// over V returning `BlockT<V>`. Poly and Bank hold `kernel_block_over_t<K, Pack<f32, N>>`; Mono holds the f32 one.
template <typename K, typename V>
struct kernel_block_over {
	using type = kernel_block_t<K>; ///< One Block for every lane.
};

/// @brief Resolves to K::BlockT<V> when K declares it.
template <typename K, typename V>
requires requires { typename K::template BlockT<V>; }
struct kernel_block_over<K, V> {
	using type = K::template BlockT<V>; ///< One Block over V.
};

/// @brief See @ref kernel_block_over.
template <typename K, typename V>
using kernel_block_over_t = kernel_block_over<K, V>::type;

/// @brief K's Memory reports whether it points at storage: `bool valid() const`. While it does not, Mono and Poly
/// render silence and leave the state as it is, so a kernel rendered before its owner hands the memory over is quiet
/// rather than reading through a null pointer.
template <typename K>
concept memory_reports_validity = has_memory<K> && requires(const K::Memory& m) {
	{ m.valid() } -> std::same_as<bool>;
};

/// @brief K's Memory (only for a K that @ref has_memory).
template <has_memory K>
using kernel_memory_t = K::Memory;

/// @brief K's Context (only for a K that @ref has_context).
template <has_context K>
using kernel_context_t = typename K::Context;

/// @brief The part of K's State its step takes: the member K's `kLoopState` names, else the whole State.
/// @details A kernel declares `static constexpr auto kLoopState = &State::member;` when much of its State is touched
/// only once per block (by `prepare` and the events): the wrappers then copy only that member around the loop, and
/// `step` takes it. `prepare`, `reset` and the events still take the whole State.
template <typename K>
using loop_state_t = typename detail::loop_state_of<K>::type;

/// @brief Whether K's partial last vector advances its state by the active lane count (true) or a whole vector.
/// @details False unless K declares `static constexpr bool kPartialStepAdvancesByCount`. A vector kernel whose state
/// persists across blocks declares it true and provides the counted `step` overload taking a trailing ActiveLanes.
/// The generator and processor concepts require that overload when this is true, and reject the declaration on a
/// scalar step; the mixer and staged concepts reject it, having no partial step.
template <typename K>
inline constexpr bool partial_step_advances_by_count_v = false;

/// @brief Whether K's partial last vector advances its state by the active lane count (true) or a whole vector.
template <typename K>
requires std::same_as<std::remove_cv_t<decltype(K::kPartialStepAdvancesByCount)>, bool>
inline constexpr bool partial_step_advances_by_count_v<K> = K::kPartialStepAdvancesByCount;

/// @brief N consecutive vectors, one per chain of a chained step (see @ref chains_of_v).
template <typename T, std::size_t N>
struct ChainVectors {
	std::array<T, N> v; ///< The vectors, chain 0 first.
};

/// @brief How many chains K's chained step runs at once: K::kChains, or 1 when K declares none.
/// @details A 32-bit vector kernel whose step is one long dependency chain declares `static constexpr std::size_t
/// kChains = N` (N > 1) and `step_chains` (a template on the mode for a moded kernel), taking each input as
/// `ChainVectors<step_type, N>` of consecutive vectors and returning the N outputs the same way. It must compute
/// exactly what N calls of `step` in a row compute, state included; it exists to write the N chains' instructions
/// interleaved, stage by stage, which the A9 needs to overlap them and which an unrolled loop of `step` does not give.
/// `Mono` runs every whole group of N vectors through it, then the rest of the block, the partial vector included,
/// through `step`. Only `Mono`'s vector loop runs chains: a scalar or stereo kernel declaring kChains is rejected.
template <typename K>
inline constexpr std::size_t chains_of_v = 1;

/// @brief K's chain count, when it declares one: a `std::size_t`, or the build fails here rather than ignoring it.
template <typename K>
requires requires { K::kChains; }
inline constexpr std::size_t chains_of_v<K> = [] {
	static_assert(std::same_as<std::remove_cv_t<decltype(K::kChains)>, std::size_t>, "kChains must be a std::size_t");
	static_assert(K::kChains > 1, "kChains must be more than one chain");
	return K::kChains;
}();

} // namespace deluge::dsp

namespace deluge::dsp::detail {
/// @brief A `mono_block` every probe has, so that naming `mono_block` in a class derived from both it and a kernel is
/// ambiguous exactly when the kernel declares one.
struct MonoBlockFallback {
	/// @brief Never defined or called; it exists only to collide with a kernel's own `mono_block`.
	static void mono_block();
};

/// @brief Derives from a kernel and the fallback, so that `&MonoBlockProbe<K>::mono_block` is ill-formed exactly when
/// K declares a member named `mono_block`.
template <typename K>
struct MonoBlockProbe : K, MonoBlockFallback {};
} // namespace deluge::dsp::detail

export namespace deluge::dsp {

/// @brief Whether K declares its own one-lane block loop, `mono_block`, detected by name as @ref
/// detail::declares_prepare is, so one of the wrong shape fails to build rather than being skipped.
/// @details A scalar-step kernel without a Context or Memory may declare `static void mono_block(const Coefficients&,
/// const Block&, LoopState&, value_type* out, std::ptrdiff_t n, const value_type* in...)` (a template on the mode for
/// a moded kernel), taking its inputs as the step does. `Mono` calls it in place of its loop of `step`, after
/// `prepare` and inside the one mode dispatch, on the same local loop state. It must compute exactly what n calls of
/// `step` in a row compute, output and state, bit for bit, and give the same result when an input and `out` are the
/// same buffer; it exists to reorder one lane's work across samples (the arithmetic that feeds a recurrence but does
/// not depend on it, taken four samples a pack ahead of the recurrence), which a loop of `step` cannot. `Poly`,
/// `Linked` and `Bank` never call it: their lanes are already the packs.
template <typename K>
concept has_mono_block =
    std::is_class_v<K> && !std::is_final_v<K> && !requires { &detail::MonoBlockProbe<K>::mono_block; };

/// @brief The shape every kernel has: value/step types, Settings → Coefficients (pure), State, optional prepare.
/// @details Requires:
/// - a non-final class declaring `value_type`, `step_type` and `Settings`, with a step type a wrapper has a loop
///   for: the value type itself, `QVec<F>` over Q<F> blocks, or StereoVector over StereoSample blocks;
/// - `Coefficients`, `State` and kernel_block_t<K> as plain value structs (default-constructible, trivially
///   copyable);
/// - `static Coefficients coefficients(const Settings&)`;
/// - when K declares any member named `prepare`, exactly `static kernel_block_t<K> prepare(const Coefficients&,
///   State&, std::size_t n)`, called once per block of @c n samples. @c n may be 0: an empty block still prepares.
///   A non-static or mismatched `prepare`, or a template whose parameters do not deduce to that signature (one on a
///   mode), fails here rather than being skipped;
/// - when K declares a `Block`, a `prepare` to make it;
/// - when K declares any member named `reset`, exactly `static void reset(State&)`, the reset quirk the wrappers
///   call instead of assigning `State{}`. A non-static or otherwise mis-shaped `reset` fails here rather than being
///   skipped;
/// - when K declares any member named `kLoopState`, a pointer to a data member of K's State that is a plain value
///   struct (see @ref loop_state_t); `step` then takes that member, and is checked with it;
/// - when K has modes, a default `Coefficients{}` that is a constant expression naming a listed mode, since a
///   default-constructed wrapper dispatches on it (an enumeration member defaults to its zero enumerator, so a kernel
///   whose zero enumerator is not listed gives `mode` a default member initialiser).
template <typename K>
concept kernel_base =
    detail::declares_kernel_types<K> && detail::supported_step_pair<K> && plain_value<typename K::Coefficients>
    && plain_value<typename K::State> && plain_value<kernel_block_t<K>> && detail::computes_coefficients<K>
    && detail::prepare_well_formed<K> && detail::reset_well_formed<K> && detail::loop_state_well_formed<K>
    && detail::runs_well_formed<K> && (!has_modes<K> || detail::default_mode_listed<K>);

/// @brief A kernel that is prepared again within a block: `run_length(c, s, n)`, how many of the next @c n samples it
/// may take before that, and `prepare_run(c, s, m)`, called before exactly @c m samples of steps.
/// @details A wrapper renders its block as runs: it asks `run_length` for what is left, prepares that many, steps
/// them, and asks again. What changes only at a stage's end is work for `prepare_run`, so the step has no test for it.
/// - `run_length` changes nothing. An answer past @c n is @c n, and 0 is 1. A copy in its reset State asks for no split
///   (it answers @c n), so a parked lane does not split its neighbours' blocks.
/// - `prepare`, for a kernel that declares one too, is still called once, before the block's first run, for the whole
///   block. An empty block has no run.
/// - The two are declared together, exactly `static std::size_t run_length(const Coefficients&, const State&,
///   std::size_t)` and `static void prepare_run(const Coefficients&, State&, std::size_t)` (for a @ref poly_kernel,
///   templates over V), by a kernel whose step is one sample and which declares no `kLoopState`.
template <typename K>
concept runs_kernel = kernel_base<K> && detail::declares_runs<K>;

/// @brief A kernel generating its output: `step(c, b, s) -> step_type`, and no other form. When K declares
/// kPartialStepAdvancesByCount, which only a vector step may (a scalar loop has no partial step), also the counted
/// `step(c, b, s, ActiveLanes) -> step_type`.
/// @details Checked at K's first mode, or at the non-template step when K has no modes.
template <typename K>
concept generator_kernel = kernel_base<K> && detail::kernel_form_count_v<K> == 1 && detail::steps_as_generator<K>
                           && (!partial_step_advances_by_count_v<K>
                               || (!detail::scalar_step_kernel<K> && detail::steps_with_context<K, ActiveLanes>));

/// @brief A kernel transforming its input: `step(c, b, s, x) -> step_type`, and no other form. When K declares
/// kPartialStepAdvancesByCount, which only a vector step may (a scalar loop has no partial step), also the counted
/// `step(c, b, s, x, ActiveLanes) -> step_type`.
/// @details Checked at K's first mode, or at the non-template step when K has no modes.
template <typename K>
concept processor_kernel =
    kernel_base<K> && detail::kernel_form_count_v<K> == 1 && detail::steps_as_processor<K>
    && (!partial_step_advances_by_count_v<K>
        || (!detail::scalar_step_kernel<K> && detail::steps_with_context<K, typename K::step_type, ActiveLanes>));

/// @brief A kernel combining two inputs: `step(c, b, s, a, b2) -> step_type`, and no other form.
/// @details Checked at K's first mode, or at the non-template step when K has no modes. A mixer has no counted
/// partial step, so it must not declare kPartialStepAdvancesByCount.
template <typename K>
concept mixer_kernel = kernel_base<K> && detail::kernel_form_count_v<K> == 1
                       && detail::steps_as_mixer<K> && !partial_step_advances_by_count_v<K>;

/// @brief A block-staged kernel: process(c, s, Signal<value_type>, Buffer<value_type>) instead of step.
/// @details For arithmetic that reads a whole block, shapes it, then writes the whole block (the delay's tape I/O);
/// every other kernel is written as a `step`. It provides no `step` at any arity and has no partial step, so it must
/// not declare kPartialStepAdvancesByCount. `process` takes no Block, so a staged kernel declares no `prepare`: its
/// per-block work is `process` itself. A moded staged kernel's `process` is a template on the mode, checked at its
/// first mode.
///
/// **In place.** `process` must give the same result when `in` and `out` are the same buffer, as every wrapper path
/// does: the app renders in place. A `process` that reads a sample after writing one it has not yet read (a
/// reversal written front to back, a look-ahead) reads its own output; it stages what it still needs before
/// overwriting it.
///
/// It has no step, so it declares no `kLoopState`.
template <typename K>
concept staged_kernel = kernel_base<K> && detail::kernel_form_count_v<K> == 1 && detail::processes_blocks<K>
                        && !partial_step_advances_by_count_v<K> && !detail::declares_prepare<K>
                        && !detail::declares_runs<K> && !detail::declares_loop_state<K> && !has_context<K>;

/// @brief A block-rate kernel: `advance(c, s, n) -> value_type` moves a control signal on by a whole block of @c n
/// samples, and no other form.
/// @details For a block-rate signal whose arithmetic is per block, not per sample: an envelope or a duck that the
/// owner reads once per block and applies as one value. `Control` calls `advance` once per block; @c n is the block's
/// length in samples and may be 0, so an empty block still makes one call. The signature is exact, as `prepare`'s and
/// `reset`'s are: `static value_type advance(const Coefficients&, State&, std::size_t n)`, or, when K has modes,
/// `template <Mode M> static value_type advance(...)` with that signature at every listed mode. It is checked by
/// converting `advance`'s address to a pointer to that function type, so a function template whose parameters deduce
/// to exactly that type is accepted too. An `advance` taking its count as any other type (an `int`, or a `uint32_t`
/// where that is not `std::size_t`) is rejected, not converted.
///
/// The block is the step, so a control kernel:
/// - steps a scalar (`step_type` is `value_type`);
/// - declares no `prepare` and so no `Block` (its per-block work is `advance` itself);
/// - declares no kPartialStepAdvancesByCount, having no vector to end partially;
/// - declares no `kLoopState`: it has no step.
template <typename K>
concept control_kernel = kernel_base<K> && detail::kernel_form_count_v<K> == 1 && detail::advances_blocks<K>
                         && detail::scalar_step_kernel<K> && !detail::declares_prepare<K> && !detail::declares_runs<K>
                         && !partial_step_advances_by_count_v<K> && !detail::declares_loop_state<K> && !has_context<K>;

/// @brief A kernel of any form; a class satisfies at most one of the five form concepts.
template <typename K>
concept kernel = generator_kernel<K> || processor_kernel<K> || mixer_kernel<K> || staged_kernel<K> || control_kernel<K>;

/// @brief A float generator, processor or mixer kernel whose step returns two outputs, StereoPair<f32> (StereoPair<V>
/// written over V): left and right, or out and aux. Its `value_type` and `step_type` stay f32; Mono, Poly and Bank
/// render it into two buffers (see their stereo `render_block`s), and Chain does not take it.
template <typename K>
concept stereo_output_kernel =
    (generator_kernel<K> || processor_kernel<K> || mixer_kernel<K>) && std::same_as<typename K::step_type, f32>
    && (detail::steps_stereo_with_context<K> || detail::steps_stereo_with_context<K, f32>
        || detail::steps_stereo_with_context<K, f32, f32>);

/// @brief Whether K has modes (K::Modes is a ModeList and Coefficients has a `mode` member).
/// @details The `mode` member has the list's mode type; the wrapper dispatches on it once per block with
/// with_mode. All of a kernel's modes share one State, and a moded kernel's `step`, `process` or `advance` is a
/// template on the mode. Its default `Coefficients{}` names a listed mode (kernel_base requires it), so a
/// default-constructed wrapper's first block dispatches on a mode the kernel has.
template <typename K>
concept moded_kernel = kernel<K> && has_modes<K>;

} // namespace deluge::dsp

namespace deluge::dsp::detail {

/// @brief The lane pack the opt-in is detected at: two lanes of K's value type.
template <typename K>
using ProbePack = Pack<typename K::value_type, 2>;

/// @brief Whether K declares `static constexpr bool kLanePackable = true`.
template <typename K>
concept declares_lane_packable = requires {
	requires std::same_as<std::remove_cv_t<decltype(K::kLanePackable)>, bool>;
	requires K::kLanePackable;
};

/// @brief Whether K's state is written over its value type: `StateT<value_type>` is K's State, and `StateT<P>` holds
/// every member as a P, so a pack of N lanes is N States side by side, member by member.
/// @details Checked by size: a pack's state is the probe width's times a State's, and both copy as plain bytes. The
/// size shows every member is a P only while the packed state is aligned as a Q31 word is, so that no padding can make
/// up a member of another type; an over-aligned packed state is rejected.
template <typename K, typename P>
concept state_written_over_value =
    requires { typename K::template StateT<P>; }
    && std::same_as<typename K::template StateT<typename K::value_type>, typename K::State>
    && plain_value<typename K::template StateT<P>> && std::is_trivially_copyable_v<typename K::State>
    && sizeof(typename K::State) % sizeof(std::int32_t) == 0
    && alignof(typename K::template StateT<P>) == alignof(std::int32_t)
    && sizeof(typename K::template StateT<P>) == 2 * sizeof(typename K::State);

/// @brief Whether K's `step` written over a value type is callable at pack P, with the form's step values as P's, and
/// returns a P: `step<first mode, P>` for a moded kernel, `step<P>` for one without modes.
template <typename K, typename P, typename... X>
concept steps_packed_with =
    requires(const typename K::Coefficients& c, const EmptyBlock& b, typename K::template StateT<P>& s, X... x) {
	    requires((has_modes<K> && requires {
		             { K::template step<first_mode_v<typename K::Modes>, P>(c, b, s, x...) } -> std::same_as<P>;
	             }) || (!has_modes<K> && requires {
		             { K::template step<P>(c, b, s, x...) } -> std::same_as<P>;
	             }));
    };

/// @brief Whether K's step at pack P takes the step values K's form takes: none, one or two.
template <typename K, typename P>
concept steps_packed =
    (generator_kernel<K> && steps_packed_with<K, P>) || (processor_kernel<K> && steps_packed_with<K, P, P>)
    || (mixer_kernel<K> && steps_packed_with<K, P, P, P>);

} // namespace deluge::dsp::detail

export namespace deluge::dsp {

/// @brief Whether K opts in to the op-major step: written once over its value type, it steps every lane of a frame
/// as one @ref Pack.
/// @details K declares:
/// - `static constexpr bool kLanePackable = true`;
/// - `template <class V> struct StateT`, every member a V, with `using State = StateT<value_type>`;
/// - `template <Mode M, class V> static V step(const Coefficients&, const EmptyBlock&, StateT<V>&, …)` (without the
///   mode when K has none), its arithmetic written so it resolves for its value type and for a Pack of it:
///   deluge.base.numeric.fixed_point's operations, which `:lanes` applies lane by lane.
///
/// The coefficients stay scalar: every lane shares them, and a pack's operations broadcast a scalar operand. K is a
/// generator, processor or mixer kernel stepping one Q<F> sample. The op-major step is not offered to a
/// kernel that declares a `prepare`, whose Block may depend on each lane's State, nor to one with a `reset` quirk,
/// which acts on one State, nor to one declaring `kLoopState` or `kStateInPlace`, whose State is not one set of
/// registers: `Linked` steps those lane by lane. Nor to one with a Context, whose lanes draw on it in turn: a packed
/// step would draw for every lane at once.
template <typename K>
concept lane_packable =
    (generator_kernel<K> || processor_kernel<K> || mixer_kernel<K>)
    && detail::q_sample<typename K::value_type> && std::same_as<typename K::step_type, typename K::value_type>
    && detail::declares_lane_packable<K> && !detail::declares_prepare<K> && !detail::declares_runs<K>
    && !detail::declares_reset<K> && !detail::declares_loop_state<K> && !state_in_place_v<K> && !has_context<K>
    && detail::state_written_over_value<K, detail::ProbePack<K>> && detail::steps_packed<K, detail::ProbePack<K>>;

} // namespace deluge::dsp

namespace deluge::dsp::detail {

/// @brief Whether K's op-major opt-in, if it declares one, is met: K is @ref lane_packable, or it declares a `prepare`,
/// a `reset` quirk, `kLoopState` or `kStateInPlace`, which keep it lane by lane by design.
/// @details False exactly for a kernel that declares `kLanePackable = true` but whose StateT or step is not written
/// over its value type. `Linked` rejects such a kernel rather than step it lane by lane unannounced.
export template <typename K>
concept lane_pack_opt_in_met = !declares_lane_packable<K> || declares_prepare<K> || declares_reset<K>
                               || declares_loop_state<K> || state_in_place_v<K> || lane_packable<K>;

} // namespace deluge::dsp::detail

namespace deluge::dsp::detail {

/// @brief Whether @p Event is an event `run_event` passes the coefficients to: callable as
/// `Event(const Coefficients&, State&, A...)`, and taking the state by non-const reference.
/// @details An event callable with a const State takes it by value or by const reference, so it could not change the
/// wrapper's state; it is not an event.
export template <typename K, auto Event, typename... A>
concept event_takes_coefficients =
    std::is_invocable_v<decltype(Event), const typename K::Coefficients&, typename K::State&, A...>
    && !std::is_invocable_v<decltype(Event), const typename K::Coefficients&, const typename K::State&, A...>;

/// @brief Whether @p Event is an event `run_event` passes the state alone to: callable as
/// `Event(State&, A...)`, and taking the state by non-const reference.
/// @details An event callable with a const State takes it by value or by const reference, so it could not change the
/// wrapper's state; it is not an event.
export template <typename K, auto Event, typename... A>
concept event_takes_state = std::is_invocable_v<decltype(Event), typename K::State&, A...>
                            && !std::is_invocable_v<decltype(Event), const typename K::State&, A...>;

/// @brief False for every @p Event, so that a `static_assert` on it fails only when instantiated.
template <auto Event>
inline constexpr bool unsupported_event_v = false;

/// @brief Run the event @p Event on @p state: with @p coefficients when it takes them, else without.
/// @tparam K The kernel whose State the event changes.
/// @tparam Event A function taking K's State by non-const reference, and optionally K's Coefficients first: the two
/// shapes `Control::on`, `Mono::on` and `Linked::on` accept. Any other shape fails to compile.
/// @param args The event's own arguments, after the coefficients and state.
/// @return What @p Event returns, a reference included.
export template <typename K, auto Event, typename... A>
[[gnu::always_inline]] decltype(auto) run_event(const typename K::Coefficients& coefficients, typename K::State& state,
                                                A&&... args) {
	if constexpr (event_takes_coefficients<K, Event, A...>) {
		return Event(coefficients, state, std::forward<A>(args)...);
	}
	else if constexpr (event_takes_state<K, Event, A...>) {
		return Event(state, std::forward<A>(args)...);
	}
	else {
		static_assert(unsupported_event_v<Event>,
		              "an event is event(const Coefficients&, State&, args...) or event(State&, args...)");
	}
}

/// @brief Set @p s to K's reset State: K's `static void reset(State&)` quirk when it declares one, else `State{}`.
/// @details The one reset rule: `Control::reset`, `Mono::reset`, lane-by-lane `Linked::reset`, and a chain's `reset`
/// and `reset_part` all call it, so they agree under every wrapper by construction.
export template <typename K>
[[gnu::always_inline]] inline void reset_state(typename K::State& s) {
	if constexpr (declares_reset<K>) {
		K::reset(s);
	}
	else {
		s = typename K::State{};
	}
}

} // namespace deluge::dsp::detail

/// @brief The calls a wrapper makes on a kernel, public so that a composed kernel makes the same calls on its parts.
/// @details `Mono`, `Linked` (`Stereo` is `Linked<K, 2>`) and `Control` call a kernel through these alone: @ref
/// prepare_block, @ref dispatch_mode, then @ref step_at (on @ref loop_state of the State), @ref process_at or @ref
/// advance_at for the kernel's form; for a @ref lane_packable kernel, which `Linked` steps op-major, @ref dispatch_mode
/// then @ref step_packed_at. A kernel built from smaller kernels prepares each part with @ref prepare_block and steps
/// each part with @ref step_at, so it never has to know whether a part declares `prepare` or has modes. Everything here
/// runs per block or per step and is `[[gnu::always_inline]]`.
export namespace deluge::dsp::kernel_ops {

/// @brief The mode a kernel without modes is stepped at: a placeholder @ref step_at, @ref process_at and @ref
/// advance_at are templated on and ignore.
enum class NoMode : uint8_t { NONE };

/// @brief K's per-block values for a block of @p n samples: its `prepare` when it declares one, else an
/// EmptyBlock.
/// @tparam C K's Coefficients, deduced; for a @ref poly_kernel, its `CoefficientsT` over a Pack under Poly and Bank.
/// @tparam S K's State, deduced; for a @ref poly_kernel, its `StateT` over a Pack under Poly and Bank.
/// @param c K's coefficients.
/// @param s K's state, which `prepare` may update.
/// @param n The block's length in samples (frames for a stereo kernel); may be 0.
/// @return The block's values, which every step of the block receives: kernel_block_t<K>, or K's BlockT over the
/// coefficients' value type for a kernel declaring one (@ref kernel_block_over_t).
template <kernel K, typename C = K::Coefficients, typename S = K::State>
[[gnu::always_inline]] inline auto prepare_block([[maybe_unused]] const C& c, [[maybe_unused]] S& s,
                                                 [[maybe_unused]] std::size_t n) {
	if constexpr (detail::declares_prepare<K>) {
		return K::prepare(c, s, n);
	}
	else {
		return kernel_block_t<K>{};
	}
}

/// @brief How many of the next @p n samples K may take before it is prepared again: at least 1, at most @p n; @p n
/// for a kernel without runs.
/// @param n What is left of the block, at least 1.
template <kernel K, typename C = K::Coefficients, typename S = K::State>
[[nodiscard, gnu::always_inline]] inline std::size_t run_length([[maybe_unused]] const C& c,
                                                                [[maybe_unused]] const S& s, std::size_t n) {
	if constexpr (runs_kernel<K>) {
		return std::clamp<std::size_t>(K::run_length(c, s, n), 1, n);
	}
	else {
		return n;
	}
}

/// @brief K's `prepare_run` for exactly @p m samples, when it declares runs.
template <kernel K, typename C = K::Coefficients, typename S = K::State>
[[gnu::always_inline]] inline void prepare_run([[maybe_unused]] const C& c, [[maybe_unused]] S& s,
                                               [[maybe_unused]] std::size_t m) {
	if constexpr (runs_kernel<K>) {
		K::prepare_run(c, s, m);
	}
}

/// @brief K's per-block values for a block of @p n samples, written into @p out: K's `prepare_into(c, s, n, out)` when
/// it declares one (a kernel whose Block is large fills it where its wrapper keeps it, rather than returning a copy),
/// else @ref prepare_block assigned to @p out.
template <kernel K, typename C, typename S, typename B>
[[gnu::always_inline]] inline void prepare_block_into(const C& c, S& s, std::size_t n, B& out) {
	if constexpr (requires { K::prepare_into(c, s, n, out); }) {
		K::prepare_into(c, s, n, out);
	}
	else {
		out = prepare_block<K>(c, s, n);
	}
}

/// @brief Call @p body.template operator()<M>() once: at the mode of @p c for a moded kernel, through with_mode,
/// else at NoMode::NONE.
/// @tparam K The kernel whose mode is dispatched on.
/// @tparam C K's Coefficients, deduced; for a @ref poly_kernel, its `CoefficientsT` over a Pack under Poly and Bank.
/// @tparam Body The callable run at the mode.
/// @param c K's coefficients, whose `mode` a moded kernel dispatches on.
/// @param body A callable with a templated call operator taking the mode as its sole non-type argument.
template <kernel K, typename C = K::Coefficients, typename Body>
[[gnu::always_inline]] inline void dispatch_mode([[maybe_unused]] const C& c, Body&& body) {
	if constexpr (moded_kernel<K>) {
		with_mode<typename K::Modes>(c.mode, std::forward<Body>(body));
	}
	else {
		std::forward<Body>(body).template operator()<NoMode::NONE>();
	}
}

/// @brief The part of @p s K's step takes: the member K's `kLoopState` names, or @p s itself when K declares none.
template <kernel K>
[[nodiscard]] [[gnu::always_inline]] inline loop_state_t<K>& loop_state(typename K::State& s) {
	if constexpr (detail::declares_loop_state<K>) {
		return s.*K::kLoopState;
	}
	else {
		return s;
	}
}

/// @brief One `step` of K at mode @p M: `K::step<M>` for a moded kernel; for a kernel without modes, its
/// non-template `step`, with @p M ignored (pass NoMode::NONE).
/// @tparam C K's Coefficients, deduced; for a @ref poly_kernel, its `CoefficientsT` over a Pack under Poly and Bank.
/// @tparam S K's loop state, deduced; for a @ref poly_kernel, its whole `StateT` over a Pack under Poly and Bank.
/// @param c K's coefficients.
/// @param block K's per-block values, from @ref prepare_block.
/// @param s K's loop state (@ref loop_state).
/// @param x The step's inputs: none, one or two step values, then an ActiveLanes for the counted partial step.
/// @return The step's output: one `K::step_type`, or one Pack of them under Poly and Bank.
template <kernel K, auto M, typename C = K::Coefficients, typename S = loop_state_t<K>, typename B = kernel_block_t<K>,
          typename... X>
[[gnu::always_inline]] inline auto step_at(const C& c, const B& block, S& s, X&&... x) {
	if constexpr (moded_kernel<K>) {
		return K::template step<M>(c, block, s, std::forward<X>(x)...);
	}
	else {
		return K::step(c, block, s, std::forward<X>(x)...);
	}
}

/// @brief One `step` of K at mode @p M as a wrapper's loop calls it: @ref step_at with K's context appended after the
/// inputs when K @ref has_context, or K's Memory appended when K @ref has_memory (the wrapper passes its Memory as
/// @p context then), and @p context ignored otherwise.
/// @param c K's coefficients.
/// @param block K's per-block values, from @ref prepare_block.
/// @param s K's loop state (@ref loop_state).
/// @param context The block-local context (a detail::NoContext for a kernel without one).
/// @param x The step's inputs, then an ActiveLanes for the counted partial step.
/// @return The step's output: one `K::step_type`, or StereoPair one for a @ref stereo_output_kernel.
template <kernel K, auto M, typename Context, typename... X>
[[gnu::always_inline]] inline auto step_with(const typename K::Coefficients& c, const kernel_block_t<K>& block,
                                             loop_state_t<K>& s, [[maybe_unused]] Context& context, X&&... x) {
	if constexpr (has_context<K> || has_memory<K>) {
		return step_at<K, M>(c, block, s, std::forward<X>(x)..., context);
	}
	else {
		return step_at<K, M>(c, block, s, std::forward<X>(x)...);
	}
}

/// @brief One op-major `step` of K at mode @p M over pack P: every lane of a frame at once, with the coefficients
/// shared. `K::step<M, P>` for a moded kernel; `K::step<P>` for one without modes, with @p M ignored.
/// @param c K's coefficients, shared by every lane.
/// @param s The packed state: lane i of each member is lane i's State.
/// @param x The step's inputs: none, one or two packs.
/// @return The frame's outputs, one per lane.
template <lane_packable K, auto M, typename P, typename... X>
[[nodiscard]] [[gnu::always_inline]] inline P step_packed_at(const typename K::Coefficients& c,
                                                             typename K::template StateT<P>& s, X... x) {
	if constexpr (moded_kernel<K>) {
		return K::template step<M, P>(c, EmptyBlock{}, s, x...);
	}
	else {
		return K::template step<P>(c, EmptyBlock{}, s, x...);
	}
}

/// @brief One `advance` of control kernel K at mode @p M: `K::advance<M>` for a moded kernel; for a kernel without
/// modes, its non-template `advance`, with @p M ignored (pass NoMode::NONE).
/// @details The coefficients are passed as a const reference, so the call resolves to the `advance` the control form
/// names even when K overloads it on non-const coefficients.
/// @param c K's coefficients.
/// @param s K's state.
/// @param n The block's length in samples; may be 0.
/// @return The signal's value after the block.
template <control_kernel K, auto M>
[[gnu::always_inline]] inline typename K::value_type advance_at(const typename K::Coefficients& c, typename K::State& s,
                                                                std::size_t n) {
	if constexpr (moded_kernel<K>) {
		return K::template advance<M>(c, s, n);
	}
	else {
		return K::advance(c, s, n);
	}
}

/// @brief One `process` of staged kernel K at mode @p M: `K::process<M>` for a moded kernel; for a kernel without
/// modes, its non-template `process`, with @p M ignored (pass NoMode::NONE).
/// @details The coefficients are passed as a const reference, so the call resolves to the `process` the staged form
/// names even when K overloads it on non-const coefficients.
/// @param c K's coefficients.
/// @param s K's state.
/// @param in At least `out.size()` samples; may be the same buffer as @p out.
/// @param out The block to fill.
template <staged_kernel K, auto M>
[[gnu::always_inline]] inline void process_at(const typename K::Coefficients& c, typename K::State& s,
                                              Signal<typename K::value_type> in, Buffer<typename K::value_type> out) {
	if constexpr (moded_kernel<K>) {
		K::template process<M>(c, s, in, out);
	}
	else {
		K::process(c, s, in, out);
	}
}

} // namespace deluge::dsp::kernel_ops
