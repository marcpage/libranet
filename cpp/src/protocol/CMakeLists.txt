add_library(libranet_protocol STATIC
    BackupRequest.cpp
    Body.cpp
    BuildRequest.cpp
    Credentials.cpp
    DialRequest.cpp
    DropRequest.cpp
    ExportRequest.cpp
    HostName.cpp
    IdentityRequest.cpp
    LocalPath.cpp
    NodeList.cpp
    OnConflict.cpp
    RequestPassword.cpp
    RestoreRequest.cpp
    SearchResults.cpp
    SeekList.cpp
)
add_library(libranet::protocol ALIAS libranet_protocol)
target_include_directories(libranet_protocol PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(libranet_protocol PUBLIC
    libranet::crypto
    libranet::http
    libranet::logger
    libranet::net
    libranet::storage
    libranet::types
    libranet::unicode
)

if(BUILD_TESTING)
    add_executable(protocol_tests
        tests/TestBackupRequest.cpp
        tests/TestBody.cpp
        tests/TestBuildRequest.cpp
        tests/TestCredentials.cpp
        tests/TestDialRequest.cpp
        tests/TestDropRequest.cpp
        tests/TestExportRequest.cpp
        tests/TestHostName.cpp
        tests/TestIdentityRequest.cpp
        tests/TestJobRemoved.cpp
        tests/TestJobsState.cpp
        tests/TestLocalPath.cpp
        tests/TestNodeList.cpp
        tests/TestOnConflict.cpp
        tests/TestRequestPassword.cpp
        tests/TestRestoreRequest.cpp
        tests/TestRunRequested.cpp
        tests/TestSearchResults.cpp
        tests/TestSeekList.cpp
        tests/TestTasksState.cpp
    )
    target_link_libraries(protocol_tests PRIVATE libranet::protocol GTest::gtest_main)
    gtest_discover_tests(protocol_tests)
endif()

if(LIBRANET_FUZZERS)
    libranet_add_fuzzer(backup_request_fuzzer fuzz/FuzzBackupRequest.cpp libranet::protocol)
    libranet_add_fuzzer(build_request_fuzzer fuzz/FuzzBuildRequest.cpp libranet::protocol)
    libranet_add_fuzzer(credentials_fuzzer fuzz/FuzzCredentials.cpp libranet::protocol)
    libranet_add_fuzzer(dial_request_fuzzer fuzz/FuzzDialRequest.cpp libranet::protocol)
    libranet_add_fuzzer(drop_request_fuzzer fuzz/FuzzDropRequest.cpp libranet::protocol)
    libranet_add_fuzzer(export_request_fuzzer fuzz/FuzzExportRequest.cpp libranet::protocol)
    libranet_add_fuzzer(identity_request_fuzzer fuzz/FuzzIdentityRequest.cpp libranet::protocol)
    libranet_add_fuzzer(local_path_fuzzer fuzz/FuzzLocalPath.cpp libranet::protocol)
    libranet_add_fuzzer(node_list_fuzzer fuzz/FuzzNodeList.cpp libranet::protocol)
    libranet_add_fuzzer(restore_request_fuzzer fuzz/FuzzRestoreRequest.cpp libranet::protocol)
    libranet_add_fuzzer(search_results_fuzzer fuzz/FuzzSearchResults.cpp libranet::protocol)
    libranet_add_fuzzer(seek_list_fuzzer fuzz/FuzzSeekList.cpp libranet::protocol)
endif()
