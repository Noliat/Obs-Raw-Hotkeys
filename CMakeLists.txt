cmake_minimum_required(VERSION 3.22)
project(obs-raw-hotkeys LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)

find_package(libobs REQUIRED)
find_package(Qt6 REQUIRED COMPONENTS Gui)
find_package(PkgConfig REQUIRED)
pkg_check_modules(DEPS REQUIRED IMPORTED_TARGET libinput libudev xkbcommon)

add_executable(obs-raw-hotkeysd daemon.cpp)
target_link_libraries(obs-raw-hotkeysd PRIVATE PkgConfig::DEPS)

add_library(obs-raw-hotkeys MODULE plugin.cpp)
set_target_properties(obs-raw-hotkeys PROPERTIES PREFIX "")
target_link_libraries(obs-raw-hotkeys PRIVATE OBS::libobs Qt6::Gui)
