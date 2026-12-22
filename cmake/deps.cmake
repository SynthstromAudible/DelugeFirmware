# Every third-party dependency the firmware, the host sim and the tests fetch, pinned in one place.
#
# Declaring is all this does: each tree calls FetchContent_MakeAvailable for what it uses. FetchContent keeps the
# first declaration of a name, so nothing downstream can re-pin one.
include_guard(GLOBAL)
include(FetchContent)

FetchContent_Declare(etl
        GIT_REPOSITORY https://github.com/ETLCPP/etl
        GIT_TAG 20.40.0
)
# deluge_argon_headers_are_system(): call after FetchContent_MakeAvailable(argon). argon is a third-party header
# library, so its headers are system headers and the libraries' warnings stay on our own code.
function(deluge_argon_headers_are_system)
  get_target_property(includes argon INTERFACE_INCLUDE_DIRECTORIES)
  set_target_properties(argon PROPERTIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES "${includes}")
endfunction()

# stellar-aria's argon, its cxx-module branch: deluge/opaque with the named module `argon` (argon_module, which every
# user imports) and SIMDe's statement-expression intrinsics called as functions.
set(ARGON_BUILD_MODULE ON CACHE BOOL "Build the argon C++ module (argon_module)")
FetchContent_Declare(argon
        GIT_REPOSITORY https://github.com/stellar-aria/argon
        GIT_TAG bab6ca9b4166d0b99b98bd22a59990e5400aaefd
)
# NEON intrinsics on non-ARM hosts: argon's <arm/neon.h> and src/platform/host/compat's <arm_neon.h> resolve into it.
# stellar-aria's fork, its deluge branch: upstream master (bf2fb00) with vabs_f32/vabs_f64/vabsh_f16 clearing the sign
# bit as FPAbs does and vcvtq_u32_f32/vcvtq_u64_f64 converting their high range on SSE2 (both offered upstream); back
# to simd-everywhere once they land.
FetchContent_Declare(simde
        GIT_REPOSITORY https://github.com/stellar-aria/simde
        GIT_TAG f8768bd93b7c2790937c83c05762ace78cbe4c7d
)
# CppSpec 2.1.0 (toroidal-code/cppspec#16): expect(x).to(matcher<M>(args...)) runs a project's matcher in one expression.
FetchContent_Declare(CppSpec
        URL https://github.com/toroidal-code/cppspec/archive/5450ebbc184469a4829c4ca65ffece5105e97d9c.tar.gz
)
