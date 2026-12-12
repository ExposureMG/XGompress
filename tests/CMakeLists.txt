find_package(GTest CONFIG QUIET)
if(NOT GTest_FOUND)
    find_package(GTest QUIET)
endif()
if(NOT GTest_FOUND)
    include(FetchContent)
    FetchContent_Declare(
        googletest
        GIT_REPOSITORY https://github.com/google/googletest.git
        GIT_TAG v1.15.2
        GIT_SHALLOW TRUE
    )
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(googletest)
endif()
include(GoogleTest)

add_executable(xgompress_tests
    ConfigAndLifecycleTests.cpp
    CoreAndDecoderTests.cpp
    EncoderTests.cpp
    HardeningTests.cpp
)
target_include_directories(xgompress_tests PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(xgompress_tests PRIVATE
    XGOMPRESS_DEFAULT_JTAG_DIR="${CMAKE_SOURCE_DIR}/../../xenon-bltool/jtag"
)
target_link_libraries(xgompress_tests PRIVATE xgompress::xgompress GTest::gtest_main)
xgompress_enable_warnings(xgompress_tests)

gtest_discover_tests(xgompress_tests)
