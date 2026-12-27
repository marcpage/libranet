#include <gtest/gtest.h>
#include <array>
#include <cstddef>
#include <exception>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "crypto/ISignKey.hpp"
#include "crypto/Pem.hpp"
#include "crypto/tests/Fixtures.hpp"
#include "types/Converter.hpp"

using crypto::ISignKey;
using crypto::Pem;
using fixtures::bytes;
using fixtures::rsa_message;
using fixtures::rsa_pkcs1_private_pem;
using fixtures::rsa_pkcs1_public_pem;
using fixtures::rsa_pkcs8_private_pem;
using fixtures::rsa_pss_signature;
using fixtures::rsa_spki_public_pem;
using std::array;
using std::byte;
using std::exception;
using std::invalid_argument;
using std::runtime_error;
using std::string;
using std::string_view;
using std::vector;
using testing::TestWithParam;
using testing::Values;
using testing::ValuesIn;
using types::Converter;

namespace {

// An Ed25519 signature's size, in bytes.
constexpr auto signature_size = 64U;

// RFC 8032's first Ed25519 test vector, its key in the PEM forms Python's
// cryptography package writes, as the Python node does: PKCS #8 for the
// private key, and SubjectPublicKeyInfo for the public key.
constexpr auto rfc_8032_private_pem =
    "-----BEGIN PRIVATE KEY-----\n"
    "MC4CAQAwBQYDK2VwBCIEIJ1hsZ3v/VpguoRK9JLsLMREScVpezJpGXA7rAMcrn9g\n"
    "-----END PRIVATE KEY-----\n";
constexpr auto rfc_8032_public_pem =
    "-----BEGIN PUBLIC KEY-----\n"
    "MCowBQYDK2VwAyEA11qYAYKxCrfVS/7TyWQHOg7hcvPapiMlrwIaaPcHURo=\n"
    "-----END PUBLIC KEY-----\n";
// Its signature of the empty message.
constexpr auto rfc_8032_signature =
    "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555"
    "fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b";

// An X25519 public key: the same size as an Ed25519 one, for key agreement.
constexpr auto x25519_public_pem =
    "-----BEGIN PUBLIC KEY-----\n"
    "MCowBQYDK2VuAyEAj0DFrbaPJWJK5bIU6nZ6bslNgp09e14a0bpvPiE4KF8=\n"
    "-----END PUBLIC KEY-----\n";

// The SubjectPublicKeyInfo of an Ed25519 public key, up to its raw bytes.
constexpr auto ed25519_spki_prefix = "302a300506032b6570032100";

// The raw Ed25519 public keys of RFC 8032 §5.1.2, in hex, that are points of
// small order, with the sign of x clear: the y-coordinates of the eight
// points, and the encodings of 0 and 1 as p and p + 1 that are not canonical.
constexpr array<string_view, 7> small_order_keys{
    "0000000000000000000000000000000000000000000000000000000000000000",
    "0100000000000000000000000000000000000000000000000000000000000000",
    "26e8958fc2b227b045c3f489f2ef98f0d5dfac05d3c63339b13802886d53fc05",
    "c7176a703d4dd84fba3c0b760d10670f2a2053fa2c39ccc64ec7fd7792ac037a",
    "ecffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f",
    "edffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f",
    "eeffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f",
};

// The top bit of a raw Ed25519 public key's last byte: the sign of x.
constexpr byte x_sign_bit{0x80};

// What ISignKey::from_pem() says is wrong with a PEM it turns down; empty if
// it reads it.
string refusal(string_view pem) {
    try {
        (void)ISignKey::from_pem(pem);
    } catch (const exception& error) {
        return error.what();
    }

    return {};
}

// The SubjectPublicKeyInfo of the raw Ed25519 public key that hex names.
vector<byte> ed25519_public_der(string_view raw_key) {
    return bytes(string(ed25519_spki_prefix).append(raw_key));
}

// Each test runs on one of the raw Ed25519 public keys of small order.
class Ed25519SmallOrderTest : public TestWithParam<string_view> {};

// Reads an RSA signing key from a PEM.
using ReadRsaKey = ISignKey::Ptr (*)(string_view pem);

// Each test runs on ISignKey::from_pem(), which reads RSA keys with Apple's
// RSA on macOS, and OpenSSL's elsewhere. On macOS, each runs on OpenSSL's as
// well.
class RsaSignKeyTest : public TestWithParam<ReadRsaKey> {};

} // namespace

