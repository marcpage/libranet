set(applications ${PROJECT_SOURCE_DIR}/../applications)
set(piece_size 4096)
file(GLOB_RECURSE shipped_files RELATIVE ${applications} CONFIGURE_DEPENDS ${applications}/*/*)
list(FILTER shipped_files EXCLUDE REGEX "(^|/)[.]")
set(pieces "")

foreach(path IN LISTS shipped_files)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${applications}/${path})
    file(SIZE ${applications}/${path} size)

    foreach(offset RANGE 0 ${size} ${piece_size})
        file(READ ${applications}/${path} piece OFFSET ${offset} LIMIT ${piece_size} HEX)
        string(REGEX REPLACE "(..)" "\\\\x\\1" piece "${piece}")
        string(APPEND pieces "    {\"${path}\"sv, \"${piece}\"sv},\n")
    endforeach()
endforeach()

configure_file(ShippedFiles.cpp.in ShippedFiles.cpp @ONLY)

add_library(libranet_app STATIC
    Handler.cpp
    OwnPages.cpp
    Registry.cpp
    Shipped.cpp
    ${CMAKE_CURRENT_BINARY_DIR}/ShippedFiles.cpp
    Store.cpp
)
add_library(libranet::app ALIAS libranet_app)
target_include_directories(libranet_app PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(libranet_app PUBLIC
    libranet::bundle
    libranet::crypto
    libranet::http
    libranet::io
    libranet::logger
    libranet::storage
    libranet::types
    libranet::web
    Threads::Threads
)

if(BUILD_TESTING)
    add_executable(app_tests
        tests/TestHandler.cpp
        tests/TestOwnPages.cpp
        tests/TestRegistry.cpp
        tests/TestShipped.cpp
        tests/TestStore.cpp
    )
    target_link_libraries(app_tests PRIVATE libranet::app GTest::gtest_main)
    target_compile_definitions(app_tests PRIVATE "LIBRANET_APPLICATIONS=\"${applications}\"")
    gtest_discover_tests(app_tests)
endif()

if(LIBRANET_FUZZERS)
    libranet_add_fuzzer(registry_fuzzer fuzz/FuzzRegistry.cpp libranet::app)
    libranet_add_fuzzer(store_fuzzer fuzz/FuzzStore.cpp libranet::app)
endif()
