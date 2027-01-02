find_package(miniz REQUIRED)
find_package(yaml-cpp REQUIRED)

add_library(libranet_node STATIC
    Node.cpp
    SeedReader.cpp
    SettingsFile.cpp
    SettingsReader.cpp
    StopSignals.cpp
)
add_library(libranet::node ALIAS libranet_node)
target_include_directories(libranet_node PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(libranet_node
    PUBLIC
        libranet::api
        libranet::app
        libranet::backup
        libranet::config
        libranet::eviction
        libranet::http
        libranet::identity
        libranet::io
        libranet::logger
        libranet::net
        libranet::peer
        libranet::protocol
        libranet::stats
        libranet::storage
        libranet::types
        libranet::web
    PRIVATE
        libranet::bundle
        yaml-cpp::yaml-cpp
)

if(BUILD_TESTING)
    add_executable(node_tests
        tests/TestNode.cpp
        tests/TestSeedReader.cpp
        tests/TestSettingsFile.cpp
        tests/TestSettingsReader.cpp
        tests/TestStopSignals.cpp
    )
    target_link_libraries(node_tests PRIVATE
        libranet::node
        miniz::miniz
        GTest::gtest_main
    )
    gtest_discover_tests(node_tests)
endif()

if(LIBRANET_FUZZERS)
    libranet_add_fuzzer(seed_reader_fuzzer fuzz/FuzzSeedReader.cpp libranet::node)
    libranet_add_fuzzer(settings_file_fuzzer fuzz/FuzzSettingsFile.cpp libranet::node)
endif()