TEST(ISignKeyTest, Ed25519GenerationAndSigning) {
    const auto signer = ISignKey::Ed25519();
    const string message = "Libranet Ed25519 digital signature test message.";
    const auto signature = signer->sign(message);

    EXPECT_TRUE(signer->has_private_key());
    EXPECT_EQ(signer->id(), "ed25519-key");
    EXPECT_EQ(signature.size(), signature_size);
    EXPECT_TRUE(signer->verify(message, signature));
    EXPECT_FALSE(signer->verify("Tampered message", signature));
}

TEST(ISignKeyTest, Ed25519KeysDiffer) {
    EXPECT_NE(ISignKey::Ed25519()->public_pem(), ISignKey::Ed25519()->public_pem());
}

TEST(ISignKeyTest, Ed25519PublicOnlyVerification) {
    const auto signer = ISignKey::Ed25519();
    const string message = "Message to be verified by public key.";
    const auto signature = signer->sign(message);
    const auto verifier = ISignKey::from_pem(signer->public_pem());

    EXPECT_FALSE(verifier->has_private_key());
    EXPECT_THROW((void)verifier->sign(message), runtime_error);
    EXPECT_THROW((void)verifier->private_pem(), runtime_error);
    EXPECT_TRUE(verifier->verify(message, signature));
}

TEST(ISignKeyTest, Ed25519PemRoundtrip) {
    const auto original = ISignKey::Ed25519();
    const auto restored = ISignKey::from_pem(original->private_pem());
    const string message = "PEM roundtrip payload.";

    EXPECT_TRUE(restored->has_private_key());
    EXPECT_EQ(restored->public_pem(), original->public_pem());
    EXPECT_EQ(restored->private_pem(), original->private_pem());
    // Ed25519 signatures are deterministic: the same key signs the same
    // message the same way.
    EXPECT_EQ(restored->sign(message), original->sign(message));
    EXPECT_TRUE(restored->verify(message, original->sign(message)));
}

TEST(ISignKeyTest, Ed25519Rfc8032Vector) {
    const auto signer = ISignKey::from_pem(rfc_8032_private_pem);
    const auto verifier = ISignKey::from_pem(rfc_8032_public_pem);
    const auto signature = signer->sign("");

    EXPECT_EQ(Converter::hex_of(signature), rfc_8032_signature);
    EXPECT_TRUE(verifier->verify("", signature));
    EXPECT_FALSE(verifier->verify("x", signature));
}

TEST(ISignKeyTest, Ed25519PemMatchesPython) {
    const auto signer = ISignKey::from_pem(rfc_8032_private_pem);
    const auto verifier = ISignKey::from_pem(rfc_8032_public_pem);

    EXPECT_EQ(signer->private_pem(), rfc_8032_private_pem);
    EXPECT_EQ(signer->public_pem(), rfc_8032_public_pem);
    EXPECT_EQ(verifier->public_pem(), rfc_8032_public_pem);
}

TEST(ISignKeyTest, Ed25519InvalidInputs) {
    // Invalid PEM string should throw
    EXPECT_THROW((void)ISignKey::from_pem(
                     "-----BEGIN BAD KEY-----\ninvalid\n-----END BAD KEY-----"),
                 exception);

    // A key of another type, or bytes that are no key, is refused.
    EXPECT_THROW((void)ISignKey::from_pem(x25519_public_pem),
                 invalid_argument);
    EXPECT_THROW((void)ISignKey::from_pem(
                     "-----BEGIN PUBLIC KEY-----\nYWJj\n-----END PUBLIC KEY-----\n"),
                 invalid_argument);

    // Verification with invalid signature size should return false rather than
    // throw
    const auto signer = ISignKey::Ed25519();
    const ISignKey::Data bad_signature(signature_size / 2, byte{0x00});

    EXPECT_FALSE(signer->verify("test", bad_signature));
}

TEST_P(Ed25519SmallOrderTest, Refused) {
    const auto pem = Pem::wrap("PUBLIC KEY", ed25519_public_der(GetParam()));

    EXPECT_THROW((void)ISignKey::from_pem(pem), invalid_argument);
    EXPECT_NE(refusal(pem).find("small order"), string::npos);
}

TEST_P(Ed25519SmallOrderTest, RefusedWithTheSignOfXSet) {
    auto der = ed25519_public_der(GetParam());

    der.back() |= x_sign_bit;
    EXPECT_NE(refusal(Pem::wrap("PUBLIC KEY", der)).find("small order"),
              string::npos);
}

