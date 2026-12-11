cmake_minimum_required(VERSION 3.24)
cmake_policy(SET CMP0091 NEW)
project(VTakt VERSION 1.4.7 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(JUCE_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(JUCE_BUILD_EXTRAS OFF CACHE BOOL "" FORCE)

add_subdirectory(vendor/JUCE)
add_subdirectory(vendor/linear)
add_subdirectory(vendor/stretch)
add_library(vtakt_sqlite STATIC vendor/sqlite-amalgamation-3510200/sqlite3.c)
target_include_directories(vtakt_sqlite PUBLIC vendor/sqlite-amalgamation-3510200)
target_compile_definitions(vtakt_sqlite PRIVATE
    SQLITE_ENABLE_FTS5 SQLITE_THREADSAFE=1 SQLITE_OMIT_LOAD_EXTENSION)

juce_add_plugin(VTakt
    COMPANY_NAME "Loop Meridian"
    BUNDLE_ID "local.vtakt.effect"
    PRODUCT_NAME "Loop Meridian Bridge"
    PLUGIN_MANUFACTURER_CODE Vtak
    PLUGIN_CODE Vtk1
    FORMATS VST3
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS TRUE
    VST3_CATEGORIES Fx Tools
    COPY_PLUGIN_AFTER_BUILD FALSE)

target_sources(VTakt PRIVATE
    src/Analysis.cpp src/Library.cpp src/Processor.cpp src/Editor.cpp src/Freesound.cpp src/OpenCatalog.cpp src/Bridge.cpp src/Clipboard.cpp)
target_compile_definitions(VTakt PRIVATE JUCE_WEB_BROWSER=0)
target_compile_definitions(VTakt PUBLIC JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0 JUCE_USE_FLAC=1)
if(MSVC)
    target_compile_options(VTakt PRIVATE /utf-8 /bigobj)
endif()
juce_add_binary_data(LoopMeridianMark NAMESPACE LoopMeridianMark HEADER_NAME LoopMeridianMark.h SOURCES assets/LoopMeridianIcon.png)
target_link_libraries(VTakt PRIVATE vtakt_sqlite signalsmith-stretch LoopMeridianMark
    juce::juce_audio_processors juce::juce_audio_formats juce::juce_cryptography
    juce::juce_dsp juce::juce_recommended_config_flags)

if(WIN32 AND NOT JUCE_WEBVIEW2_PACKAGE_LOCATION)
    include(FetchContent)
    set(webview_sdk_dir "${CMAKE_BINARY_DIR}/sdk")
    FetchContent_Declare(vtakt_webview_sdk
        URL "https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/1.0.3485.44/microsoft.web.webview2.1.0.3485.44.nupkg"
        URL_HASH SHA256=bc09150b179246ac90189649b13be8e6b11b3ac200e817e18df106e1f3cf489e
        SOURCE_DIR "${webview_sdk_dir}/Microsoft.Web.WebView2.1.0.3485.44"
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_MakeAvailable(vtakt_webview_sdk)
    set(JUCE_WEBVIEW2_PACKAGE_LOCATION "${webview_sdk_dir}")
endif()
juce_add_gui_app(VTaktDesktop PRODUCT_NAME "Loop Meridian" COMPANY_NAME "Loop Meridian" BUNDLE_ID "local.vtakt.desktop"
    ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/assets/LoopMeridianIcon.png" NEEDS_WEBVIEW2 ${WIN32})
target_compile_definitions(VTaktDesktop PRIVATE LOOP_MERIDIAN_VERSION="${PROJECT_VERSION}")
target_sources(VTaktDesktop PRIVATE src/Desktop.cpp)
target_link_libraries(VTaktDesktop PRIVATE VTakt juce::juce_audio_processors juce::juce_audio_devices
    juce::juce_recommended_config_flags)
if(WIN32)
    foreach(target IN ITEMS VTakt VTaktDesktop)
        get_target_property(juce_code_dir ${target} JUCE_GENERATED_SOURCES_DIRECTORY)
        get_target_property(juce_info_file ${target} JUCE_INFO_FILE)
        add_custom_command(OUTPUT "${juce_code_dir}/${target}_resources.rc" APPEND DEPENDS "${juce_info_file}")
    endforeach()
    juce_add_binary_data(LoopMeridianInterface SOURCES assets/LoopMeridian.html assets/English.json)
    target_sources(VTaktDesktop PRIVATE src/DesktopWebEditor.cpp)
    target_compile_definitions(VTaktDesktop PRIVATE JUCE_WEB_BROWSER=1 JUCE_USE_WIN_WEBVIEW2_WITH_STATIC_LINKING=1)
    target_link_libraries(VTaktDesktop PRIVATE LoopMeridianInterface advapi32)
else()
    target_compile_definitions(VTaktDesktop PRIVATE JUCE_WEB_BROWSER=0)
endif()
if(MSVC)
    target_compile_options(VTaktDesktop PRIVATE /utf-8 /bigobj)
endif()

option(VTAKT_TESTS "Build the offline regression runner" ON)
set(VTAKT_BANK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/Bank" CACHE PATH "Directory containing the starter bank")
if(VTAKT_TESTS)
    enable_testing()
    add_executable(vtakt_checks tests/Checks.cpp)
    target_compile_definitions(vtakt_checks PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0
        JUCE_USE_FLAC=1 JucePlugin_Name="V Takt")
    if(MSVC)
        target_compile_options(vtakt_checks PRIVATE /utf-8 /bigobj)
    endif()
    target_link_libraries(vtakt_checks PRIVATE VTakt
        juce::juce_audio_processors juce::juce_audio_formats)
    add_test(NAME vtakt_checks COMMAND vtakt_checks "${VTAKT_BANK_DIR}")
    add_test(NAME vtakt_sample_import COMMAND vtakt_checks --sample-import)
    add_custom_target(vtakt_offline
        COMMAND "$<TARGET_FILE:vtakt_checks>" --prime "${VTAKT_BANK_DIR}"
        DEPENDS VTakt_VST3 VTaktDesktop vtakt_checks
        VERBATIM)
endif()
