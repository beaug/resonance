cmake_minimum_required(VERSION 3.20)
project(Resonance VERSION 0.1.2 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(MSVC)
  add_compile_options(/W4 /permissive- /Zc:__cplusplus /utf-8)
  add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
else()
  add_compile_options(-Wall -Wextra -Wpedantic)
endif()

find_package(Qt6 REQUIRED COMPONENTS Widgets Network)

# Prefer CMake config (vcpkg / Windows / modern distros), fall back to pkg-config.
find_package(SndFile CONFIG QUIET)
if(TARGET SndFile::sndfile)
  set(RESONANCE_SNDFILE_TARGET SndFile::sndfile)
else()
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(SNDFILE REQUIRED IMPORTED_TARGET sndfile)
  set(RESONANCE_SNDFILE_TARGET PkgConfig::SNDFILE)
endif()

set(BOARD_SOURCES
  storage.cpp
  engine.cpp
  amp.cpp
  chain.cpp
  presets.cpp
  tuner.cpp
  board.cpp
  routing.cpp
  obssend.cpp
  devices.cpp
  probe.cpp
  nam.cpp
  library.cpp
)

if(WIN32)
  list(APPEND BOARD_SOURCES
    audio_win.cpp
    audio_wasapi.cpp
    audio_asio.cpp
    midi_win.cpp
  )
endif()

add_library(board STATIC ${BOARD_SOURCES})
target_link_libraries(board PUBLIC Qt6::Widgets Qt6::Network ${RESONANCE_SNDFILE_TARGET})

if(WIN32)
  set(ASIO_SDK_DIR "" CACHE PATH "Path to optional Steinberg ASIO SDK root (uses built-in ABI definitions if unset)")
  if(ASIO_SDK_DIR)
    target_compile_definitions(board PRIVATE RESONANCE_USE_ASIO_SDK)
    target_include_directories(board PRIVATE "${ASIO_SDK_DIR}/common" "${ASIO_SDK_DIR}/host/pc")
  endif()
  target_link_libraries(board PUBLIC ole32 avrt winmm uuid ksuser advapi32)
endif()

add_executable(resonance main.cpp)
target_link_libraries(resonance PRIVATE board)

if(WIN32)
  set_target_properties(resonance PROPERTIES WIN32_EXECUTABLE ON)
  # Standalone diagnostic uses WinMM without the pedalboard or its drivers.
  add_executable(Scarlett-Check EXCLUDE_FROM_ALL check_scarlett_win.cpp)
  target_link_libraries(Scarlett-Check PRIVATE winmm ole32 uuid)
  if(MINGW)
    target_link_options(Scarlett-Check PRIVATE -static)
  endif()
else()
  # Fedora installs the PipeWire JACK client in a private directory.
  find_library(JACK NAMES jack libjack.so.0 PATHS /usr/lib64/pipewire-0.3/jack REQUIRED)
  target_link_libraries(resonance PRIVATE ${JACK})
  configure_file(check-scarlett.py check-scarlett.py COPYONLY)
endif()

include(CTest)
if(BUILD_TESTING AND NOT WIN32)
  add_executable(check_board tests.cpp)
  target_link_libraries(check_board PRIVATE board)
  add_test(NAME pedalboard COMMAND check_board -platform offscreen)
  find_program(PYTHON3 python3)
  if(PYTHON3)
    add_test(NAME scarlett_reconnect COMMAND ${PYTHON3} -B ${CMAKE_CURRENT_SOURCE_DIR}/test_scarlett.py)
  endif()
endif()

# Ship only the application and desktop integration. Projects, user captures
# and diagnostics never enter the package.
qt_add_resources(resonance icon PREFIX "/" BASE packaging FILES packaging/resonance-pedalboard.svg)

if(WIN32)
  install(TARGETS resonance RUNTIME DESTINATION bin)
  install(FILES LICENSE DESTINATION .)
else()
  install(TARGETS resonance RUNTIME DESTINATION lib/resonance-pedalboard)
  option(RESONANCE_DEBIAN_COPYRIGHT "Install the Debian copyright file" ON)
  if(RESONANCE_DEBIAN_COPYRIGHT)
    install(FILES LICENSE DESTINATION share/doc/resonance-pedalboard RENAME copyright)
  else()
    install(FILES LICENSE DESTINATION share/licenses/resonance-pedalboard)
  endif()
  install(FILES check-scarlett.py DESTINATION lib/resonance-pedalboard)
  install(PROGRAMS packaging/resonance-pedalboard DESTINATION bin)
  install(FILES packaging/resonance-pedalboard.desktop DESTINATION share/applications)
  install(FILES packaging/resonance-pedalboard.svg DESTINATION share/icons/hicolor/scalable/apps)
  set(CPACK_GENERATOR DEB)
  set(CPACK_PACKAGE_NAME resonance-pedalboard)
  set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
  set(CPACK_PACKAGE_VENDOR "Resonance")
  set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Low-latency virtual guitar pedalboard and amp modeller")
  set(CPACK_DEBIAN_PACKAGE_DESCRIPTION "Play through a configurable board of guitar effects, built-in amps and NAM captures. Includes a tuner, MIDI footswitch support and an OBS audio send.")
  set(CPACK_PACKAGING_INSTALL_PREFIX /usr)
  set(CPACK_STRIP_FILES ON)
  set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
  set(CPACK_DEBIAN_PACKAGE_SECTION sound)
  set(CPACK_DEBIAN_PACKAGE_MAINTAINER "Resonance Project")
  set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
  set(CPACK_DEBIAN_PACKAGE_DEPENDS "pipewire-jack, pipewire-bin, pipewire-pulse, qt6-qpa-plugins, qt6-wayland, libqt6svg6, ca-certificates, python3, alsa-utils")
  set(CPACK_PACKAGE_HOMEPAGE_URL "https://github.com/beaug/resonance")
  set(CPACK_RPM_FILE_NAME RPM-DEFAULT)
  set(CPACK_RPM_PACKAGE_LICENSE MIT)
  set(CPACK_RPM_PACKAGE_RELEASE_DIST ON)
  set(CPACK_RPM_PACKAGE_REQUIRES "pipewire-jack-audio-connection-kit, pipewire-utils, qt6-qtsvg, qt6-qtwayland, python3, alsa-utils, ca-certificates")
  set(CPACK_RPM_PACKAGE_RECOMMENDS "pipewire-pulseaudio")
  set(CPACK_RPM_USER_FILELIST "%license /usr/share/licenses/resonance-pedalboard/LICENSE")
  set(CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION
      /usr/share/licenses
      /usr/share/applications /usr/share/icons /usr/share/icons/hicolor
      /usr/share/icons/hicolor/scalable /usr/share/icons/hicolor/scalable/apps)
  include(CPack)
endif()
