add_library(libranet_people STATIC
    KeyDeriver.cpp
    Username.cpp
)
add_library(libranet::people ALIAS libranet_people)
target_include_directories(libranet_people PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(libranet_people
    PUBLIC
        libranet::bundle
        libranet::drop
        libranet::types
    PRIVATE
        libranet::unicode
)

if(BUILD_TESTING)
    add_executable(people_tests
        tests/TestKeyDeriver.cpp
        tests/TestUsername.cpp
    )
    target_link_libraries(people_tests PRIVATE
        libranet::bundle
        libranet::logger
        libranet::people
        libranet::types
        GTest::gtest_main
    )
    gtest_discover_tests(people_tests)
endif()

if(LIBRANET_FUZZERS)
    libranet_add_fuzzer(username_fuzzer fuzz/FuzzUsername.cpp libranet::people)
endif()
