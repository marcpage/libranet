#include "IEncryptKey.hpp"

#include <memory>

#if __APPLE__
#include "AesMacos.hpp"
using AesType = crypto::AesMacos;
#else
#include "AesOpenSsl.hpp"
using AesType = crypto::AesOpenSsl;
#endif

using std::make_unique;

namespace crypto {

IEncryptKey::Ptr IEncryptKey::Aes(const Data& raw_key, AesMode mode, AesPadding padding) {
    return make_unique<AesType>(raw_key, mode, padding);
}

} // namespace crypto
