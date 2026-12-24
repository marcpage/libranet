add_library(libranet_bundle STATIC
    Bundle.cpp
    EntryPath.cpp
)
add_library(libranet::bundle ALIAS libranet_bundle)
target_include_directories(libranet_bundle PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(libranet_bundle PRIVATE libranet::types)

if(BUILD_TESTING)
    add_executable(bundle_tests
        tests/TestBundle.cpp
        tests/TestEntryPath.cpp
    )
    target_link_libraries(bundle_tests PRIVATE libranet::bundle GTest::gtest_main)
    gtest_discover_tests(bundle_tests)
endif()

if(LIBRANET_FUZZERS)
    libranet_add_fuzzer(bundle_fuzzer fuzz/FuzzBundle.cpp libranet::bundle)
    libranet_add_fuzzer(entry_path_fuzzer fuzz/FuzzEntryPath.cpp libranet::bundle)
endif()
