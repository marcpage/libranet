add_library(libranet_io STATIC
    BufferedReader.cpp
    Descriptor.cpp
    Directories.cpp
    DirectoryWalk.cpp
    ExtendedAttributes.cpp
    FileReader.cpp
    IgnoredPaths.cpp
    IReader.cpp
    MeteredReader.cpp
    PathInfo.cpp
    SafeWriteFile.cpp
    SocketReader.cpp
)
add_library(libranet::io ALIAS libranet_io)
target_include_directories(libranet_io PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(libranet_io PUBLIC libranet::net libranet::types)

if(BUILD_TESTING)
    add_executable(io_tests
        tests/TestBufferedReader.cpp
        tests/TestDescriptor.cpp
        tests/TestDirectories.cpp
        tests/TestDirectoryWalk.cpp
        tests/TestExtendedAttributes.cpp
        tests/TestFileReader.cpp
        tests/TestIgnoredPaths.cpp
        tests/TestMeteredReader.cpp
        tests/TestPathInfo.cpp
        tests/TestSafeWriteFile.cpp
        tests/TestSocketReader.cpp
    )
    target_link_libraries(io_tests PRIVATE libranet::io GTest::gtest_main)
    gtest_discover_tests(io_tests)
endif()
