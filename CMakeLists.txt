cmake_minimum_required(VERSION 3.20)
project(vlemu C)

if(NOT WIN32 OR NOT CMAKE_C_COMPILER_ID MATCHES "GNU|Clang|MSVC")
    message(FATAL_ERROR "vlemu needs Windows and a GCC, Clang, or MSVC compiler.")
endif()

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
if(NOT MSVC)
    add_compile_options(-Wall -Wextra -Wno-unused-parameter)
    add_link_options(-static)
else()
    add_compile_options(/W3 $<$<COMPILE_LANGUAGE:C>:/experimental:c11atomics>)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
endif()

add_library(vlcore STATIC
    src/vl_assets.c
    src/vl_dspv70.c
    src/vl_dspv_core.c
    src/vl_fdc.c
    src/vl_h83002.c
    src/vl_m68000.c
    src/vl_machine_vl1.c
    src/vl_machine_vl70.c
    src/vl_meg.c
    src/vl_smf.c
    src/vl_t6963c.c
    src/vl_tmp68301.c
    src/vl_vl1_panel_hw.c
    src/vl_vl70_hw.c)
target_include_directories(vlcore PUBLIC include)

add_executable(vlemu
    src/main.c
    src/vl_engine.c
    src/vl_gfx.c
    src/vl_gui_vl1.c
    src/vl_gui_vl70.c)
target_link_libraries(vlemu PRIVATE vlcore gdi32 user32 winmm comdlg32)

install(TARGETS vlemu RUNTIME DESTINATION .)
install(FILES VL1.bat VL70-m.bat LICENSE DESTINATION .)
install(FILES README.md README.zh-CN.md DESTINATION . OPTIONAL)

include(CTest)
if(BUILD_TESTING)
    # The tests rely on assert(), which Release builds disable.
    set(VLEMU_TEST_ROM_DIR "${CMAKE_SOURCE_DIR}/roms" CACHE PATH "ROM directory used by the tests")

    foreach(name cpu h8 dsp_meg meg peripherals io_util)
        add_executable(test_${name} tests/test_${name}.c)
        target_link_libraries(test_${name} PRIVATE vlcore)
        target_compile_options(test_${name} PRIVATE -UNDEBUG)
        add_test(NAME ${name} COMMAND test_${name})
        list(APPEND test_names ${name})
    endforeach()

    add_executable(test_machines tests/test_machines.c)
    target_link_libraries(test_machines PRIVATE vlcore)
    target_compile_options(test_machines PRIVATE -UNDEBUG)
    foreach(name vl1-boot vl1-demo vl70-boot)
        add_test(NAME ${name} COMMAND test_machines ${name})
        list(APPEND test_names ${name})
    endforeach()

    set_tests_properties(${test_names} PROPERTIES
        ENVIRONMENT "VLEMU_ROM_PATH=${VLEMU_TEST_ROM_DIR}"
        SKIP_RETURN_CODE 77)
endif()
