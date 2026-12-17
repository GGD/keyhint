cmake_minimum_required(VERSION 3.21)
project(keyhint LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Network Qml Quick QuickControls2 DBus Test)
find_package(LayerShellQt REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(ATSPI REQUIRED IMPORTED_TARGET atspi-2 gobject-2.0 glib-2.0)
pkg_check_modules(WAYLAND_CLIENT REQUIRED IMPORTED_TARGET wayland-client)

# The pointer is driven through wlr-virtual-pointer; its client code is
# generated from the protocol's description at build time.
find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)
set(virtual_pointer_xml ${CMAKE_SOURCE_DIR}/protocols/wlr-virtual-pointer-unstable-v1.xml)
set(virtual_pointer_h ${CMAKE_BINARY_DIR}/wlr-virtual-pointer-unstable-v1-client-protocol.h)
set(virtual_pointer_c ${CMAKE_BINARY_DIR}/wlr-virtual-pointer-unstable-v1-protocol.c)
add_custom_command(OUTPUT ${virtual_pointer_h}
  COMMAND ${WAYLAND_SCANNER} client-header ${virtual_pointer_xml} ${virtual_pointer_h}
  DEPENDS ${virtual_pointer_xml})
add_custom_command(OUTPUT ${virtual_pointer_c}
  COMMAND ${WAYLAND_SCANNER} private-code ${virtual_pointer_xml} ${virtual_pointer_c}
  DEPENDS ${virtual_pointer_xml})

# Everything but main.cpp, shared by the app and the tests, so each source
# compiles once and a new file in src/ needs no line here.
file(GLOB keyhint_sources CONFIGURE_DEPENDS src/*.cpp src/*.h)
list(REMOVE_ITEM keyhint_sources ${CMAKE_SOURCE_DIR}/src/main.cpp)
add_library(keyhint_core STATIC ${keyhint_sources} ${virtual_pointer_h} ${virtual_pointer_c})
target_include_directories(keyhint_core PUBLIC src ${CMAKE_BINARY_DIR})
target_link_libraries(keyhint_core PUBLIC
  Qt6::Core Qt6::Gui Qt6::Network Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::DBus
  LayerShellQt::Interface PkgConfig::ATSPI PkgConfig::WAYLAND_CLIENT)
target_compile_options(keyhint_core PUBLIC -Wall -Wextra)

add_executable(keyhint src/main.cpp src/resources.qrc)
target_link_libraries(keyhint PRIVATE keyhint_core)

# The tests load the real Main.qml, so they carry the resources too.
enable_testing()
add_executable(keyhint_tests tests/keyhint_tests.cpp src/resources.qrc)
target_link_libraries(keyhint_tests PRIVATE keyhint_core Qt6::Test)
add_test(NAME keyhint_tests COMMAND keyhint_tests)
set_tests_properties(keyhint_tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

# `cmake --install build --prefix ~/.local` puts the app in the launcher
# before it is packaged; a package installs the same files under /usr.
include(GNUInstallDirs)
install(TARGETS keyhint RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES share/keyhint.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES share/keyhint.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/keyhint)
