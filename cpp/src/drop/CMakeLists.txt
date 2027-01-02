add_library(libranet_drop STATIC
    NonceSearch.cpp
    Target.cpp
)
add_library(libranet::drop ALIAS libranet_drop)
target_include_directories(libranet_drop PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(libranet_drop PUBLIC
    libranet::crypto
    libranet::storage
    libranet::types
)

if(BUILD_TESTING)
    add_executable(drop_tests
        tests/TestNonceSearch.cpp
        tests/TestTarget.cpp
    )
    target_link_libraries(drop_tests PRIVATE libranet::drop GTest::gtest_main)
    gtest_discover_tests(drop_tests)
endif()
