add_library(libranet_config STATIC
    ApplicationsHandler.cpp
    BackupHandler.cpp
    BackupJobHandler.cpp
    BackupReports.cpp
    ConnectHandler.cpp
    Credential.cpp
    DialOutcomes.cpp
    Guard.cpp
    NodeHandler.cpp
    NotOffered.cpp
    Service.cpp
)
add_library(libranet::config ALIAS libranet_config)
target_include_directories(libranet_config PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(libranet_config PUBLIC
    libranet::app
    libranet::bundle
    libranet::crypto
    libranet::http
    libranet::identity
    libranet::io
    libranet::logger
    libranet::msg
    libranet::net
    libranet::peer
    libranet::protocol
    libranet::storage
    libranet::types
    libranet::web
    Threads::Threads
)

if(BUILD_TESTING)
    add_executable(config_tests
        tests/TestApplicationsHandler.cpp
        tests/TestBackupHandler.cpp
        tests/TestBackupJobHandler.cpp
        tests/TestBackupReports.cpp
        tests/TestConnectHandler.cpp
        tests/TestCredential.cpp
        tests/TestDialOutcomes.cpp
        tests/TestGuard.cpp
        tests/TestNodeHandler.cpp
        tests/TestNotOffered.cpp
        tests/TestService.cpp
    )
    target_link_libraries(config_tests PRIVATE libranet::config GTest::gtest_main)
    gtest_discover_tests(config_tests)
endif()

if(LIBRANET_FUZZERS)
    libranet_add_fuzzer(applications_handler_fuzzer fuzz/FuzzApplicationsHandler.cpp libranet::config)
endif()
