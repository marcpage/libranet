find_package(OpenSSL REQUIRED)

add_library(libranet_crypto STATIC
    AesMacos.cpp
    AesOpenSsl.cpp
    Argon2idOpenSsl.cpp
    Base64.cpp
    CFBytes.cpp
    DerReader.cpp
    Ed25519OpenSsl.cpp
    IEncryptKey.cpp
    IHasher.cpp
    IMultiKey.cpp
    IPasswordHasher.cpp
    ISignKey.cpp
    OpenSsl.cpp
    Pem.cpp
    RsaDer.cpp
    RsaEncryptKeyMacos.cpp
    RsaEncryptKeyOpenSsl.cpp
    RsaMacos.cpp
    RsaOpenSsl.cpp
    RsaPemMacos.cpp
    RsaPemOpenSsl.cpp
    RsaSignKeyMacos.cpp
    RsaSignKeyOpenSsl.cpp
    Sha256Macos.cpp
    Sha256OpenSsl.cpp
)
add_library(libranet::crypto ALIAS libranet_crypto)
target_include_directories(libranet_crypto PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(libranet_crypto PUBLIC OpenSSL::Crypto libranet::logger libranet::types)
if(APPLE)
    target_link_libraries(libranet_crypto PUBLIC
        "-framework CoreFoundation"
        "-framework Security"
    )
endif()

if(BUILD_TESTING)
    add_executable(crypto_tests
        tests/TestBase64.cpp
        tests/TestCFObject.cpp
        tests/TestDerReader.cpp
        tests/TestIEncryptKey.cpp
        tests/TestIHasher.cpp
        tests/TestIMultiKey.cpp
        tests/TestIPasswordHasher.cpp
        tests/TestISignKey.cpp
        tests/TestPem.cpp
        tests/TestRsaDer.cpp
    )
    target_link_libraries(crypto_tests PRIVATE libranet::crypto GTest::gtest_main)
    # The tests that run on each implementation take functions that make
    # it, whose addresses would change from build to build in the tests'
    # names: they are numbered instead.
    gtest_discover_tests(crypto_tests NO_PRETTY_VALUES)
endif()

if(LIBRANET_FUZZERS)
    libranet_add_fuzzer(der_reader_fuzzer fuzz/FuzzDerReader.cpp libranet::crypto)
    libranet_add_fuzzer(pem_fuzzer fuzz/FuzzPem.cpp libranet::crypto)
    libranet_add_fuzzer(rsa_der_fuzzer fuzz/FuzzRsaDer.cpp libranet::crypto)
endif()
