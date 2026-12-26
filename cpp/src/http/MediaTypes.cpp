#include "MediaTypes.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <string_view>

#include "Tokens.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"

using http::Tokens;
using std::array;
using std::find_if;
using std::optional;
using std::string;
using std::string_view;
using types::Converter;
using types::octet_stream_content_type;

namespace {

struct KnownType {
    string_view extension; // In lower case, with its dot
    string_view media_type;
};

// Python 3.14's mimetypes table, with its common types, as the Python node
// uses. It leaves out .gz, and has no other compression's extension, so that
// a compressed file is served as bytes: its type would describe what it holds
// once decompressed (HTTP API §13).
constexpr array known_types{
    KnownType{".3g2", "audio/3gpp2"},
    KnownType{".3gp", "audio/3gpp"},
    KnownType{".3gpp", "audio/3gpp"},
    KnownType{".3gpp2", "audio/3gpp2"},
    KnownType{".7z", "application/x-7z-compressed"},
    KnownType{".a", "application/octet-stream"},
    KnownType{".aac", "audio/aac"},
    KnownType{".adts", "audio/aac"},
    KnownType{".ai", "application/postscript"},
    KnownType{".aif", "audio/x-aiff"},
    KnownType{".aifc", "audio/x-aiff"},
    KnownType{".aiff", "audio/x-aiff"},
    KnownType{".apk", "application/vnd.android.package-archive"},
    KnownType{".ass", "audio/aac"},
    KnownType{".au", "audio/basic"},
    KnownType{".avi", "video/vnd.avi"},
    KnownType{".avif", "image/avif"},
    KnownType{".bat", "text/plain"},
    KnownType{".bcpio", "application/x-bcpio"},
    KnownType{".bin", "application/octet-stream"},
    KnownType{".bmp", "image/bmp"},
    KnownType{".c", "text/plain"},
    KnownType{".cdf", "application/x-netcdf"},
    KnownType{".cpio", "application/x-cpio"},
    KnownType{".csh", "application/x-csh"},
    KnownType{".css", "text/css"},
    KnownType{".csv", "text/csv"},
    KnownType{".deb", "application/x-debian-package"},
    KnownType{".dll", "application/octet-stream"},
    KnownType{".doc", "application/msword"},
    KnownType{".docx", "application/vnd.openxmlformats-officedocument.wordprocessingml.document"},
    KnownType{".dot", "application/msword"},
    KnownType{".dvi", "application/x-dvi"},
    KnownType{".emf", "image/emf"},
    KnownType{".eml", "message/rfc822"},
    KnownType{".eot", "application/vnd.ms-fontobject"},
    KnownType{".eps", "application/postscript"},
    KnownType{".epub", "application/epub+zip"},
    KnownType{".etx", "text/x-setext"},
    KnownType{".exe", "application/octet-stream"},
    KnownType{".fits", "image/fits"},
    KnownType{".flac", "audio/flac"},
    KnownType{".g3", "image/g3fax"},
    KnownType{".gif", "image/gif"},
    KnownType{".glb", "model/gltf-binary"},
    KnownType{".gltf", "model/gltf+json"},
    KnownType{".gtar", "application/x-gtar"},
    KnownType{".h", "text/plain"},
    KnownType{".h5", "application/x-hdf5"},
    KnownType{".hdf", "application/x-hdf"},
    KnownType{".heic", "image/heic"},
    KnownType{".heif", "image/heif"},
    KnownType{".htm", "text/html"},
    KnownType{".html", "text/html"},
    KnownType{".ico", "image/vnd.microsoft.icon"},
    KnownType{".ief", "image/ief"},
    KnownType{".jp2", "image/jp2"},
    KnownType{".jpe", "image/jpeg"},
    KnownType{".jpeg", "image/jpeg"},
    KnownType{".jpg", "image/jpeg"},
    KnownType{".jpm", "image/jpm"},
    KnownType{".jpx", "image/jpx"},
    KnownType{".js", "text/javascript"},
    KnownType{".json", "application/json"},
    KnownType{".ksh", "text/plain"},
    KnownType{".latex", "application/x-latex"},
    KnownType{".loas", "audio/aac"},
    KnownType{".m1v", "video/mpeg"},
    KnownType{".m3u", "application/vnd.apple.mpegurl"},
    KnownType{".m3u8", "application/vnd.apple.mpegurl"},
    KnownType{".m4a", "audio/mp4"},
    KnownType{".m4v", "video/x-m4v"},
    KnownType{".man", "application/x-troff-man"},
    KnownType{".markdown", "text/markdown"},
    KnownType{".md", "text/markdown"},
    KnownType{".me", "application/x-troff-me"},
    KnownType{".mht", "message/rfc822"},
    KnownType{".mhtml", "message/rfc822"},
    KnownType{".mid", "audio/midi"},
    KnownType{".midi", "audio/midi"},
    KnownType{".mif", "application/x-mif"},
    KnownType{".mjs", "text/javascript"},
    KnownType{".mk3d", "video/matroska-3d"},
    KnownType{".mka", "audio/matroska"},
    KnownType{".mkv", "video/matroska"},
    KnownType{".mov", "video/quicktime"},
    KnownType{".movie", "video/x-sgi-movie"},
    KnownType{".mp2", "audio/mpeg"},
    KnownType{".mp3", "audio/mpeg"},
    KnownType{".mp4", "video/mp4"},
    KnownType{".mpa", "video/mpeg"},
    KnownType{".mpe", "video/mpeg"},
    KnownType{".mpeg", "video/mpeg"},
    KnownType{".mpg", "video/mpeg"},
    KnownType{".ms", "application/x-troff-ms"},
    KnownType{".n3", "text/n3"},
    KnownType{".nc", "application/x-netcdf"},
    KnownType{".nq", "application/n-quads"},
    KnownType{".nt", "application/n-triples"},
    KnownType{".nws", "message/rfc822"},
    KnownType{".o", "application/octet-stream"},
    KnownType{".obj", "application/octet-stream"},
    KnownType{".oda", "application/oda"},
    KnownType{".odg", "application/vnd.oasis.opendocument.graphics"},
    KnownType{".odp", "application/vnd.oasis.opendocument.presentation"},
    KnownType{".ods", "application/vnd.oasis.opendocument.spreadsheet"},
    KnownType{".odt", "application/vnd.oasis.opendocument.text"},
    KnownType{".ogg", "audio/ogg"},
    KnownType{".ogv", "video/ogg"},
    KnownType{".ogx", "application/ogg"},
    KnownType{".opus", "audio/opus"},
    KnownType{".otf", "font/otf"},
    KnownType{".p12", "application/x-pkcs12"},
    KnownType{".p7c", "application/pkcs7-mime"},
    KnownType{".pbm", "image/x-portable-bitmap"},
    KnownType{".pct", "image/pict"},
    KnownType{".pdf", "application/pdf"},
    KnownType{".pfx", "application/x-pkcs12"},
    KnownType{".pgm", "image/x-portable-graymap"},
    KnownType{".php", "application/x-httpd-php"},
    KnownType{".pic", "image/pict"},
    KnownType{".pict", "image/pict"},
    KnownType{".pl", "text/plain"},
    KnownType{".png", "image/png"},
    KnownType{".pnm", "image/x-portable-anymap"},
    KnownType{".pot", "application/vnd.ms-powerpoint"},
    KnownType{".ppa", "application/vnd.ms-powerpoint"},
    KnownType{".ppm", "image/x-portable-pixmap"},
    KnownType{".pps", "application/vnd.ms-powerpoint"},
    KnownType{".ppt", "application/vnd.ms-powerpoint"},
    KnownType{".pptx", "application/vnd.openxmlformats-officedocument.presentationml.presentation"},
    KnownType{".ps", "application/postscript"},
    KnownType{".pwz", "application/vnd.ms-powerpoint"},
    KnownType{".py", "text/x-python"},
    KnownType{".pyc", "application/x-python-code"},
    KnownType{".pyo", "application/x-python-code"},
    KnownType{".qt", "video/quicktime"},
    KnownType{".ra", "audio/x-pn-realaudio"},
    KnownType{".ram", "application/x-pn-realaudio"},
    KnownType{".rar", "application/vnd.rar"},
    KnownType{".ras", "image/x-cmu-raster"},
    KnownType{".rdf", "application/xml"},
    KnownType{".rgb", "image/x-rgb"},
    KnownType{".roff", "application/x-troff"},
    KnownType{".rpm", "application/x-rpm"},
    KnownType{".rst", "text/x-rst"},
    KnownType{".rtf", "text/rtf"},
    KnownType{".rtx", "text/richtext"},
    KnownType{".sgm", "text/x-sgml"},
    KnownType{".sgml", "text/x-sgml"},
    KnownType{".sh", "application/x-sh"},
    KnownType{".shar", "application/x-shar"},
    KnownType{".snd", "audio/basic"},
    KnownType{".so", "application/octet-stream"},
    KnownType{".src", "application/x-wais-source"},
    KnownType{".srt", "text/plain"},
    KnownType{".stl", "model/stl"},
    KnownType{".sv4cpio", "application/x-sv4cpio"},
    KnownType{".sv4crc", "application/x-sv4crc"},
    KnownType{".svg", "image/svg+xml"},
    KnownType{".swf", "application/x-shockwave-flash"},
    KnownType{".t", "application/x-troff"},
    KnownType{".t38", "image/t38"},
    KnownType{".tar", "application/x-tar"},
    KnownType{".tcl", "application/x-tcl"},
    KnownType{".tex", "application/x-tex"},
    KnownType{".texi", "application/x-texinfo"},
    KnownType{".texinfo", "application/x-texinfo"},
    KnownType{".tfx", "image/tiff-fx"},
    KnownType{".tif", "image/tiff"},
    KnownType{".tiff", "image/tiff"},
    KnownType{".tr", "application/x-troff"},
    KnownType{".trig", "application/trig"},
    KnownType{".tsv", "text/tab-separated-values"},
    KnownType{".ttf", "font/ttf"},
    KnownType{".txt", "text/plain"},
    KnownType{".ustar", "application/x-ustar"},
    KnownType{".vcf", "text/x-vcard"},
    KnownType{".vtt", "text/vtt"},
    KnownType{".wasm", "application/wasm"},
    KnownType{".wav", "audio/vnd.wave"},
    KnownType{".weba", "audio/webm"},
    KnownType{".webm", "video/webm"},
    KnownType{".webmanifest", "application/manifest+json"},
    KnownType{".webp", "image/webp"},
    KnownType{".wiz", "application/msword"},
    KnownType{".wmf", "image/wmf"},
    KnownType{".wmv", "video/x-ms-wmv"},
    KnownType{".woff", "font/woff"},
    KnownType{".woff2", "font/woff2"},
    KnownType{".wsdl", "application/xml"},
    KnownType{".xbm", "image/x-xbitmap"},
    KnownType{".xlb", "application/vnd.ms-excel"},
    KnownType{".xls", "application/vnd.ms-excel"},
    KnownType{".xlsx", "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet"},
    KnownType{".xml", "text/xml"},
    KnownType{".xpdl", "application/xml"},
    KnownType{".xpm", "image/x-xpixmap"},
    KnownType{".xsl", "application/xml"},
    KnownType{".xul", "text/xul"},
    KnownType{".xwd", "image/x-xwindowdump"},
    KnownType{".yaml", "application/yaml"},
    KnownType{".yml", "application/yaml"},
    KnownType{".zip", "application/zip"},
};

// The extension of the file at path, with its dot, or nothing if it has none.
// The dots a hidden file's name starts with do not start an extension.
string_view extension_of(string_view path) {
    const auto name = path.substr(path.rfind('/') + 1); // npos + 1 is 0
    const auto name_start = name.find_first_not_of('.');
    const auto last_dot = name.rfind('.');

    if (string_view::npos == last_dot || last_dot < name_start) {
        return {};
    }

    return name.substr(last_dot);
}

// Moves text past expected, if it starts with it.
bool skip(string_view& text, char expected) {
    if (text.empty() || text.front() != expected) {
        return false;
    }

    text.remove_prefix(1);
    return true;
}

// Moves text past the characters it starts with that are among characters.
// Whether there were any comes back.
bool skip_all(string_view& text, string_view characters) {
    const auto count = std::min(text.find_first_not_of(characters), text.size());

    text.remove_prefix(count);
    return count > 0;
}

// Moves text past the quoted string it starts with (RFC 9110 §5.6.4), of
// printable ASCII only. Whether it starts with one comes back.
bool skip_quoted_string(string_view& text) {
    if (!skip(text, '"')) {
        return false;
    }

    while (!skip(text, '"')) {
        // What follows a backslash is taken as it is, even a quote.
        (void)skip(text, '\\');

        if (text.empty() || text.front() < ' ' || text.front() > '~') {
            return false;
        }

        text.remove_prefix(1);
    }

    return true;
}

// Moves text past the parameter it starts with, "name=value". Whether it
// starts with one comes back.
bool skip_parameter(string_view& text) {
    return skip_all(text, Tokens::characters) && skip(text, '=')
           && (skip_all(text, Tokens::characters) || skip_quoted_string(text));
}

} // namespace

namespace http {

string MediaTypes::for_file(string_view path, const optional<string>& bundle_content_type) {
    if (bundle_content_type) {
        return *bundle_content_type;
    }

    const auto extension = Converter::lower_case(extension_of(path));
    const auto has_extension = [&extension](const KnownType& type) {
        return type.extension == extension;
    };
    const auto* const known = find_if(known_types.begin(), known_types.end(), has_extension);

    if (known == known_types.end()) {
        return string(octet_stream_content_type);
    }

    return string(known->media_type);
}

bool MediaTypes::is_media_type(string_view text) {
    if (!skip_all(text, Tokens::characters) || !skip(text, '/')
        || !skip_all(text, Tokens::characters)) {
        return false;
    }

    while (!text.empty()) {
        (void)skip_all(text, " ");

        if (!skip(text, ';')) {
            return false;
        }

        (void)skip_all(text, " ");

        // RFC 9110 §5.6.6 lets a parameter be left out after its ";".
        const auto left_out = text.empty() || ';' == text.front();

        if (!left_out && !skip_parameter(text)) {
            return false;
        }
    }

    return true;
}

} // namespace http
