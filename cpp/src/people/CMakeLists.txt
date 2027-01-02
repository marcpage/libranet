add_library(libranet_people STATIC
    PersonKey.cpp
    Username.cpp
)
add_library(libranet::people ALIAS libranet_people)
target_include_directories(libranet_people PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(libranet_people
    PUBLIC
        libranet::bundle
        libranet::crypto
        libranet::drop
        libranet::storage
        libranet::types
    PRIVATE
        libranet::types
        libranet::unicode
)

if(BUILD_TESTING)
    add_executable(people_tests
        tests/TestPersonKey.cpp
        tests/TestUsername.cpp
    )
    target_link_libraries(people_tests PRIVATE
        libranet::people
        libranet::types
        GTest::gtest_main
    )
    gtest_discover_tests(people_tests)
endif()

if(LIBRANET_FUZZERS)
    libranet_add_fuzzer(person_key_fuzzer fuzz/FuzzPersonKey.cpp libranet::people)
    libranet_add_fuzzer(username_fuzzer fuzz/FuzzUsername.cpp libranet::people)
endif()
