cmake_minimum_required(VERSION 3.20)

project(EIGHTY_TESTS CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(GTest CONFIG REQUIRED)

set(TEST_SOURCES
    src/DbStoreTests.cpp
    src/AsyncQueueTests.cpp
    src/ChatHistoryTests.cpp
    src/AIChatTests.cpp
)

add_executable(EIGHTY_TESTS ${TEST_SOURCES})

target_link_libraries(EIGHTY_TESTS
    PRIVATE EIGHTY_CORE
    PRIVATE GTest::gtest
    PRIVATE GTest::gtest_main)

set_target_properties(EIGHTY_TESTS PROPERTIES
    OUTPUT_NAME "eighty-tests")

include(GoogleTest)
gtest_discover_tests(EIGHTY_TESTS)
