add_library(libranet_web STATIC
    BundlePaths.cpp
    ConnectionInfo.cpp
    PacedSocket.cpp
    RefererPage.cpp
    Refusals.cpp
    Server.cpp
    ServerThread.cpp
    SiteChecks.cpp
)
add_library(libranet::web ALIAS libranet_web)
target_include_directories(libranet_web PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(libranet_web PUBLIC
    libranet::bundle
    libranet::http
    libranet::io
    libranet::logger
    libranet::msg
    libranet::net
    libranet::storage
    libranet::types
    Threads::Threads
)

if(BUILD_TESTING)
    add_executable(web_tests
        tests/TestBundlePaths.cpp
        tests/TestConnectionInfo.cpp
        tests/TestRefererPage.cpp
        tests/TestRefusals.cpp
        tests/TestServer.cpp
        tests/TestServerThread.cpp
        tests/TestSiteChecks.cpp
    )
    target_link_libraries(web_tests PRIVATE libranet::web GTest::gtest_main)
    gtest_discover_tests(web_tests)
endif()
