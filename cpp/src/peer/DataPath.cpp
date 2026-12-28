#include "DataPath.hpp"

#include <string>
#include <utility>

#include "http/ApiPaths.hpp"
#include "http/MediaTypes.hpp"
#include "http/Methods.hpp"
#include "http/Request.hpp"
#include "storage/Identifier.hpp"

using http::data_path_prefix;
using http::get_method;
using http::octet_stream_content_type;
using http::put_method;
using http::Request;
using std::string;
using storage::Identifier;

namespace peer {

string DataPath::of(const Identifier& identifier) {
    return string(data_path_prefix) + identifier.to_string();
}

Request DataPath::get(const Identifier& identifier) {
    return Request::make(get_method, of(identifier));
}

Request DataPath::put(const Identifier& identifier, string body) {
    return Request::make(put_method, of(identifier), std::move(body), octet_stream_content_type);
}

} // namespace peer
