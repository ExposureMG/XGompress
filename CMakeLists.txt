cmake_minimum_required(VERSION 3.21)
project(Xgompress VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if(PROJECT_IS_TOP_LEVEL AND NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

function(xgompress_enable_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /WX)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
endfunction()

set(XGOMPRESS_SOURCES
    src/BlockWriter.cpp
    src/BtMatchFinder.cpp
    src/Config.cpp
    src/Decoder.cpp
    src/E8Filter.cpp
    src/Encoder.cpp
    src/HcMatchFinder.cpp
    src/Huffman.cpp
    src/OptimalParser.cpp
)

add_library(xgompress STATIC ${XGOMPRESS_SOURCES})
add_library(xgompress::xgompress ALIAS xgompress)

include(GNUInstallDirs)

target_include_directories(xgompress
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_compile_features(xgompress PUBLIC cxx_std_23)
xgompress_enable_warnings(xgompress)

option(XGOMPRESS_BUILD_TESTS "Build the xgompress tests" ${PROJECT_IS_TOP_LEVEL})
if(XGOMPRESS_BUILD_TESTS)
    include(CTest)
    if(BUILD_TESTING)
        add_subdirectory(tests)
    endif()
endif()

install(TARGETS xgompress
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
)
install(DIRECTORY include/xgompress DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

include(CMakePackageConfigHelpers)
configure_package_config_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/XgompressConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/XgompressConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/Xgompress
    PATH_VARS CMAKE_INSTALL_LIBDIR CMAKE_INSTALL_INCLUDEDIR
)
write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/XgompressConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)
install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/XgompressConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/XgompressConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/Xgompress
)
