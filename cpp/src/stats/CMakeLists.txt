add_library(libranet_stats STATIC
    ContentUses.cpp
    NodeAddresses.cpp
    Recorder.cpp
    Sought.cpp
)
add_library(libranet::stats ALIAS libranet_stats)
target_include_directories(libranet_stats PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(libranet_stats PUBLIC
    libranet::db
    libranet::eviction
    libranet::logger
    libranet::msg
    libranet::protocol
    libranet::storage
    libranet::types
)

if(BUILD_TESTING)
    add_executable(stats_tests
        tests/TestContentUses.cpp
        tests/TestNodeAddresses.cpp
        tests/TestRecorder.cpp
        tests/TestSought.cpp
    )
    target_link_libraries(stats_tests PRIVATE libranet::stats GTest::gtest_main)
    gtest_discover_tests(stats_tests)
endif()
