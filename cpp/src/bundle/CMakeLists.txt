add_library(libranet_bundle STATIC
    AttributeTransfer.cpp
    Builder.cpp
    Bundle.cpp
    Cipher.cpp
    DirectoryBuilder.cpp
    EntryPath.cpp
    ExpandedBundle.cpp
    FileReader.cpp
    Layers.cpp
    NeededObjects.cpp
    PartPath.cpp
    PartWriter.cpp
    PathWalk.cpp
    PersonProtection.cpp
    Protection.cpp
    Reader.cpp
    SignedBundle.cpp
    StoredDirectory.cpp
    StoredVersion.cpp
)
add_library(libranet::bundle ALIAS libranet_bundle)
target_include_directories(libranet_bundle PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(libranet_bundle PUBLIC
    libranet::crypto
    libranet::http
    libranet::io
    libranet::logger
    libranet::msg
    libranet::storage
    libranet::types
    libranet::unicode
    Threads::Threads
)

if(BUILD_TESTING)
    add_executable(bundle_tests
        tests/TestAttributeTransfer.cpp
        tests/TestBuilder.cpp
        tests/TestBundle.cpp
        tests/TestCipher.cpp
        tests/TestDirectoryBuilder.cpp
        tests/TestEntryPath.cpp
        tests/TestExpandedBundle.cpp
        tests/TestFileReader.cpp
        tests/TestLayers.cpp
        tests/TestNeededObjects.cpp
        tests/TestPartPath.cpp
        tests/TestPartWriter.cpp
        tests/TestPathWalk.cpp
        tests/TestPersonProtection.cpp
        tests/TestProtection.cpp
        tests/TestReader.cpp
        tests/TestSignedBundle.cpp
        tests/TestStoredDirectory.cpp
        tests/TestStoredVersion.cpp
    )
    target_link_libraries(bundle_tests PRIVATE libranet::bundle GTest::gtest_main)
    gtest_discover_tests(bundle_tests)
endif()

if(LIBRANET_FUZZERS)
    libranet_add_fuzzer(bundle_fuzzer fuzz/FuzzBundle.cpp libranet::bundle)
    libranet_add_fuzzer(entry_path_fuzzer fuzz/FuzzEntryPath.cpp libranet::bundle)
    libranet_add_fuzzer(part_path_fuzzer fuzz/FuzzPartPath.cpp libranet::bundle)
    libranet_add_fuzzer(person_protection_fuzzer fuzz/FuzzPersonProtection.cpp libranet::bundle)
    libranet_add_fuzzer(protection_fuzzer fuzz/FuzzProtection.cpp libranet::bundle)
    libranet_add_fuzzer(signed_bundle_fuzzer fuzz/FuzzSignedBundle.cpp libranet::bundle)
endif()
