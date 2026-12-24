add_library(libranet_app STATIC
    Store.cpp
)
add_library(libranet::app ALIAS libranet_app)
target_include_directories(libranet_app PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(libranet_app PUBLIC
    libranet::crypto
    libranet::io
    libranet::types
    Threads::Threads
)

if(BUILD_TESTING)
    add_executable(app_tests
        tests/TestStore.cpp
    )
    target_link_libraries(app_tests PRIVATE libranet::app GTest::gtest_main)
    gtest_discover_tests(app_tests)
endif()
