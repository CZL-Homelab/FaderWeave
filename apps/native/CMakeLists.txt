# SPDX-License-Identifier: AGPL-3.0-only
# Portable mixer, session, recorder and renderer bridge. Keep operating system headers and libraries out of this directory.
cmake_minimum_required(VERSION 3.24)
include(../version.cmake)
project(FaderWeaveNative VERSION ${FW_NUMERIC_VERSION} LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# Keep test executables at the build root when a desktop host includes this directory.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
if(NOT MSVC)
  add_compile_options(-Wall -Wextra -Wpedantic)
endif()
add_library(fw_mix STATIC audio/mixer.cpp audio/effects.cpp audio/programme.cpp audio/audition.cpp
  audio/ambience.cpp audio/short_ir.cpp audio/true_peak.cpp)
target_include_directories(fw_mix PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
find_package(Threads REQUIRED)
add_library(fw_session STATIC audio/session.cpp audio/recorder.cpp audio/fingerprint.cpp)
target_link_libraries(fw_session PUBLIC fw_mix Threads::Threads)
add_library(fw_studio STATIC studio_bridge.cpp holds.cpp json.cpp)
target_link_libraries(fw_studio PUBLIC fw_session)
target_sources(fw_studio PRIVATE audition_bridge.cpp)
enable_testing()
add_executable(fw_mixer_tests ../../tests/desktop/mixer_tests.cpp)
target_link_libraries(fw_mixer_tests PRIVATE fw_mix)
add_test(NAME mixer COMMAND fw_mixer_tests)
add_executable(fw_programme_tests ../../tests/desktop/programme_tests.cpp)
target_link_libraries(fw_programme_tests PRIVATE fw_mix)
add_test(NAME programme COMMAND fw_programme_tests)
add_executable(fw_audition_tests ../../tests/desktop/audition_tests.cpp)
target_link_libraries(fw_audition_tests PRIVATE fw_studio)
add_test(NAME audition COMMAND fw_audition_tests)
set_tests_properties(audition PROPERTIES TIMEOUT 30)
add_executable(fw_listener_tests ../../tests/desktop/listener_tests.cpp)
target_link_libraries(fw_listener_tests PRIVATE fw_mix Threads::Threads)
add_test(NAME listener COMMAND fw_listener_tests)
set_tests_properties(listener PROPERTIES TIMEOUT 30)
# Header-only provenance model: test-only entry, linked into no library
# or host. Kept next to listener so every platform's native build
# compiles and runs it (the standalone g++ check alone is not enough).
add_executable(fw_listener_provenance_tests ../../tests/desktop/listener_provenance_tests.cpp)
target_include_directories(fw_listener_provenance_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME listener-provenance COMMAND fw_listener_provenance_tests)
set_tests_properties(listener-provenance PROPERTIES TIMEOUT 30)
# Header-only listener policy parity comparison: test-only entry, linked
# into no library or host, like listener-provenance above.
add_executable(fw_listener_policy_parity_tests ../../tests/desktop/listener_policy_parity_tests.cpp)
target_include_directories(fw_listener_policy_parity_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME listener-policy-parity COMMAND fw_listener_policy_parity_tests)
set_tests_properties(listener-policy-parity PROPERTIES TIMEOUT 30)
# Header-only latency alignment planner: test-only entry, linked into no
# library or host, like listener-provenance above.
add_executable(fw_latency_alignment_tests ../../tests/desktop/latency_alignment_tests.cpp)
target_include_directories(fw_latency_alignment_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME latency-alignment COMMAND fw_latency_alignment_tests)
set_tests_properties(latency-alignment PROPERTIES TIMEOUT 30)
# Header-only latency compensator executor: test-only entry, linked into
# no library or host, like the two entries above.
add_executable(fw_latency_compensator_tests ../../tests/desktop/latency_compensator_tests.cpp)
target_include_directories(fw_latency_compensator_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME latency-compensator COMMAND fw_latency_compensator_tests)
set_tests_properties(latency-compensator PROPERTIES TIMEOUT 30)
# Header-only latency compensator bank: test-only entry, linked into
# no library or host, like the entries above.
add_executable(fw_latency_bank_tests ../../tests/desktop/latency_bank_tests.cpp)
target_include_directories(fw_latency_bank_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME latency-bank COMMAND fw_latency_bank_tests)
set_tests_properties(latency-bank PROPERTIES TIMEOUT 30)
# Header-only listener delay session: test-only entry, linked into no
# library or host, like latency-bank above.
add_executable(fw_listener_delay_session_tests ../../tests/desktop/listener_delay_session_tests.cpp)
target_include_directories(fw_listener_delay_session_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME listener-delay-session COMMAND fw_listener_delay_session_tests)
set_tests_properties(listener-delay-session PROPERTIES TIMEOUT 30)
# Header-only observed listener delay adapter: test-only entry, linked into
# no library or host, like listener-delay-session above.
add_executable(fw_observed_listener_delay_session_tests ../../tests/desktop/observed_listener_delay_session_tests.cpp)
target_include_directories(fw_observed_listener_delay_session_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME observed-listener-delay-session COMMAND fw_observed_listener_delay_session_tests)
set_tests_properties(observed-listener-delay-session PROPERTIES TIMEOUT 30)
# Header-only echo reference admission policy: test-only entry, linked into
# no library or host, like listener-delay-session above.
add_executable(fw_echo_reference_admission_tests ../../tests/desktop/echo_reference_admission_tests.cpp)
target_include_directories(fw_echo_reference_admission_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME echo-reference-admission COMMAND fw_echo_reference_admission_tests)
set_tests_properties(echo-reference-admission PROPERTIES TIMEOUT 30)
# Header-only echo-reference capture timing check: test-only entry, linked
# into no library or host, like echo-reference-admission above.
add_executable(fw_echo_reference_capture_timing_tests ../../tests/desktop/echo_reference_capture_timing_tests.cpp)
target_include_directories(fw_echo_reference_capture_timing_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME echo-reference-capture-timing COMMAND fw_echo_reference_capture_timing_tests)
set_tests_properties(echo-reference-capture-timing PROPERTIES TIMEOUT 30)
# Header-only take authorization gate: test-only entry, linked into no
# library or host, like echo-reference-admission above.
add_executable(fw_take_authorization_tests ../../tests/desktop/take_authorization_tests.cpp)
target_include_directories(fw_take_authorization_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME take-authorization COMMAND fw_take_authorization_tests)
set_tests_properties(take-authorization PROPERTIES TIMEOUT 30)
# Header-only sparse execution core: test-only entry, linked into no
# library or host, like latency-alignment above.
add_executable(fw_sparse_execution_tests ../../tests/desktop/sparse_execution_tests.cpp)
target_include_directories(fw_sparse_execution_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME sparse-execution COMMAND fw_sparse_execution_tests)
set_tests_properties(sparse-execution PROPERTIES TIMEOUT 30)
# Header-only sparse admission model: test-only entry, linked into no
# library or host, like sparse-execution above.
add_executable(fw_sparse_admission_tests ../../tests/desktop/sparse_admission_tests.cpp)
target_include_directories(fw_sparse_admission_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME sparse-admission COMMAND fw_sparse_admission_tests)
set_tests_properties(sparse-admission PROPERTIES TIMEOUT 30)
# Header-only sparse session gate wrapper: test-only entry, linked into
# no library or host, like sparse-admission above.
add_executable(fw_sparse_session_gate_tests ../../tests/desktop/sparse_session_gate_tests.cpp)
target_include_directories(fw_sparse_session_gate_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME sparse-session-gate COMMAND fw_sparse_session_gate_tests)
set_tests_properties(sparse-session-gate PROPERTIES TIMEOUT 30)
# Header-only sparse block publisher caller boundary: test-only entry,
# linked into no library or host, like sparse-session-gate above.
add_executable(fw_sparse_block_publisher_tests ../../tests/desktop/sparse_block_publisher_tests.cpp)
target_include_directories(fw_sparse_block_publisher_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME sparse-block-publisher COMMAND fw_sparse_block_publisher_tests)
set_tests_properties(sparse-block-publisher PROPERTIES TIMEOUT 30)
# Native Matrix -> SparseState shadow adapter: test-only entry. The rejection
# fixture calls fx::Draft/Plan from fw_mix; it is never linked into fw_mix,
# a host library or an application.
add_executable(fw_sparse_matrix_shadow_tests ../../tests/desktop/sparse_matrix_shadow_tests.cpp)
target_include_directories(fw_sparse_matrix_shadow_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(fw_sparse_matrix_shadow_tests PRIVATE fw_mix)
add_test(NAME sparse-matrix-shadow COMMAND fw_sparse_matrix_shadow_tests)
set_tests_properties(sparse-matrix-shadow PROPERTIES TIMEOUT 30)
# Single-owner shadow session over the shadow adapter and block publisher:
# test-only entry, linked into no library or host.
add_executable(fw_sparse_matrix_shadow_session_tests ../../tests/desktop/sparse_matrix_shadow_session_tests.cpp)
target_include_directories(fw_sparse_matrix_shadow_session_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(fw_sparse_matrix_shadow_session_tests PRIVATE fw_mix)
add_test(NAME sparse-matrix-shadow-session COMMAND fw_sparse_matrix_shadow_session_tests)
set_tests_properties(sparse-matrix-shadow-session PROPERTIES TIMEOUT 30)
# Native Mixer vs shadow session steady-state parity: links the real fw_mix
# library; device-free and host-free.
add_executable(fw_sparse_matrix_native_parity_tests ../../tests/desktop/sparse_matrix_native_parity_tests.cpp)
target_include_directories(fw_sparse_matrix_native_parity_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(fw_sparse_matrix_native_parity_tests PRIVATE fw_mix)
add_test(NAME sparse-matrix-native-parity COMMAND fw_sparse_matrix_native_parity_tests)
set_tests_properties(sparse-matrix-native-parity PROPERTIES TIMEOUT 30)
# Header-only reviewed Patch identity binding for the shadow roster: test-only
# entry, linked into no library or host. Device-free synthetic data only.
add_executable(fw_sparse_patch_identity_tests ../../tests/desktop/sparse_patch_identity_tests.cpp)
target_include_directories(fw_sparse_patch_identity_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(fw_sparse_patch_identity_tests PRIVATE fw_mix)
add_test(NAME sparse-patch-identity COMMAND fw_sparse_patch_identity_tests)
set_tests_properties(sparse-patch-identity PROPERTIES TIMEOUT 30)
# Optional cost measurement for the sparse execution core. Excluded
# from default builds and from CTest; build the named target on the
# machine to be measured and run the binary directly (see its header).
add_executable(fw_sparse_execution_bench EXCLUDE_FROM_ALL ../../tests/desktop/sparse_execution_bench.cpp)
target_include_directories(fw_sparse_execution_bench PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(fw_sparse_execution_bench PRIVATE FW_BENCH_BUILD_TYPE="${CMAKE_BUILD_TYPE}")

# Existing synthetic ducking pressure target. Its guest shadow-boundary
# checks use in-memory synthetic matrices only, so no duplicate CTest entry
# or executable is registered.
add_executable(fw_ducking_tests ../../tests/desktop/ducking_tests.cpp)
target_link_libraries(fw_ducking_tests PRIVATE fw_mix Threads::Threads)
add_test(NAME ducking COMMAND fw_ducking_tests)
set_tests_properties(ducking PROPERTIES TIMEOUT 30)
add_executable(fw_dynamic_eq_tests ../../tests/desktop/dynamic_eq_tests.cpp)
target_link_libraries(fw_dynamic_eq_tests PRIVATE fw_mix Threads::Threads)
add_test(NAME dynamic_eq COMMAND fw_dynamic_eq_tests)
set_tests_properties(dynamic_eq PROPERTIES TIMEOUT 30)
add_executable(fw_ambience_tests ../../tests/desktop/ambience_tests.cpp)
target_link_libraries(fw_ambience_tests PRIVATE fw_mix Threads::Threads)
add_test(NAME ambience COMMAND fw_ambience_tests)
set_tests_properties(ambience PROPERTIES TIMEOUT 30)
add_executable(fw_echo_tests ../../tests/desktop/echo_tests.cpp)
target_link_libraries(fw_echo_tests PRIVATE fw_mix)
add_test(NAME echo COMMAND fw_echo_tests)
set_tests_properties(echo PROPERTIES TIMEOUT 30)
add_executable(fw_short_ir_tests ../../tests/desktop/short_ir_tests.cpp)
target_link_libraries(fw_short_ir_tests PRIVATE fw_mix)
add_test(NAME short_ir COMMAND fw_short_ir_tests)
set_tests_properties(short_ir PROPERTIES TIMEOUT 30)
add_executable(fw_true_peak_tests ../../tests/desktop/true_peak_tests.cpp)
target_link_libraries(fw_true_peak_tests PRIVATE fw_mix)
add_test(NAME true_peak COMMAND fw_true_peak_tests)
set_tests_properties(true_peak PROPERTIES TIMEOUT 30)
# Native denoise fixed-window probe: device-free synthetic test-only entry,
# linked into no library or host.
add_executable(fw_native_denoise_window_tests ../../tests/desktop/native_denoise_window_tests.cpp)
target_include_directories(fw_native_denoise_window_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(fw_native_denoise_window_tests PRIVATE fw_mix)
add_test(NAME native-denoise-window COMMAND fw_native_denoise_window_tests)
set_tests_properties(native-denoise-window PROPERTIES TIMEOUT 30)
# Native denoise bypass, fresh-reset and one-sided stereo boundary probe:
# device-free synthetic test-only entry.
add_executable(fw_native_denoise_boundary_tests ../../tests/desktop/native_denoise_boundary_tests.cpp)
target_include_directories(fw_native_denoise_boundary_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(fw_native_denoise_boundary_tests PRIVATE fw_mix)
add_test(NAME native-denoise-boundary COMMAND fw_native_denoise_boundary_tests)
set_tests_properties(native-denoise-boundary PROPERTIES TIMEOUT 30)
# R&D isolation: the multitrack core is not part of fw_mix or any host
# library. Its test target compiles the core directly, so nothing in
# production links it until a separate, reviewed integration lands.
add_executable(fw_multitrack_tests ../../tests/desktop/multitrack_tests.cpp audio/multitrack.cpp)
target_include_directories(fw_multitrack_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME multitrack COMMAND fw_multitrack_tests)
set_tests_properties(multitrack PROPERTIES TIMEOUT 30)
# Disposable synthetic WAV sinks: test-target only, never linked into
# fw_mix, Recorder or any host. Writes only caller-created temp dirs.
add_executable(fw_multitrack_wav_tests ../../tests/desktop/multitrack_wav_tests.cpp
    ../../tests/desktop/disposable_wav_sink.cpp audio/multitrack.cpp)
target_include_directories(fw_multitrack_wav_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/desktop")
add_test(NAME multitrack-wav COMMAND fw_multitrack_wav_tests)
set_tests_properties(multitrack-wav PROPERTIES TIMEOUT 30)
# R&D isolation: the take coordinator, staging ring and writer adapter
# stay header-only test targets, never linked into fw_mix or any host.
# The staging and writer tests use std::thread/std::barrier, so link
# Threads::Threads for every platform.
add_executable(fw_multitrack_take_tests ../../tests/desktop/multitrack_take_tests.cpp
    audio/multitrack.cpp)
target_include_directories(fw_multitrack_take_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME multitrack-take COMMAND fw_multitrack_take_tests)
set_tests_properties(multitrack-take PROPERTIES TIMEOUT 30)
add_executable(fw_multitrack_staging_tests ../../tests/desktop/multitrack_staging_tests.cpp)
target_include_directories(fw_multitrack_staging_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(fw_multitrack_staging_tests PRIVATE Threads::Threads)
add_test(NAME multitrack-staging COMMAND fw_multitrack_staging_tests)
set_tests_properties(multitrack-staging PROPERTIES TIMEOUT 30)
add_executable(fw_multitrack_writer_tests ../../tests/desktop/multitrack_writer_tests.cpp
    audio/multitrack.cpp)
target_include_directories(fw_multitrack_writer_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(fw_multitrack_writer_tests PRIVATE Threads::Threads)
add_test(NAME multitrack-writer COMMAND fw_multitrack_writer_tests)
set_tests_properties(multitrack-writer PROPERTIES TIMEOUT 30)
# Synthetic Mixer-to-multitrack acceptance: real fw_mix Mixer plus the
# header-only staging/writer/coordinator path. Test-only, no host linkage.
add_executable(fw_multitrack_native_mixer_tests ../../tests/desktop/multitrack_native_mixer_tests.cpp
    audio/multitrack.cpp)
target_include_directories(fw_multitrack_native_mixer_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(fw_multitrack_native_mixer_tests PRIVATE fw_mix Threads::Threads)
add_test(NAME multitrack-native-mixer COMMAND fw_multitrack_native_mixer_tests)
set_tests_properties(multitrack-native-mixer PROPERTIES TIMEOUT 30)
# Bounded same-clock stem assembler: header-only over the real
# MultiTrackStaging and MultiTrackTakeCoordinator, so link the
# coordinator implementation (multitrack.cpp) and Threads::Threads
# like the other coordinator-backed test targets. Test-only, no host
# linkage; the native-mixer target above already covers the real
# Mixer path and is not duplicated here.
add_executable(fw_multitrack_assembler_tests ../../tests/desktop/multitrack_assembler_tests.cpp
    audio/multitrack.cpp)
target_include_directories(fw_multitrack_assembler_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(fw_multitrack_assembler_tests PRIVATE Threads::Threads)
add_test(NAME multitrack-assembler COMMAND fw_multitrack_assembler_tests)
set_tests_properties(multitrack-assembler PROPERTIES TIMEOUT 30)
# Test-only strict little-endian capture seam packer: header-only probe,
# linked into no library or host. Keep its minimal dependency footprint.
add_executable(fw_multitrack_capture_seam_tests ../../tests/desktop/multitrack_capture_seam_tests.cpp)
target_include_directories(fw_multitrack_capture_seam_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME multitrack-capture-seam COMMAND fw_multitrack_capture_seam_tests)
set_tests_properties(multitrack-capture-seam PROPERTIES TIMEOUT 30)
# Test-only whole-batch capture producer seam over the real assembler,
# staging and coordinator: compile multitrack.cpp and Threads like the
# other coordinator-backed targets; never linked into fw_mix or any host.
add_executable(fw_multitrack_capture_producer_tests ../../tests/desktop/multitrack_capture_producer_tests.cpp
    audio/multitrack.cpp)
target_include_directories(fw_multitrack_capture_producer_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(fw_multitrack_capture_producer_tests PRIVATE Threads::Threads)
add_test(NAME multitrack-capture-producer COMMAND fw_multitrack_capture_producer_tests)
set_tests_properties(multitrack-capture-producer PROPERTIES TIMEOUT 30)
# Test-only one-callback coherent block owner over the real Mixer and
# same-clock assembler: compile multitrack.cpp and link fw_mix/Threads
# like the coordinator-backed targets. The R&D owner header stays out of
# fw_mix, every host library and production entry points.
add_executable(fw_same_clock_block_owner_tests ../../tests/desktop/same_clock_block_owner_tests.cpp
    audio/multitrack.cpp)
target_include_directories(fw_same_clock_block_owner_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(fw_same_clock_block_owner_tests PRIVATE fw_mix Threads::Threads)
add_test(NAME same-clock-block-owner COMMAND fw_same_clock_block_owner_tests)
set_tests_properties(same-clock-block-owner PROPERTIES TIMEOUT 30)
add_executable(fw_programme_bench EXCLUDE_FROM_ALL ../../tests/desktop/programme_bench.cpp)
target_link_libraries(fw_programme_bench PRIVATE fw_mix)
add_executable(fw_effects_tests ../../tests/desktop/effects_tests.cpp)
target_link_libraries(fw_effects_tests PRIVATE fw_mix)
add_test(NAME effects COMMAND fw_effects_tests)
add_executable(fw_session_tests ../../tests/desktop/session_tests.cpp)
target_link_libraries(fw_session_tests PRIVATE fw_session)
add_test(NAME session COMMAND fw_session_tests)
add_executable(fw_return_tests ../../tests/desktop/return_tests.cpp)
target_link_libraries(fw_return_tests PRIVATE fw_session)
add_test(NAME return_boundary COMMAND fw_return_tests)
set_tests_properties(return_boundary PROPERTIES TIMEOUT 10)
add_executable(fw_backend_tests ../../tests/desktop/backend_tests.cpp)
target_link_libraries(fw_backend_tests PRIVATE fw_studio)
add_test(NAME backend COMMAND fw_backend_tests)
add_executable(fw_swap_tests ../../tests/desktop/swap_tests.cpp)
target_link_libraries(fw_swap_tests PRIVATE fw_studio)
add_test(NAME device_swap COMMAND fw_swap_tests)
add_executable(fw_recorder_tests ../../tests/desktop/recorder_tests.cpp)
target_link_libraries(fw_recorder_tests PRIVATE fw_session)
add_test(NAME recorder COMMAND fw_recorder_tests)
add_executable(fw_json_tests ../../tests/desktop/json_tests.cpp)
target_link_libraries(fw_json_tests PRIVATE fw_studio)
add_test(NAME json COMMAND fw_json_tests)
add_executable(fw_bridge_tests ../../tests/desktop/bridge_tests.cpp)
target_link_libraries(fw_bridge_tests PRIVATE fw_studio)
add_test(NAME bridge COMMAND fw_bridge_tests)
add_executable(fw_bridge_effects_tests ../../tests/desktop/bridge_effects_tests.cpp)
target_link_libraries(fw_bridge_effects_tests PRIVATE fw_studio)
add_test(NAME bridge_effects COMMAND fw_bridge_effects_tests)
set_tests_properties(session backend device_swap recorder json bridge bridge_effects PROPERTIES TIMEOUT 30)
add_executable(fw_effects_bench EXCLUDE_FROM_ALL ../../tests/desktop/effects_bench.cpp)
target_link_libraries(fw_effects_bench PRIVATE fw_mix)
add_executable(fw_mixer_bench EXCLUDE_FROM_ALL ../../tests/desktop/mixer_bench.cpp)
target_link_libraries(fw_mixer_bench PRIVATE fw_mix)
