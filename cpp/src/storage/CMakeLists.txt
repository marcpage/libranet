find_package(miniz REQUIRED)
find_package(ZLIB REQUIRED)

add_library(libranet_storage STATIC
    AnnouncingStore.cpp
    ArchiveSource.cpp
    ArchiveWriter.cpp
    Arrivals.cpp
    CombinedSource.cpp
    DataDir.cpp
    Departures.cpp
    HashPrefix.cpp
    Identifier.cpp
    MemorySource.cpp
    Received.cpp
    SearchAnswers.cpp
    ShunnedContent.cpp
    StorageGate.cpp
    UnshunnedSource.cpp
    Zlib.cpp
)
add_library(libranet::storage ALIAS libranet_storage)
target_include_directories(libranet_storage PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(libranet_storage
    PUBLIC
        libranet::crypto
        libranet::io
        libranet::logger
        libranet::msg
        libranet::types
        Threads::Threads
    PRIVATE
        miniz::miniz
        ZLIB::ZLIB
)
target_compile_definitions(libranet_storage PRIVATE ZLIB_CONST)

if(BUILD_TESTING)
    add_executable(storage_tests
        tests/TestAnnouncingStore.cpp
        tests/TestArchiveSource.cpp
        tests/TestArchiveWriter.cpp
        tests/TestArrivals.cpp
        tests/TestCombinedSource.cpp
        tests/TestDataAlreadyHeld.cpp
        tests/TestDataDeleted.cpp
        tests/TestDataDir.cpp
        tests/TestDataNotFound.cpp
        tests/TestDataNotStored.cpp
        tests/TestDataRequested.cpp
        tests/TestDataShunned.cpp
        tests/TestDataStored.cpp
        tests/TestDepartures.cpp
        tests/TestHashPrefix.cpp
        tests/TestIdentifier.cpp
        tests/TestMemorySource.cpp
        tests/TestReceived.cpp
        tests/TestSearchAnswered.cpp
        tests/TestSearchAnswers.cpp
        tests/TestShunnedContent.cpp
        tests/TestStorageFull.cpp
        tests/TestStorageGate.cpp
        tests/TestUnshunnedSource.cpp
        tests/TestZlib.cpp
    )
    target_link_libraries(storage_tests PRIVATE
        libranet::storage
        miniz::miniz
        GTest::gtest_main
    )
    gtest_discover_tests(storage_tests)
endif()

if(LIBRANET_FUZZERS)
    libranet_add_fuzzer(archive_source_fuzzer fuzz/FuzzArchiveSource.cpp libranet::storage)
    libranet_add_fuzzer(zlib_fuzzer fuzz/FuzzZlib.cpp libranet::storage)
endif()
