# Every third-party dependency the firmware, the host sim and the tests fetch, pinned in one place.
#
# Declaring is all this does: each tree calls FetchContent_MakeAvailable for what it uses. FetchContent keeps the
# first declaration of a name, so nothing downstream can re-pin one. src/storage/sample/convert/build.rs fetches
# argon and SIMDe itself and must name the same revisions.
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

# TEMPORARY (refactor/dsp-audit-step2): Argon's deluge/opaque from the worktree's own checkout, until it is pushed;
# Task 8 restores the stellar-aria URL at the pushed commit.
FetchContent_Declare(argon
        GIT_REPOSITORY ${CMAKE_CURRENT_LIST_DIR}/../src/storage/sample/convert/third_party/argon
        GIT_TAG f30fbdd
)
# NEON intrinsics on non-ARM hosts: argon's <arm/neon.h> and src/platform/host/compat's <arm_neon.h> resolve into it.
# stellar-aria's fork, its deluge branch: upstream master (bf2fb00) with vabs_f32/vabs_f64/vabsh_f16 clearing the sign
# bit as FPAbs does and vcvtq_u32_f32/vcvtq_u64_f64 converting their high range on SSE2 (both offered upstream); back
# to simd-everywhere once they land.
FetchContent_Declare(simde
        GIT_REPOSITORY https://github.com/stellar-aria/simde
        GIT_TAG f8768bd93b7c2790937c83c05762ace78cbe4c7d
)
FetchContent_Declare(CppSpec
        URL https://github.com/toroidal-code/cppspec/archive/refs/tags/v1.1.0.tar.gz
)
