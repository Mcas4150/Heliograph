cmake_minimum_required(VERSION 3.22)

# macOS: when scripts/build-libusb.sh has made a universal libusb (deps/libusb), build a universal app (arm64 + x86_64).
# Without it the app is built for this Mac's architecture only, against Homebrew's libusb.
if(APPLE AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/deps/libusb/lib/libusb-1.0.a)
  set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "")
endif()
project(Heliograph VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "")

# Windows: link the C runtime statically (one self-contained .exe; it must match the static libusb)
if(MSVC)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

# JUCE: a local checkout if -DJUCE_DIR=... points at one (or the default below exists), otherwise downloaded at the pinned version.
set(JUCE_DIR "$ENV{HOME}/Downloads/Software/JUCE" CACHE PATH "Path to a JUCE checkout (optional)")
if(EXISTS ${JUCE_DIR}/CMakeLists.txt)
  add_subdirectory(${JUCE_DIR} JUCE)
else()
  include(FetchContent)
  FetchContent_Declare(JUCE GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 8.0.12 GIT_SHALLOW TRUE)
  FetchContent_MakeAvailable(JUCE)
endif()

# ---- libusb (needed by the Helios SDK) --------------------------------------------------------------------------------------------
if(APPLE)
  # static, so the app is self-contained: the universal one from scripts/build-libusb.sh, else Homebrew's (brew install libusb)
  find_library(LIBUSB_LIB NAMES libusb-1.0.a HINTS ${CMAKE_CURRENT_SOURCE_DIR}/deps/libusb/lib
               PATHS /opt/homebrew/opt/libusb/lib /usr/local/opt/libusb/lib NO_DEFAULT_PATH)
elseif(WIN32)
  # Windows (not tried yet): point at a libusb-1.0 import / static lib, e.g. from vcpkg (`vcpkg install libusb`)
  # or the libusb release zip:  -DLIBUSB_LIB=C:/libusb/VS2022/MS64/static/libusb-1.0.lib
  find_library(LIBUSB_LIB NAMES libusb-1.0 usb-1.0)
endif()
if(NOT LIBUSB_LIB)
  message(FATAL_ERROR "libusb not found (macOS: brew install libusb; Windows: set -DLIBUSB_LIB=...)")
endif()

set(HELIOS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/helios)
set(HELIOS_SOURCES ${HELIOS_DIR}/HeliosDac.cpp ${HELIOS_DIR}/idn/idn.cpp ${HELIOS_DIR}/idn/idnServerList.cpp)
if(WIN32)
  list(APPEND HELIOS_SOURCES ${HELIOS_DIR}/idn/plt-windows.cpp)
else()
  list(APPEND HELIOS_SOURCES ${HELIOS_DIR}/idn/plt-posix.c)
endif()
set_source_files_properties(${HELIOS_SOURCES} PROPERTIES COMPILE_OPTIONS "-w")   # third-party code: no warnings

# ---- the app ----------------------------------------------------------------------------------------------------------------------
juce_add_gui_app(Heliograph
  PRODUCT_NAME "Heliograph"
  COMPANY_NAME "Cerberus"
  ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/design/icon/icon.png"   # rendered from icon.svg (rsvg-convert -w 1024 icon.svg -o icon.png)
  MICROPHONE_PERMISSION_ENABLED TRUE
  MICROPHONE_PERMISSION_TEXT "Heliograph reads the audio input you choose and draws it on the laser.")

target_sources(Heliograph PRIVATE
  Source/Main.cpp
  Helios/HeliosStreamer.cpp
  Helios/HeliosDriver.cpp
  ${HELIOS_SOURCES})

target_include_directories(Heliograph PRIVATE Helios ${HELIOS_DIR})

target_compile_definitions(Heliograph PRIVATE
  JUCE_WEB_BROWSER=0
  JUCE_USE_CURL=0
  JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:Heliograph,JUCE_PRODUCT_NAME>"
  JUCE_APPLICATION_VERSION_STRING="${CMAKE_PROJECT_VERSION}")

target_link_libraries(Heliograph
  PRIVATE
    juce::juce_audio_utils
    ${LIBUSB_LIB}
  PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags)

if(APPLE)
  target_link_libraries(Heliograph PRIVATE "-framework IOKit" "-framework CoreFoundation" "-framework Security")
elseif(WIN32)
  target_link_libraries(Heliograph PRIVATE ws2_32 iphlpapi setupapi cfgmgr32 advapi32 ole32 user32)
endif()
