add_library(libranet_http STATIC
    BasicCredentials.cpp
    ByteRange.cpp
    Headers.cpp
    MediaTypes.cpp
    Problem.cpp
    Query.cpp
    Request.cpp
    Response.cpp
    ResponseCode.cpp
    StructuredField.cpp
    Url.cpp
)
add_library(libranet::http ALIAS libranet_http)
target_include_directories(libranet_http PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(libranet_http PUBLIC
    libranet::crypto
    libranet::io
    libranet::logger
    libranet::types
)

if(BUILD_TESTING)
    add_executable(http_tests
        tests/TestBasicCredentials.cpp
        tests/TestByteRange.cpp
        tests/TestHeaders.cpp
        tests/TestMediaTypes.cpp
        tests/TestProblem.cpp
        tests/TestQuery.cpp
        tests/TestRequest.cpp
        tests/TestResponse.cpp
        tests/TestResponseCode.cpp
        tests/TestStructuredField.cpp
        tests/TestTokens.cpp
        tests/TestUrl.cpp
    )
    target_link_libraries(http_tests PRIVATE libranet::http GTest::gtest_main)
    gtest_discover_tests(http_tests)
endif()

if(LIBRANET_FUZZERS)
    libranet_add_fuzzer(basic_credentials_fuzzer fuzz/FuzzBasicCredentials.cpp libranet::http)
    libranet_add_fuzzer(byte_range_fuzzer fuzz/FuzzByteRange.cpp libranet::http)
    libranet_add_fuzzer(headers_fuzzer fuzz/FuzzHeaders.cpp libranet::http)
    libranet_add_fuzzer(query_fuzzer fuzz/FuzzQuery.cpp libranet::http)
    libranet_add_fuzzer(request_fuzzer fuzz/FuzzRequest.cpp libranet::http)
    libranet_add_fuzzer(response_fuzzer fuzz/FuzzResponse.cpp libranet::http)
    libranet_add_fuzzer(structured_field_fuzzer fuzz/FuzzStructuredField.cpp libranet::http)
    libranet_add_fuzzer(url_fuzzer fuzz/FuzzUrl.cpp libranet::http)
endif()
