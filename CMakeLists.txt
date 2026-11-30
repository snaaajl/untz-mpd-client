cmake_minimum_required(VERSION 3.20)
project(Untz VERSION 0.1.0 LANGUAGES CXX)
include(GNUInstallDirs)
find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
pkg_check_modules(DEPS REQUIRED IMPORTED_TARGET gtk+-3.0 gtk-layer-shell-0 epoxy
    json-glib-1.0 libmpdclient libpulse-mainloop-glib)

add_executable(untz src/main.cpp src/backend.cpp src/shader.cpp src/config.cpp)
target_compile_features(untz PRIVATE cxx_std_17)
target_compile_options(untz PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(untz PRIVATE PkgConfig::DEPS Threads::Threads)
target_compile_definitions(untz PRIVATE
    UNTZ_SOURCE_SHADERS="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
    UNTZ_INSTALL_SHADERS="${CMAKE_INSTALL_FULL_DATADIR}/untz/shaders")

install(TARGETS untz RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(DIRECTORY shaders/ DESTINATION "${CMAKE_INSTALL_DATADIR}/untz/shaders")
install(FILES untz.ini README.md COPYING DESTINATION "${CMAKE_INSTALL_DOCDIR}")

include(CTest)
if(BUILD_TESTING)
    add_executable(untz-backend-test tests/backend.cpp src/backend.cpp)
    target_include_directories(untz-backend-test PRIVATE src)
    target_compile_features(untz-backend-test PRIVATE cxx_std_17)
    target_link_libraries(untz-backend-test PRIVATE PkgConfig::DEPS Threads::Threads)
    add_test(NAME audio-analysis COMMAND untz-backend-test --audio)
endif()
