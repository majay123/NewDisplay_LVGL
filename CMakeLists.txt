cmake_minimum_required(VERSION 3.20)
project(massage_chair_hmi_stage_a LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(HMI_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" ON)
option(HMI_ENABLE_SDL_PC_PORT "Build the optional SDL PC window simulator" OFF)

function(hmi_apply_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
        if(HMI_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE /WX)
        endif()
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
        if(HMI_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endif()
endfunction()

add_library(hmi_core
    runtime/core/src/ui_model.cpp
    runtime/core/src/condition.cpp
    runtime/core/src/binding_engine.cpp
    runtime/core/src/command_arbiter.cpp
)
target_include_directories(hmi_core PUBLIC runtime/core/include)
hmi_apply_warnings(hmi_core)

add_library(hmi_ui_ir
    runtime/ui_ir/src/ui_ir_loader.cpp
    runtime/ui_ir/src/ui_navigator.cpp
)
target_include_directories(hmi_ui_ir PUBLIC runtime/ui_ir/include)
target_link_libraries(hmi_ui_ir PUBLIC hmi_core)
hmi_apply_warnings(hmi_ui_ir)

add_library(hmi_bundle
    runtime/bundle/src/bundle_integrity.cpp
    runtime/bundle/src/bundle_resource_store.cpp
    runtime/bundle/src/uipkg_reader.cpp
)
target_include_directories(hmi_bundle PUBLIC runtime/bundle/include)
hmi_apply_warnings(hmi_bundle)

add_library(hmi_ui_runtime
    runtime/ui_runtime/src/ui_page_runtime.cpp
)
target_include_directories(hmi_ui_runtime PUBLIC runtime/ui_runtime/include)
target_link_libraries(hmi_ui_runtime PUBLIC hmi_bundle hmi_ui_ir)
hmi_apply_warnings(hmi_ui_runtime)

add_library(hmi_pc_render
    runtime/ports/pc/src/memory_ui_render_adapter.cpp
    runtime/ports/pc/src/software_raster_ui_render_adapter.cpp
    runtime/ports/pc/src/pointer_input_adapter.cpp
)
target_include_directories(hmi_pc_render PUBLIC runtime/ports/pc/include)
target_link_libraries(hmi_pc_render PUBLIC hmi_ui_runtime)
hmi_apply_warnings(hmi_pc_render)

add_library(hmi_mock
    runtime/mock/src/mock_semantic_registry.cpp
    runtime/mock/src/mock_runtime_policy.cpp
    runtime/mock/src/mock_profile.cpp
    runtime/mock/src/mock_mainboard.cpp
)
target_include_directories(hmi_mock PUBLIC runtime/mock/include)
target_link_libraries(hmi_mock PUBLIC hmi_core)
hmi_apply_warnings(hmi_mock)

add_executable(hmi_pc_sim apps/pc_sim/main.cpp)
target_link_libraries(hmi_pc_sim PRIVATE hmi_mock hmi_pc_render)
hmi_apply_warnings(hmi_pc_sim)

if(HMI_ENABLE_SDL_PC_PORT)
    set(HMI_PC_SDL_TARGET "")
    set(HMI_PC_SDL_MAJOR "")

    find_package(SDL3 CONFIG QUIET)
    if(TARGET SDL3::SDL3)
        set(HMI_PC_SDL_TARGET SDL3::SDL3)
        set(HMI_PC_SDL_MAJOR 3)
    else()
        find_package(SDL2 CONFIG QUIET)
        if(TARGET SDL2::SDL2)
            set(HMI_PC_SDL_TARGET SDL2::SDL2)
        elseif(TARGET SDL2::SDL2-static)
            set(HMI_PC_SDL_TARGET SDL2::SDL2-static)
        endif()
        if(HMI_PC_SDL_TARGET)
            set(HMI_PC_SDL_MAJOR 2)
        endif()
    endif()

    if(NOT HMI_PC_SDL_TARGET)
        message(FATAL_ERROR
            "HMI_ENABLE_SDL_PC_PORT=ON requires an SDL3 or SDL2 CMake package. "
            "The default Stage A build remains dependency-free.")
    endif()

    add_executable(hmi_pc_window_sdl apps/pc_window_sdl/main.cpp)
    target_link_libraries(hmi_pc_window_sdl PRIVATE hmi_mock hmi_pc_render
                                                   ${HMI_PC_SDL_TARGET})
    if(HMI_PC_SDL_MAJOR EQUAL 2 AND TARGET SDL2::SDL2main)
        target_link_libraries(hmi_pc_window_sdl PRIVATE SDL2::SDL2main)
    endif()
    target_compile_definitions(hmi_pc_window_sdl PRIVATE
        HMI_PC_SDL_MAJOR=${HMI_PC_SDL_MAJOR})
    hmi_apply_warnings(hmi_pc_window_sdl)
endif()

add_executable(hmi_core_tests tests/core_tests.cpp)
target_link_libraries(hmi_core_tests PRIVATE hmi_mock)
hmi_apply_warnings(hmi_core_tests)

add_executable(hmi_bundle_tests tests/bundle_runtime_tests.cpp)
target_link_libraries(hmi_bundle_tests PRIVATE hmi_bundle hmi_ui_ir)
hmi_apply_warnings(hmi_bundle_tests)

add_executable(hmi_ui_runtime_tests tests/ui_runtime_tests.cpp)
target_link_libraries(hmi_ui_runtime_tests PRIVATE hmi_mock hmi_pc_render)
hmi_apply_warnings(hmi_ui_runtime_tests)

add_executable(hmi_pc_raster_render_tests tests/pc_raster_render_tests.cpp)
target_link_libraries(hmi_pc_raster_render_tests PRIVATE hmi_pc_render)
hmi_apply_warnings(hmi_pc_raster_render_tests)

add_executable(hmi_pc_pointer_input_tests tests/pc_pointer_input_tests.cpp)
target_link_libraries(hmi_pc_pointer_input_tests PRIVATE hmi_pc_render)
hmi_apply_warnings(hmi_pc_pointer_input_tests)

enable_testing()
add_test(NAME hmi_core_tests COMMAND hmi_core_tests)
add_test(NAME hmi_ui_runtime_tests COMMAND hmi_ui_runtime_tests)
add_test(NAME hmi_pc_raster_render_tests COMMAND hmi_pc_raster_render_tests)
add_test(NAME hmi_pc_pointer_input_tests COMMAND hmi_pc_pointer_input_tests)

find_package(Python3 3.9 COMPONENTS Interpreter REQUIRED)
add_test(
    NAME uipkg_tool_tests
    COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_SOURCE_DIR}/tests/uipkg_tool_test.py
)
set_tests_properties(uipkg_tool_tests PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

add_test(
    NAME stage_a_png_tests
    COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_SOURCE_DIR}/tests/verify_stage_a_png_test.py
)
set_tests_properties(stage_a_png_tests PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

add_test(
    NAME hmi_studio_tests
    COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_SOURCE_DIR}/tests/hmi_studio_test.py
)
set_tests_properties(hmi_studio_tests PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

add_test(
    NAME bundle_fixture_build
    COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_SOURCE_DIR}/tools/uipkg_tool.py build
            ${CMAKE_SOURCE_DIR}/examples/customer_ui
            ${CMAKE_BINARY_DIR}/bundle_fixture
)
set_tests_properties(bundle_fixture_build PROPERTIES
    FIXTURES_SETUP stage_a_bundle_fixture
)

add_test(
    NAME bundle_runtime_tests
    COMMAND hmi_bundle_tests
            ${CMAKE_BINARY_DIR}/bundle_fixture/HMI_UI_BUNDLE.uipkg
)
set_tests_properties(bundle_runtime_tests PROPERTIES
    FIXTURES_REQUIRED stage_a_bundle_fixture
)

if(HMI_ENABLE_SDL_PC_PORT)
    add_test(
        NAME hmi_pc_window_sdl_smoke
        COMMAND hmi_pc_window_sdl
                ${CMAKE_BINARY_DIR}/bundle_fixture/HMI_UI_BUNDLE.uipkg
                --smoke-test
    )
    set_tests_properties(hmi_pc_window_sdl_smoke PROPERTIES
        FIXTURES_REQUIRED stage_a_bundle_fixture
        ENVIRONMENT "SDL_VIDEODRIVER=dummy"
    )
endif()
