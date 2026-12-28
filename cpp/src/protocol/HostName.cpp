#include "HostName.hpp"

#include <algorithm>
#include <cctype>
#include <string_view>

#include "http/Url.hpp"
#include "net/IpAddress.hpp"

using http::Url;
using net::IpAddress;
using std::all_of;
using std::isalnum;
using std::string_view;

namespace protocol {

bool HostName::is_host(string_view host) {
    if (host.find(':') != string_view::npos) {
        return IpAddress::try_parse(host).has_value();
    }

    return !host.empty() && all_of(host.begin(), host.end(), [](char character) {
        return isalnum(static_cast<unsigned char>(character)) != 0
               || Url::unreserved.find(character) != string_view::npos;
    });
}

} // namespace protocol
