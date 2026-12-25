add_library(libranet_api STATIC
    ApplicationsHandler.cpp
    BundleReadHandler.cpp
    ClientHandler.cpp
    DataHandler.cpp
    NodesHandler.cpp
    SearchHandler.cpp
    SeekHandler.cpp
    Service.cpp
    SignatureGuard.cpp
    SignedHandler.cpp
    StoreHandler.cpp
)
add_library(libranet::api ALIAS libranet_api)
target_include_directories(libranet_api PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(libranet_api PUBLIC
    libranet::app
    libranet::bundle
    libranet::http
    libranet::identity
    libranet::logger
    libranet::msg
    libranet::net
    libranet::protocol
    libranet::stats
    libranet::storage
    libranet::types
    libranet::web
    Threads::Threads
)

if(BUILD_TESTING)
    add_executable(api_tests
        tests/TestApplicationsHandler.cpp
        tests/TestBundleReadHandler.cpp
        tests/TestClientHandler.cpp
        tests/TestDataHandler.cpp
        tests/TestNodesHandler.cpp
        tests/TestSearchHandler.cpp
        tests/TestSeekHandler.cpp
        tests/TestService.cpp
        tests/TestSignatureGuard.cpp
        tests/TestSignedHandler.cpp
        tests/TestStoreHandler.cpp
    )
    target_link_libraries(api_tests PRIVATE libranet::api GTest::gtest_main)
    gtest_discover_tests(api_tests)
endif()
