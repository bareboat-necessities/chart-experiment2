cmake_minimum_required(VERSION 3.25)
project(chart-experiment2 VERSION 0.1.0 LANGUAGES CXX)

include(GNUInstallDirs)
find_package(PkgConfig REQUIRED)
find_package(OpenSSL 3 REQUIRED COMPONENTS Crypto)
find_package(Vulkan REQUIRED)
find_program(GLSLANG_VALIDATOR glslangValidator REQUIRED)
pkg_check_modules(CHART_DEPS REQUIRED IMPORTED_TARGET
    gdal>=3.6 geos>=3.10 sdl2 libcurl libarchive librsvg-2.0 cairo-pdf lua5.4 libxml-2.0)

set(SHADER_DIR "${CMAKE_CURRENT_BINARY_DIR}/shaders")
foreach(SHADER chart.vert chart.frag symbol.vert symbol.frag)
    add_custom_command(
        OUTPUT "${SHADER_DIR}/${SHADER}.spv"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${SHADER_DIR}"
        COMMAND "${GLSLANG_VALIDATOR}" -V --target-env vulkan1.0
            -o "${SHADER_DIR}/${SHADER}.spv" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${SHADER}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${SHADER}"
        VERBATIM)
    list(APPEND SHADER_BINARIES "${SHADER_DIR}/${SHADER}.spv")
endforeach()
add_custom_target(chart-shaders DEPENDS ${SHADER_BINARIES})

add_executable(chart-experiment2
    src/main.cpp src/cache.cpp src/download.cpp src/enc.cpp src/chart1_scene.cpp src/feature_info.cpp src/safety_edges.cpp
    src/portrayal.cpp src/point_portrayal.cpp src/chart1_instructions.cpp src/chart1_patterns.cpp
    src/palette.cpp src/portrayal_dates.cpp src/pdf_export.cpp src/pdf_symbols.cpp
    src/pdf_chart_furniture.cpp src/chart_furniture_data.cpp src/pdf_graticule.cpp src/pdf_isogonic.cpp
    src/pdf_tide_tables.cpp src/chart_reference_services.cpp src/pdf_caution_notes.cpp src/vulkan_viewer.cpp)
add_dependencies(chart-experiment2 chart-shaders)
target_compile_features(chart-experiment2 PRIVATE cxx_std_20)
set_target_properties(chart-experiment2 PROPERTIES CXX_EXTENSIONS OFF)
target_compile_options(chart-experiment2 PRIVATE -Wall -Wextra -Wpedantic)
file(RELATIVE_PATH INSTALLED_SHADERS "${CMAKE_INSTALL_FULL_BINDIR}"
    "${CMAKE_INSTALL_FULL_DATADIR}/chart-experiment2/shaders")
set(SCENE_INPUTS src/scene.hpp src/enc.cpp src/feature_names.hpp src/chart_projection.hpp src/chart1_scene.cpp
    src/safety_edges.cpp src/safety_edges.hpp src/point_portrayal.cpp
    src/chart1_instructions.cpp src/chart1_instructions.hpp src/chart1_patterns.cpp src/chart1_patterns.hpp
    src/portrayal.cpp src/portrayal.hpp src/portrayal_bundle.hpp
    src/palette.cpp src/palette.hpp src/feature_info.cpp src/portrayal_settings.hpp
    src/portrayal_dates.cpp src/portrayal_dates.hpp)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${SCENE_INPUTS})
foreach(INPUT IN LISTS SCENE_INPUTS)
    file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/${INPUT}" INPUT_HASH)
    string(APPEND SCENE_INPUT_HASHES "${INPUT_HASH}")
endforeach()
string(SHA256 SCENE_VERSION "${SCENE_INPUT_HASHES}")
set_source_files_properties(src/main.cpp PROPERTIES COMPILE_DEFINITIONS
    "CHART_INSTALLED_SHADERS=\"${INSTALLED_SHADERS}\";CHART_SCENE_VERSION=\"${SCENE_VERSION}\"")
target_link_libraries(chart-experiment2 PRIVATE PkgConfig::CHART_DEPS OpenSSL::Crypto Vulkan::Vulkan)

option(BUILD_TESTING "Build the catalogue geometry regression test" OFF)
if(BUILD_TESTING)
    add_executable(chart-geometry-test
        tests/geometry_portrayal.cpp src/point_portrayal.cpp src/chart1_instructions.cpp
        src/portrayal.cpp src/portrayal_dates.cpp src/palette.cpp src/download.cpp)
    target_include_directories(chart-geometry-test PRIVATE src)
    target_compile_features(chart-geometry-test PRIVATE cxx_std_20)
    set_target_properties(chart-geometry-test PROPERTIES CXX_EXTENSIONS OFF)
    target_compile_options(chart-geometry-test PRIVATE -Wall -Wextra -Wpedantic)
    target_link_libraries(chart-geometry-test PRIVATE PkgConfig::CHART_DEPS OpenSSL::Crypto)
endif()

install(TARGETS chart-experiment2 RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(FILES ${SHADER_BINARIES} DESTINATION "${CMAKE_INSTALL_DATADIR}/chart-experiment2/shaders")
