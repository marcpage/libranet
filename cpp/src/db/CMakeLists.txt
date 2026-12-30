find_package(SQLite3 REQUIRED)

add_library(libranet_db STATIC
    Batch.cpp
    Database.cpp
    Statement.cpp
)
add_library(libranet::db ALIAS libranet_db)
target_include_directories(libranet_db PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(libranet_db PRIVATE libranet::logger SQLite::SQLite3)

if(BUILD_TESTING)
    add_executable(db_tests
        tests/TestBatch.cpp
        tests/TestDatabase.cpp
        tests/TestStatement.cpp
    )
    target_link_libraries(db_tests PRIVATE libranet::db GTest::gtest_main)
    gtest_discover_tests(db_tests)
endif()
