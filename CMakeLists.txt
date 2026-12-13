# Hleb Launcher, built into <build>/out ("Hleb Launcher.exe"; it goes next to Content\).
cmake_minimum_required(VERSION 3.21)
project(HlebLauncher LANGUAGES C CXX)

if(NOT WIN32)
    message(FATAL_ERROR "The launcher is a Windows program.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Static C++ runtime: the exe needs no msvcp140 / vcruntime140 DLLs next to it.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(ART ${CMAKE_CURRENT_SOURCE_DIR}/src/launcher/art)
# The loaf on a flat espresso tile (make_hleb_icon.py), the default settings.ini, the loaf at the sizes it is
# drawn (make_hleb_art.py) and the typeface (Onest, OFL: make_hleb_font.py).
set(HLEB_RC "1 ICON \"${ART}/hleb.ico\"
5 RCDATA \"${CMAKE_CURRENT_SOURCE_DIR}/src/launcher/settings_default.ini\"
31 RCDATA \"${ART}/hleb_loaf_mark.png\"
32 RCDATA \"${ART}/hleb_loaf_dark.png\"
33 RCDATA \"${ART}/hleb_regular.ttf\"
34 RCDATA \"${ART}/hleb_bold.ttf\"
35 RCDATA \"${ART}/hleb_loaf_big.png\"
36 RCDATA \"${CMAKE_CURRENT_SOURCE_DIR}/third_party/meshemu-conv/meshemu-conv.exe\"
")
# Music while the game loads: your own assets/SplashAudio.mp3, if there is one (silent without).
set(SPLASH_MUSIC ${CMAKE_CURRENT_SOURCE_DIR}/assets/SplashAudio.mp3)
if(EXISTS ${SPLASH_MUSIC})
    string(APPEND HLEB_RC "2 RCDATA \"${SPLASH_MUSIC}\"\n")
endif()
set(HLEB_GENERATED ${CMAKE_CURRENT_BINARY_DIR}/generated)
file(CONFIGURE OUTPUT ${HLEB_GENERATED}/hleb.rc CONTENT "${HLEB_RC}")
# Packed into the launcher again when it changes (the .rc itself stays the same).
set_source_files_properties(${HLEB_GENERATED}/hleb.rc PROPERTIES OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/meshemu-conv/meshemu-conv.exe")

# miniz (MIT, third_party/miniz): unpacks the emulators' release zips, writes the report zip.
add_library(hleb_miniz STATIC third_party/miniz/miniz.c)
target_compile_definitions(hleb_miniz PRIVATE _CRT_SECURE_NO_WARNINGS)
if(MSVC)
    target_compile_options(hleb_miniz PRIVATE /W0)
endif()

add_executable(hleb_launcher WIN32 src/launcher/launcher.cpp ${HLEB_GENERATED}/hleb.rc src/common/version.rc src/common/app.manifest)
target_compile_definitions(hleb_launcher PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(hleb_launcher PRIVATE windowscodecs ole32 user32 gdi32 comdlg32 msimg32 winmm advapi32 xinput shell32 winhttp pdh hleb_miniz)
if(MSVC)
    target_compile_options(hleb_launcher PRIVATE /utf-8 /W4 $<$<CONFIG:Release>:/O2>)
endif()
set_target_properties(hleb_launcher PROPERTIES
    OUTPUT_NAME "Hleb Launcher"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_CURRENT_BINARY_DIR}/out
)
set_property(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} PROPERTY VS_STARTUP_PROJECT hleb_launcher)
