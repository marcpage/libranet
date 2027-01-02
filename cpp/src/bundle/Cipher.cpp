#include "Cipher.hpp"

#include <string>
#include <string_view>

#include "crypto/IEncryptKey.hpp"
#include "types/Converter.hpp"

using bundle::Cipher;
using crypto::IEncryptKey;
using std::string;
using std::string_view;
using types::Converter;

namespace bundle {

IEncryptKey::Ptr Cipher::with_key(const Data& key) {
    return IEncryptKey::Aes(key, IEncryptKey::AesMode::Cbc, IEncryptKey::AesPadding::Pkcs7);
}

Cipher::Data Cipher::initialization_vector_of(string_view option, const string& what) {
    if (option.empty()) {
        return Data(IEncryptKey::aes_block_size);
    }

    return Converter::bytes_of_hex(option.substr(initialization_vector_prefix.size()),
                                   IEncryptKey::aes_block_size, what);
}

} // namespace bundle
