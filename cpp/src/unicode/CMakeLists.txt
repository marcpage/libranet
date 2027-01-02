add_library(libranet_unicode STATIC
    CaseFold.cpp
    NfcMacos.cpp
    NfcUtf8proc.cpp
    Utf8proc.cpp
)
add_library(libranet::unicode ALIAS libranet_unicode)
target_include_directories(libranet_unicode PUBLIC ${PROJECT_SOURCE_DIR}/src)
find_package(utf8proc REQUIRED)
target_link_libraries(libranet_unicode PRIVATE utf8proc::utf8proc)
if(APPLE)
    target_link_libraries(libranet_unicode PRIVATE libranet::crypto)
endif()

if(BUILD_TESTING)
    add_executable(unicode_tests
        tests/TestCaseFold.cpp
        tests/TestNfc.cpp
    )
    target_link_libraries(unicode_tests PRIVATE libranet::types libranet::unicode GTest::gtest_main)
    gtest_discover_tests(unicode_tests)
endif()
