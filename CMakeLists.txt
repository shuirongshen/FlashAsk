cmake_minimum_required(VERSION 3.22)
project(FlashAsk VERSION 1.2.10 LANGUAGES C CXX)

if(MSVC)
    # Prefer code size in the portable build, without conflicting /O flags.
    foreach(lang C CXX)
        string(REPLACE "/O2" "/O1" CMAKE_${lang}_FLAGS_RELEASE "${CMAKE_${lang}_FLAGS_RELEASE}")
    endforeach()
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/utf-8>)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(FLASHASK_BUILD_TESTS "Build automated unit tests" ON)

# --- SQLite3 amalgamation (compiled statically for zero external DLL dependencies) ---
add_library(sqlite3_static STATIC third_party/sqlite/sqlite3.c)
target_include_directories(sqlite3_static PUBLIC third_party/sqlite)
target_compile_definitions(sqlite3_static PRIVATE
    SQLITE_THREADSAFE=1
    SQLITE_DEFAULT_MEMSTATUS=0
    SQLITE_OMIT_DEPRECATED
    SQLITE_OMIT_LOAD_EXTENSION
    SQLITE_OMIT_TCL_VARIABLE
    SQLITE_USE_ALLOCA
)
if(MSVC)
    target_compile_options(sqlite3_static PRIVATE /W0)
else()
    target_compile_options(sqlite3_static PRIVATE -Os -w)
endif()

# --- Cross-platform core library (100% unit-testable on Windows & Linux) ---
add_library(flashask_core STATIC
    src/platform/utf8.cpp
    src/platform/crash_log.cpp
    src/platform/hotkey.cpp
    src/security/credential_store.cpp
    src/storage/database.cpp
    src/network/sse_parser.cpp
    src/network/deepseek_protocol.cpp
    src/render/math_formatter.cpp
    src/render/math_layout.cpp
    src/render/markdown_parser.cpp
    src/capture/screen_capture.cpp
)
target_include_directories(flashask_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)
target_link_libraries(flashask_core PUBLIC sqlite3_static)

if(MSVC)
    target_compile_options(flashask_core PRIVATE /W4 /utf-8 /EHsc)
    target_compile_definitions(flashask_core PUBLIC UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
else()
    target_compile_options(flashask_core PRIVATE -Wall -Wextra -Wpedantic)
    if(WIN32)
        target_compile_definitions(flashask_core PUBLIC UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
    endif()
endif()

# --- Windows Native GUI Executable ---
if(WIN32)
    set_property(SOURCE assets/app.rc PROPERTY OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/app.ico;${CMAKE_CURRENT_SOURCE_DIR}/assets/app.manifest")
    add_library(flashask_desktop STATIC
        src/platform/tray.cpp
        src/platform/autostart.cpp
        src/platform/window_focus.cpp
        src/network/winhttp_client.cpp
        src/render/d2d_renderer.cpp
        src/ui/settings_dialog.cpp
        src/ui/main_window.cpp
    )
    add_executable(FlashAsk WIN32 src/main.cpp assets/app.rc)
    target_link_libraries(FlashAsk PRIVATE flashask_desktop)
    target_link_libraries(flashask_desktop PUBLIC
        flashask_core
        d2d1
        dwrite
        dwmapi
        winhttp
        windowscodecs
        imm32
        shell32
        ole32
        oleaut32
        advapi32
        gdi32
        user32
        comctl32
        shcore
    )

    if(MSVC)
        target_compile_options(flashask_desktop PRIVATE /W4)
        target_compile_options(FlashAsk PRIVATE /W4)
        target_link_options(FlashAsk PRIVATE /MANIFEST:NO /SUBSYSTEM:WINDOWS)
    else()
        # MinGW-w64: statically link libgcc/libstdc++/winpthread for single-EXE portable release!
        target_compile_options(flashask_desktop PRIVATE -Os -Wall -Wextra -ffunction-sections -fdata-sections)
        target_compile_options(FlashAsk PRIVATE -Os -Wall -Wextra -ffunction-sections -fdata-sections)
        target_link_options(FlashAsk PRIVATE
            -municode
            -static-libgcc
            -static-libstdc++
            -static
            -Wl,--gc-sections
            -Wl,-s
        )
    endif()
endif()

# --- Automated Unit Tests ---
if(FLASHASK_BUILD_TESTS)
    enable_testing()
    add_executable(flashask_tests tests/unit_tests.cpp)
    target_link_libraries(flashask_tests PRIVATE flashask_core)
    if(WIN32)
        add_executable(flashask_ui_tests tests/windows_ui_tests.cpp assets/app.rc)
        target_link_libraries(flashask_ui_tests PRIVATE flashask_desktop)
        if(MSVC)
            target_link_options(flashask_ui_tests PRIVATE /MANIFEST:NO)
        else()
            target_link_options(flashask_ui_tests PRIVATE -static)
        endif()
        add_test(NAME flashask_windows_ui COMMAND flashask_ui_tests)
        set_tests_properties(flashask_windows_ui PROPERTIES TIMEOUT 30)
        target_link_libraries(flashask_tests PRIVATE advapi32 ole32 oleaut32 windowscodecs gdi32 user32 shell32)
        if(NOT MSVC)
            target_link_options(flashask_tests PRIVATE -static-libgcc -static-libstdc++ -static)
        endif()
    else()
        target_link_libraries(flashask_tests PRIVATE pthread dl)
    endif()
    add_test(NAME flashask_unit_tests COMMAND flashask_tests)
endif()