INSTANTIATE_TEST_SUITE_P(SmallOrder, Ed25519SmallOrderTest, ValuesIn(small_order_keys));

TEST(ISignKeyTest, DamagedRsaKeyRefusedByRsaReader) {
    string damaged = rsa_pkcs1_private_pem;

    // The DER's first three bytes become zeros, so it is no SEQUENCE.
    damaged.replace(damaged.find('\n') + 1, 4, "AAAA");

    const auto message = refusal(damaged);

    // The RSA reader says what is wrong with the key; the Ed25519 reader,
    // given it, would say only that it does not know the label.
    EXPECT_FALSE(message.empty());
    EXPECT_EQ(message.find("label"), string::npos) << message;
}

TEST(ISignKeyTest, KeysOfOtherAlgorithmsRefused) {
    EXPECT_EQ(refusal(x25519_public_pem).find("Neither an RSA nor an Ed25519 key"), 0U);
    EXPECT_EQ(refusal("-----BEGIN CERTIFICATE-----\nYWJj\n-----END CERTIFICATE-----\n")
                  .find("Neither an RSA nor an Ed25519 key"),
              0U);
}

// DER has one way to write each length, the shortest, so a key with another is
// not in DER.
TEST(ISignKeyTest, LengthsNotInTheirShortestFormRefused) {
    constexpr string_view rsa_header = "30819f";
    const auto spki = Converter::hex_of(Pem::unwrap(rfc_8032_public_pem).der_bytes);
    const auto raw_key = spki.substr(string_view(ed25519_spki_prefix).size());
    auto rsa_spki = Converter::hex_of(Pem::unwrap(rsa_spki_public_pem).der_bytes);

    ASSERT_EQ(rsa_spki.rfind(rsa_header, 0), 0U);
    rsa_spki.replace(0, rsa_header.size(), "3082009f");

    for (const auto& malformed : {
             // The SubjectPublicKeyInfo's, in the long form, and in that with
             // a byte to spare.
             "30812a300506032b6570032100" + raw_key,
             "3082002a300506032b6570032100" + raw_key,
             // The AlgorithmIdentifier's.
             "302b30810506032b6570032100" + raw_key,
             // The object identifier's.
             "302b30060681032b6570032100" + raw_key,
             rsa_spki,
         }) {
        const auto pem = Pem::wrap("PUBLIC KEY", bytes(malformed));

        EXPECT_EQ(refusal(pem).find("Neither an RSA nor an Ed25519 key"), 0U) << malformed;
    }
}

TEST_P(RsaSignKeyTest, ReadsPythonKey) {
    const auto signer = GetParam()(rsa_pkcs1_private_pem);
    const auto verifier = GetParam()(rsa_pkcs1_public_pem);
    const auto signature = bytes(rsa_pss_signature);

    EXPECT_EQ(signer->id(), "rsa-pss-sha256");
    EXPECT_TRUE(signer->has_private_key());
    EXPECT_FALSE(verifier->has_private_key());
    EXPECT_TRUE(verifier->verify(rsa_message, signature));
    EXPECT_TRUE(verifier->verify(rsa_message, signer->sign(rsa_message)));
    EXPECT_FALSE(verifier->verify("Tampered message", signature));
    EXPECT_THROW((void)verifier->sign(rsa_message), runtime_error);
    EXPECT_THROW((void)verifier->private_pem(), runtime_error);
    EXPECT_FALSE(verifier->public_pem().empty());
    EXPECT_FALSE(signer->private_pem().empty());
}

TEST_P(RsaSignKeyTest, ReadsPkcs8AndSpki) {
    const auto signer = GetParam()(rsa_pkcs8_private_pem);
    const auto verifier = GetParam()(rsa_spki_public_pem);
    const auto signature = bytes(rsa_pss_signature);

    EXPECT_TRUE(signer->has_private_key());
    EXPECT_FALSE(verifier->has_private_key());
    EXPECT_TRUE(verifier->verify(rsa_message, signature));
    EXPECT_TRUE(verifier->verify(rsa_message, signer->sign(rsa_message)));
}

INSTANTIATE_TEST_SUITE_P(Factory, RsaSignKeyTest, Values(&ISignKey::from_pem));
#if __APPLE__
#include "crypto/RsaSignKeyOpenSsl.hpp"

INSTANTIATE_TEST_SUITE_P(OpenSsl, RsaSignKeyTest,
                         Values(&crypto::RsaSignKeyOpenSsl::from_pem));
#endif
