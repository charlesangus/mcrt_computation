# Copyright 2023-2025 DreamWorks Animation LLC
# SPDX-License-Identifier: Apache-2.0

set(target mcrt_computation_engine_mcrt_tests)

add_executable(${target})

target_sources(${target}
    PRIVATE
        main.cc
        TestErrorLogForwarder.cc
        TestWatcher.cc
)

target_link_libraries(${target}
    PRIVATE
        SceneRdl2::pdevunit
        ${PROJECT_NAME}::computation_engine_mcrt
)

# Set standard compile/link options
McrtComputation_cxx_compile_definitions(${target})
McrtComputation_cxx_compile_features(${target})
McrtComputation_cxx_compile_options(${target})
McrtComputation_link_options(${target})

add_test(NAME ${target} COMMAND ${target})
set_tests_properties(${target} PROPERTIES
    LABELS "unit"
    TIMEOUT 300
    WORKING_DIRECTORY $<TARGET_FILE_DIR:${target}>
)
