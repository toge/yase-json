cmake_minimum_required(VERSION 3.25)
project(yase-json VERSION 0.0.1 LANGUAGES CXX)

option(YASE_JSON_BUILD_TESTS "Enable tests" ${PROJECT_IS_TOP_LEVEL})
option(YASE_JSON_BUILD_EXAMPLES "Enable examples" ${PROJECT_IS_TOP_LEVEL})
option(YASE_JSON_BUILD_BENCH "Enable benchmarks" OFF)

set(YASE_JSON_WARNING_FLAGS "")
if (PROJECT_IS_TOP_LEVEL)
    if (MSVC)
        set(YASE_JSON_WARNING_FLAGS /W4)
    elseif (CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        set(YASE_JSON_WARNING_FLAGS -Wall -Wextra -pedantic)
    endif()
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
endif()

find_package(glaze REQUIRED CONFIG)

# --- Library Target ---
add_library(yase-json INTERFACE)
add_library(yase-json::yase-json ALIAS yase-json)

target_include_directories(yase-json INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
target_compile_features(yase-json INTERFACE cxx_std_23)
target_link_libraries(yase-json INTERFACE glaze::glaze)

# --- Installer ---
include(GNUInstallDirs)

install(TARGETS yase-json
    EXPORT yase-json-targets
)

install(DIRECTORY include/yase-json
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

install(EXPORT yase-json-targets
    FILE yase-json-targets.cmake
    NAMESPACE yase-json::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/yase-json
)

include(CMakePackageConfigHelpers)
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/yase-json-config-version.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY AnyNewerVersion
    ARCH_INDEPENDENT
)

configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/yase-json-config.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/yase-json-config.cmake"
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/yase-json
)

install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/yase-json-config.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/yase-json-config-version.cmake"
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/yase-json
)

# --- Tests & Examples ---
if(YASE_JSON_BUILD_TESTS)
    enable_testing()
    add_subdirectory(test)
endif()

if(YASE_JSON_BUILD_BENCH)
    add_executable(benchmark test/benchmark.cpp)
    target_link_libraries(benchmark PRIVATE yase-json::yase-json)
    target_compile_features(benchmark PRIVATE cxx_std_23)
    target_compile_options(benchmark PRIVATE ${YASE_JSON_WARNING_FLAGS})
endif()

if(YASE_JSON_BUILD_EXAMPLES)
    add_executable(example example.cpp)
    target_link_libraries(example PRIVATE yase-json::yase-json)
    target_compile_features(example PRIVATE cxx_std_23)
    target_compile_options(example PRIVATE ${YASE_JSON_WARNING_FLAGS})
endif()
