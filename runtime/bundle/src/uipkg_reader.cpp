#include "hmi/bundle/uipkg_reader.hpp"

#include "hmi/bundle/bundle_integrity.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <set>
#include <utility>

namespace hmi::bundle {
namespace {

constexpr std::size_t kHeaderSize = 256U;
constexpr std::uint16_t kFormatMajor = 1U;
constexpr std::uint16_t kFormatMinor = 0U;
constexpr std::size_t kStreamBlockSize = 16U * 1024U;

std::uint16_t read_u16(const std::array<std::uint8_t, kHeaderSize>& data,
                       std::size_t offset) {
    return static_cast<std::uint16_t>(data[offset]) |
           static_cast<std::uint16_t>(static_cast<std::uint16_t>(data[offset + 1U]) << 8U);
}

std::uint32_t read_u32(const std::array<std::uint8_t, kHeaderSize>& data,
                       std::size_t offset) {
    return static_cast<std::uint32_t>(data[offset]) |
           (static_cast<std::uint32_t>(data[offset + 1U]) << 8U) |
           (static_cast<std::uint32_t>(data[offset + 2U]) << 16U) |
           (static_cast<std::uint32_t>(data[offset + 3U]) << 24U);
}

std::uint64_t read_u64(const std::array<std::uint8_t, kHeaderSize>& data,
                       std::size_t offset) {
    std::uint64_t value = 0;
    for (std::size_t index = 0; index < 8U; ++index) {
        value |= static_cast<std::uint64_t>(data[offset + index]) << (index * 8U);
    }
    return value;
}

bool checked_end(std::uint64_t offset,
                 std::uint64_t size,
                 std::uint64_t limit,
                 std::uint64_t& end) {
    if (offset > limit || size > limit - offset) {
        return false;
    }
    end = offset + size;
    return true;
}

struct Header {
    std::uint16_t format_major{0};
    std::uint16_t format_minor{0};
    std::uint16_t header_size{0};
    std::uint16_t flags{0};
    std::uint32_t total_size{0};
    std::uint32_t payload_offset{0};
    std::uint32_t payload_size{0};
    std::uint32_t manifest_offset{0};
    std::uint32_t manifest_size{0};
    std::uint32_t toc_offset{0};
    std::uint32_t toc_size{0};
    std::uint32_t runtime_abi_min{0};
    std::uint32_t runtime_abi_max{0};
    std::uint32_t customer_id{0};
    std::uint32_t chair_profile_id{0};
    std::uint32_t chair_revision_min{0};
    std::uint32_t chair_revision_max{0};
    std::uint32_t display_profile_id{0};
    std::uint32_t reserved0{0};
    std::uint64_t required_component_mask{0};
    std::uint64_t bundle_sequence{0};
    std::uint32_t payload_crc32{0};
    std::uint32_t header_crc32{0};
    std::array<std::uint8_t, 32> payload_sha256{};
    std::uint16_t signature_algorithm{0};
    std::uint16_t public_key_id{0};
    std::uint32_t signature_offset{0};
    std::uint32_t signature_size{0};
};

Header decode_header(const std::array<std::uint8_t, kHeaderSize>& bytes) {
    Header header;
    header.format_major = read_u16(bytes, 0x04U);
    header.format_minor = read_u16(bytes, 0x06U);
    header.header_size = read_u16(bytes, 0x08U);
    header.flags = read_u16(bytes, 0x0AU);
    header.total_size = read_u32(bytes, 0x0CU);
    header.payload_offset = read_u32(bytes, 0x10U);
    header.payload_size = read_u32(bytes, 0x14U);
    header.manifest_offset = read_u32(bytes, 0x18U);
    header.manifest_size = read_u32(bytes, 0x1CU);
    header.toc_offset = read_u32(bytes, 0x20U);
    header.toc_size = read_u32(bytes, 0x24U);
    header.runtime_abi_min = read_u32(bytes, 0x28U);
    header.runtime_abi_max = read_u32(bytes, 0x2CU);
    header.customer_id = read_u32(bytes, 0x30U);
    header.chair_profile_id = read_u32(bytes, 0x34U);
    header.chair_revision_min = read_u32(bytes, 0x38U);
    header.chair_revision_max = read_u32(bytes, 0x3CU);
    header.display_profile_id = read_u32(bytes, 0x40U);
    header.reserved0 = read_u32(bytes, 0x44U);
    header.required_component_mask = read_u64(bytes, 0x48U);
    header.bundle_sequence = read_u64(bytes, 0x50U);
    header.payload_crc32 = read_u32(bytes, 0x68U);
    header.header_crc32 = read_u32(bytes, 0x6CU);
    std::copy_n(bytes.begin() + 0x70, header.payload_sha256.size(),
                header.payload_sha256.begin());
    header.signature_algorithm = read_u16(bytes, 0x90U);
    header.public_key_id = read_u16(bytes, 0x92U);
    header.signature_offset = read_u32(bytes, 0x94U);
    header.signature_size = read_u32(bytes, 0x98U);
    return header;
}

struct JsonValue {
    enum class Type { Null, Boolean, Integer, String, Array, Object };

    Type type{Type::Null};
    bool boolean{false};
    std::int64_t integer{0};
    std::string string;
    std::vector<JsonValue> array;
    std::map<std::string, JsonValue> object;
};

class JsonParser {
public:
    JsonParser(const std::string& input, std::string& error)
        : input_(input), error_(error) {}

    bool parse(JsonValue& output) {
        if (!parse_value(output, 0U)) {
            return false;
        }
        skip_spaces();
        if (position_ != input_.size()) {
            return fail("trailing JSON data");
        }
        return true;
    }

private:
    bool parse_value(JsonValue& output, std::size_t depth) {
        if (depth > 32U) {
            return fail("JSON nesting exceeds 32 levels");
        }
        skip_spaces();
        if (position_ >= input_.size()) {
            return fail("unexpected end of JSON");
        }
        const char current = input_[position_];
        if (current == '{') {
            return parse_object(output, depth + 1U);
        }
        if (current == '[') {
            return parse_array(output, depth + 1U);
        }
        if (current == '"') {
            output.type = JsonValue::Type::String;
            return parse_string(output.string);
        }
        if (current == '-' || std::isdigit(static_cast<unsigned char>(current)) != 0) {
            output.type = JsonValue::Type::Integer;
            return parse_integer(output.integer);
        }
        if (consume_literal("true")) {
            output.type = JsonValue::Type::Boolean;
            output.boolean = true;
            return true;
        }
        if (consume_literal("false")) {
            output.type = JsonValue::Type::Boolean;
            output.boolean = false;
            return true;
        }
        if (consume_literal("null")) {
            output.type = JsonValue::Type::Null;
            return true;
        }
        return fail("unsupported JSON value");
    }

    bool parse_object(JsonValue& output, std::size_t depth) {
        output.type = JsonValue::Type::Object;
        ++position_;
        skip_spaces();
        if (consume('}')) {
            return true;
        }
        while (true) {
            std::string key;
            if (!parse_string(key)) {
                return false;
            }
            skip_spaces();
            if (!consume(':')) {
                return fail("JSON object requires ':'");
            }
            JsonValue value;
            if (!parse_value(value, depth)) {
                return false;
            }
            if (!output.object.emplace(std::move(key), std::move(value)).second) {
                return fail("duplicate JSON object key");
            }
            skip_spaces();
            if (consume('}')) {
                return true;
            }
            if (!consume(',')) {
                return fail("JSON object requires ',' or '}'");
            }
            skip_spaces();
        }
    }

    bool parse_array(JsonValue& output, std::size_t depth) {
        output.type = JsonValue::Type::Array;
        ++position_;
        skip_spaces();
        if (consume(']')) {
            return true;
        }
        while (true) {
            JsonValue value;
            if (!parse_value(value, depth)) {
                return false;
            }
            output.array.push_back(std::move(value));
            skip_spaces();
            if (consume(']')) {
                return true;
            }
            if (!consume(',')) {
                return fail("JSON array requires ',' or ']'");
            }
            skip_spaces();
        }
    }

    bool parse_string(std::string& output) {
        skip_spaces();
        if (!consume('"')) {
            return fail("JSON string expected");
        }
        while (position_ < input_.size()) {
            const unsigned char current = static_cast<unsigned char>(input_[position_++]);
            if (current == '"') {
                return true;
            }
            if (current < 0x20U) {
                return fail("control byte in JSON string");
            }
            if (current != '\\') {
                output.push_back(static_cast<char>(current));
                continue;
            }
            if (position_ >= input_.size()) {
                return fail("truncated JSON escape");
            }
            const char escaped = input_[position_++];
            switch (escaped) {
                case '"': output.push_back('"'); break;
                case '\\': output.push_back('\\'); break;
                case '/': output.push_back('/'); break;
                case 'b': output.push_back('\b'); break;
                case 'f': output.push_back('\f'); break;
                case 'n': output.push_back('\n'); break;
                case 'r': output.push_back('\r'); break;
                case 't': output.push_back('\t'); break;
                case 'u':
                    if (!parse_unicode_escape(output)) {
                        return false;
                    }
                    break;
                default: return fail("unsupported JSON escape");
            }
        }
        return fail("unterminated JSON string");
    }

    bool parse_unicode_escape(std::string& output) {
        if (position_ + 4U > input_.size()) {
            return fail("truncated JSON unicode escape");
        }
        std::uint32_t codepoint = 0;
        for (std::size_t index = 0; index < 4U; ++index) {
            const char digit = input_[position_++];
            codepoint <<= 4U;
            if (digit >= '0' && digit <= '9') {
                codepoint |= static_cast<std::uint32_t>(digit - '0');
            } else if (digit >= 'a' && digit <= 'f') {
                codepoint |= static_cast<std::uint32_t>(digit - 'a' + 10);
            } else if (digit >= 'A' && digit <= 'F') {
                codepoint |= static_cast<std::uint32_t>(digit - 'A' + 10);
            } else {
                return fail("invalid JSON unicode escape");
            }
        }
        if (codepoint >= 0xD800U && codepoint <= 0xDFFFU) {
            return fail("JSON surrogate escapes are not supported in Bundle v1 metadata");
        }
        if (codepoint <= 0x7FU) {
            output.push_back(static_cast<char>(codepoint));
        } else if (codepoint <= 0x7FFU) {
            output.push_back(static_cast<char>(0xC0U | (codepoint >> 6U)));
            output.push_back(static_cast<char>(0x80U | (codepoint & 0x3FU)));
        } else {
            output.push_back(static_cast<char>(0xE0U | (codepoint >> 12U)));
            output.push_back(static_cast<char>(0x80U | ((codepoint >> 6U) & 0x3FU)));
            output.push_back(static_cast<char>(0x80U | (codepoint & 0x3FU)));
        }
        return true;
    }

    bool parse_integer(std::int64_t& output) {
        const std::size_t begin = position_;
        if (input_[position_] == '-') {
            ++position_;
        }
        if (position_ >= input_.size() ||
            std::isdigit(static_cast<unsigned char>(input_[position_])) == 0) {
            return fail("invalid JSON integer");
        }
        if (input_[position_] == '0') {
            ++position_;
        } else {
            while (position_ < input_.size() &&
                   std::isdigit(static_cast<unsigned char>(input_[position_])) != 0) {
                ++position_;
            }
        }
        if (position_ < input_.size() &&
            (input_[position_] == '.' || input_[position_] == 'e' || input_[position_] == 'E')) {
            return fail("floating-point JSON numbers are not supported");
        }
        try {
            std::size_t parsed = 0;
            output = std::stoll(input_.substr(begin, position_ - begin), &parsed, 10);
            if (parsed != position_ - begin) {
                return fail("invalid JSON integer");
            }
        } catch (...) {
            return fail("JSON integer out of range");
        }
        return true;
    }

    bool consume_literal(const char* literal) {
        const std::size_t length = std::strlen(literal);
        if (input_.compare(position_, length, literal) == 0) {
            position_ += length;
            return true;
        }
        return false;
    }

    bool consume(char expected) {
        if (position_ < input_.size() && input_[position_] == expected) {
            ++position_;
            return true;
        }
        return false;
    }

    void skip_spaces() {
        while (position_ < input_.size() &&
               std::isspace(static_cast<unsigned char>(input_[position_])) != 0) {
            ++position_;
        }
    }

    bool fail(const std::string& message) {
        error_ = message + " at byte " + std::to_string(position_);
        return false;
    }

    const std::string& input_;
    std::string& error_;
    std::size_t position_{0};
};

const JsonValue* object_member(const JsonValue& value, const std::string& key) {
    if (value.type != JsonValue::Type::Object) {
        return nullptr;
    }
    const auto it = value.object.find(key);
    return it == value.object.end() ? nullptr : &it->second;
}

struct TocEntry {
    std::string id;
    std::string type;
    std::uint32_t offset{0};
    std::uint32_t size{0};
    std::array<std::uint8_t, 32> sha256{};
};

bool decode_hex_digest(const std::string& text, std::array<std::uint8_t, 32>& digest) {
    if (text.size() != 64U) {
        return false;
    }
    const auto nibble = [](char value) -> int {
        if (value >= '0' && value <= '9') return value - '0';
        if (value >= 'a' && value <= 'f') return value - 'a' + 10;
        return -1;
    };
    for (std::size_t index = 0; index < digest.size(); ++index) {
        const int high = nibble(text[index * 2U]);
        const int low = nibble(text[index * 2U + 1U]);
        if (high < 0 || low < 0) {
            return false;
        }
        digest[index] = static_cast<std::uint8_t>((high << 4) | low);
    }
    return true;
}

bool json_uint32(const JsonValue* value, std::uint32_t& output) {
    if (value == nullptr || value->type != JsonValue::Type::Integer || value->integer < 0 ||
        static_cast<std::uint64_t>(value->integer) >
            static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max())) {
        return false;
    }
    output = static_cast<std::uint32_t>(value->integer);
    return true;
}

bool parse_toc(const std::string& text, std::vector<TocEntry>& entries, std::string& error) {
    JsonValue root;
    JsonParser parser(text, error);
    if (!parser.parse(root) || root.type != JsonValue::Type::Object) {
        if (error.empty()) error = "TOC root must be an object";
        return false;
    }
    const auto* version = object_member(root, "version");
    const auto* values = object_member(root, "entries");
    if (version == nullptr || version->type != JsonValue::Type::Integer ||
        version->integer != 1) {
        error = "unsupported TOC version";
        return false;
    }
    if (values == nullptr || values->type != JsonValue::Type::Array) {
        error = "TOC entries must be an array";
        return false;
    }

    std::set<std::string> ids;
    for (const auto& value : values->array) {
        if (value.type != JsonValue::Type::Object) {
            error = "TOC entry must be an object";
            return false;
        }
        const auto* id = object_member(value, "id");
        const auto* type = object_member(value, "type");
        const auto* sha = object_member(value, "sha256");
        TocEntry entry;
        if (id == nullptr || id->type != JsonValue::Type::String || id->string.empty() ||
            type == nullptr || type->type != JsonValue::Type::String || type->string.empty() ||
            sha == nullptr || sha->type != JsonValue::Type::String ||
            !json_uint32(object_member(value, "offset"), entry.offset) ||
            !json_uint32(object_member(value, "size"), entry.size) ||
            !decode_hex_digest(sha->string, entry.sha256)) {
            error = "invalid TOC entry schema";
            return false;
        }
        entry.id = id->string;
        entry.type = type->string;
        if (!ids.insert(entry.id).second) {
            error = "duplicate TOC id: " + entry.id;
            return false;
        }
        entries.push_back(std::move(entry));
    }
    return true;
}

bool read_vector(IBundleReader& reader,
                 std::size_t offset,
                 std::size_t size,
                 std::vector<std::uint8_t>& output,
                 std::string& error) {
    output.assign(size, 0U);
    if (size != 0U && !reader.read(offset, output.data(), size)) {
        error = "bundle read failed";
        return false;
    }
    return true;
}

bool digest_region(IBundleReader& reader,
                   std::size_t offset,
                   std::size_t size,
                   std::uint32_t* crc_output,
                   std::array<std::uint8_t, 32>& sha_output,
                   std::string& error) {
    Crc32State crc;
    Sha256State sha;
    std::array<std::uint8_t, kStreamBlockSize> buffer{};
    std::size_t consumed = 0;
    while (consumed < size) {
        const auto chunk = std::min(buffer.size(), size - consumed);
        if (!reader.read(offset + consumed, buffer.data(), chunk)) {
            error = "streaming bundle read failed";
            return false;
        }
        if (crc_output != nullptr) {
            crc.update(buffer.data(), chunk);
        }
        sha.update(buffer.data(), chunk);
        consumed += chunk;
    }
    if (crc_output != nullptr) {
        *crc_output = crc.finish();
    }
    sha_output = sha.finish();
    return true;
}

bool validate_manifest(const std::string& text, const Header& header,
                       std::int64_t& manifest_ir_version, std::string& error) {
    JsonValue root;
    JsonParser parser(text, error);
    if (!parser.parse(root) || root.type != JsonValue::Type::Object) {
        if (error.empty()) error = "Manifest root must be an object";
        return false;
    }
    const auto* version = object_member(root, "manifest_version");
    const auto* security = object_member(root, "security");
    const auto* build = object_member(root, "build");
    if (version == nullptr || version->type != JsonValue::Type::Integer ||
        version->integer != 1) {
        error = "unsupported Manifest version";
        return false;
    }
    if (security == nullptr || security->type != JsonValue::Type::Object) {
        error = "Manifest security section is missing";
        return false;
    }
    const auto* executable = object_member(*security, "contains_executable_code");
    const auto* protocol = object_member(*security, "contains_protocol_mapping");
    if (executable == nullptr || executable->type != JsonValue::Type::Boolean ||
        executable->boolean || protocol == nullptr ||
        protocol->type != JsonValue::Type::Boolean || protocol->boolean) {
        error = "Manifest declares executable code or protocol mapping";
        return false;
    }
    const auto* ir_version = build == nullptr ? nullptr : object_member(*build, "ir_version");
    if (build == nullptr || build->type != JsonValue::Type::Object ||
        ir_version == nullptr || ir_version->type != JsonValue::Type::Integer ||
        (ir_version->integer != 1 && ir_version->integer != 2 &&
         ir_version->integer != 3 && ir_version->integer != 4)) {
        error = "Manifest UI IR version is unsupported";
        return false;
    }
    manifest_ir_version = ir_version->integer;

    const auto* customer = object_member(root, "customer");
    const auto* chair_profile = object_member(root, "chair_profile");
    const auto* display_profile = object_member(root, "display_profile");
    const auto* runtime_abi = object_member(root, "runtime_abi");
    std::uint32_t customer_id = 0;
    std::uint32_t chair_profile_id = 0;
    std::uint32_t chair_revision_min = 0;
    std::uint32_t chair_revision_max = 0;
    std::uint32_t display_profile_id = 0;
    std::uint32_t runtime_abi_min = 0;
    std::uint32_t runtime_abi_max = 0;
    if (customer == nullptr || customer->type != JsonValue::Type::Object ||
        chair_profile == nullptr || chair_profile->type != JsonValue::Type::Object ||
        display_profile == nullptr || display_profile->type != JsonValue::Type::Object ||
        runtime_abi == nullptr || runtime_abi->type != JsonValue::Type::Object ||
        !json_uint32(object_member(*customer, "id"), customer_id) ||
        !json_uint32(object_member(*chair_profile, "id"), chair_profile_id) ||
        !json_uint32(object_member(*chair_profile, "revision_min"), chair_revision_min) ||
        !json_uint32(object_member(*chair_profile, "revision_max"), chair_revision_max) ||
        !json_uint32(object_member(*display_profile, "id"), display_profile_id) ||
        !json_uint32(object_member(*runtime_abi, "min"), runtime_abi_min) ||
        !json_uint32(object_member(*runtime_abi, "max"), runtime_abi_max)) {
        error = "Manifest compatibility identity schema is invalid";
        return false;
    }
    if (manifest_ir_version == 2 && runtime_abi_min < 2U) {
        error = "UI IR v2 requires Runtime ABI minimum 2";
        return false;
    }
    if (manifest_ir_version == 3 && runtime_abi_min < 3U) {
        error = "UI IR v3 requires Runtime ABI minimum 3";
        return false;
    }
    if (manifest_ir_version == 4 && runtime_abi_min < 4U) {
        error = "UI IR v4 requires Runtime ABI minimum 4";
        return false;
    }
    if (customer_id != header.customer_id ||
        chair_profile_id != header.chair_profile_id ||
        chair_revision_min != header.chair_revision_min ||
        chair_revision_max != header.chair_revision_max ||
        display_profile_id != header.display_profile_id ||
        runtime_abi_min != header.runtime_abi_min ||
        runtime_abi_max != header.runtime_abi_max) {
        error = "Manifest compatibility identity differs from Header";
        return false;
    }
    return true;
}

bool supported_blob_type(const std::string& type) {
    return type == "manifest_json" || type == "ui_ir_v1" || type == "ui_ir_v2" ||
           type == "ui_ir_v3" || type == "ui_ir_v4" ||
           type == "text_utf8" || type == "binary_asset" ||
           type == "bitmap_font_v1";
}

}  // namespace

FileBundleReader::FileBundleReader(const std::string& path)
    : stream_(path, std::ios::binary) {
    if (!stream_) {
        open_error_ = "cannot open Bundle: " + path;
        return;
    }
    stream_.seekg(0, std::ios::end);
    const auto ending = stream_.tellg();
    if (ending < 0) {
        open_error_ = "cannot determine Bundle size: " + path;
        stream_.close();
        return;
    }
    if (static_cast<std::uint64_t>(ending) >
        static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
        open_error_ = "Bundle is too large for this host";
        stream_.close();
        return;
    }
    size_ = static_cast<std::size_t>(ending);
    stream_.seekg(0, std::ios::beg);
}

bool FileBundleReader::is_open() const {
    return stream_.is_open() && open_error_.empty();
}

bool FileBundleReader::read(std::size_t offset, void* output, std::size_t size) {
    if (!is_open() || output == nullptr || offset > size_ || size > size_ - offset) {
        return false;
    }
    stream_.clear();
    stream_.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    if (!stream_) {
        return false;
    }
    stream_.read(static_cast<char*>(output), static_cast<std::streamsize>(size));
    return stream_.good() || (stream_.eof() && static_cast<std::size_t>(stream_.gcount()) == size);
}

bool UiPackageLoader::validate_streaming(IBundleReader& reader,
                                         const RuntimeCompatibility& runtime,
                                         BundleSummary& summary,
                                         std::string& error) {
    LoadedBundle bundle;
    if (!load(reader, runtime, bundle, error)) {
        return false;
    }
    summary = bundle.summary;
    return true;
}

bool UiPackageLoader::load(IBundleReader& reader,
                           const RuntimeCompatibility& runtime,
                           LoadedBundle& bundle,
                           std::string& error) {
    bundle = {};
    if (reader.size() < kHeaderSize) {
        error = "Bundle is shorter than the 256-byte header";
        return false;
    }

    std::array<std::uint8_t, kHeaderSize> header_bytes{};
    if (!reader.read(0, header_bytes.data(), header_bytes.size())) {
        error = "cannot read Bundle header";
        return false;
    }
    if (!std::equal(header_bytes.begin(), header_bytes.begin() + 4, "UIPK")) {
        error = "bad Bundle magic";
        return false;
    }
    const Header header = decode_header(header_bytes);
    if (header.format_major != kFormatMajor || header.format_minor > kFormatMinor) {
        error = "unsupported Bundle format version";
        return false;
    }
    if (header.header_size != kHeaderSize || header.payload_offset != kHeaderSize) {
        error = "invalid Bundle v1 header or payload offset";
        return false;
    }
    if ((header.flags & static_cast<std::uint16_t>(~1U)) != 0U || header.reserved0 != 0U ||
        std::any_of(header_bytes.begin() + 0x9C, header_bytes.end(),
                    [](std::uint8_t value) { return value != 0U; })) {
        error = "reserved Bundle header fields are non-zero";
        return false;
    }
    if (header.total_size != reader.size()) {
        error = "Bundle total_size differs from reader size";
        return false;
    }
    if (runtime.ui_bundle_max > 0U && header.total_size > runtime.ui_bundle_max) {
        error = "Bundle exceeds configured UI_BUNDLE_MAX";
        return false;
    }

    auto header_for_crc = header_bytes;
    std::fill(header_for_crc.begin() + 0x6C, header_for_crc.begin() + 0x70, 0U);
    if (crc32(header_for_crc.data(), header_for_crc.size()) != header.header_crc32) {
        error = "Bundle header CRC32 mismatch";
        return false;
    }

    std::uint64_t payload_end = 0;
    std::uint64_t manifest_end = 0;
    std::uint64_t toc_end = 0;
    if (!checked_end(header.payload_offset, header.payload_size, header.total_size, payload_end) ||
        !checked_end(header.manifest_offset, header.manifest_size, payload_end, manifest_end) ||
        !checked_end(header.toc_offset, header.toc_size, payload_end, toc_end) ||
        header.manifest_offset < header.payload_offset ||
        header.toc_offset < header.payload_offset) {
        error = "Bundle payload, Manifest or TOC bounds are invalid";
        return false;
    }

    if (runtime.runtime_abi < header.runtime_abi_min ||
        runtime.runtime_abi > header.runtime_abi_max) {
        error = "Runtime ABI is incompatible with Bundle";
        return false;
    }
    if (runtime.customer_id != header.customer_id ||
        runtime.chair_profile_id != header.chair_profile_id ||
        runtime.display_profile_id != header.display_profile_id ||
        runtime.chair_profile_revision < header.chair_revision_min ||
        runtime.chair_profile_revision > header.chair_revision_max) {
        error = "Bundle identity or Chair Profile compatibility mismatch";
        return false;
    }
    if ((header.required_component_mask & ~runtime.component_mask) != 0U) {
        error = "Runtime is missing required UI components";
        return false;
    }
    if (header.bundle_sequence < runtime.minimum_bundle_sequence) {
        error = "Bundle sequence is below the permitted minimum";
        return false;
    }

    std::uint32_t payload_crc = 0;
    std::array<std::uint8_t, 32> payload_sha{};
    if (!digest_region(reader, header.payload_offset, header.payload_size,
                       &payload_crc, payload_sha, error)) {
        return false;
    }
    if (payload_crc != header.payload_crc32) {
        error = "Bundle payload CRC32 mismatch";
        return false;
    }
    if (payload_sha != header.payload_sha256) {
        error = "Bundle payload SHA256 mismatch";
        return false;
    }

    const bool signed_bundle = (header.flags & 1U) != 0U;
    bool signature_verified = false;
    if (!signed_bundle) {
        if (header.signature_algorithm != 0U || header.public_key_id != 0U ||
            header.signature_offset != 0U || header.signature_size != 0U) {
            error = "unsigned Bundle contains signature metadata";
            return false;
        }
        if (!runtime.allow_unsigned_development) {
            error = "unsigned development Bundle is disabled";
            return false;
        }
    } else {
        std::uint64_t signature_end = 0;
        if (header.signature_algorithm != 1U || header.signature_size != 64U ||
            header.signature_offset < payload_end ||
            !checked_end(header.signature_offset, header.signature_size,
                         header.total_size, signature_end) ||
            signature_end != header.total_size) {
            error = "signed Bundle has invalid Ed25519 metadata";
            return false;
        }
        if (signature_verifier_ == nullptr) {
            error = "signed Bundle requires a configured Ed25519 verifier";
            return false;
        }
        std::vector<std::uint8_t> signature;
        if (!read_vector(reader, header.signature_offset, header.signature_size,
                         signature, error) ||
            !signature_verifier_->verify_ed25519(header.public_key_id, header_bytes,
                                                 header.payload_sha256, signature, error)) {
            if (error.empty()) error = "Bundle signature verification failed";
            return false;
        }
        signature_verified = true;
    }

    std::vector<std::uint8_t> toc_bytes;
    if (!read_vector(reader, header.toc_offset, header.toc_size, toc_bytes, error)) {
        return false;
    }
    const std::string toc_text(toc_bytes.begin(), toc_bytes.end());
    std::vector<TocEntry> entries;
    if (!parse_toc(toc_text, entries, error)) {
        error = "invalid Bundle TOC: " + error;
        return false;
    }

    const std::uint32_t data_limit = header.toc_offset - header.payload_offset;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> ranges;
    const TocEntry* manifest_entry = nullptr;
    const TocEntry* ui_ir_entry = nullptr;
    for (const auto& entry : entries) {
        std::uint64_t entry_end = 0;
        if (!supported_blob_type(entry.type)) {
            error = "unsupported Bundle blob type: " + entry.type;
            return false;
        }
        if (!checked_end(entry.offset, entry.size, data_limit, entry_end)) {
            error = "TOC entry exceeds data region: " + entry.id;
            return false;
        }
        ranges.emplace_back(entry.offset, static_cast<std::uint32_t>(entry_end));
        if (entry.id == "manifest") manifest_entry = &entry;
        if (entry.id == "ui_ir") ui_ir_entry = &entry;

        std::array<std::uint8_t, 32> actual_sha{};
        if (!digest_region(reader, header.payload_offset + entry.offset, entry.size,
                           nullptr, actual_sha, error)) {
            return false;
        }
        if (actual_sha != entry.sha256) {
            error = "TOC SHA256 mismatch for: " + entry.id;
            return false;
        }
        if (entry.type == "text_utf8" || entry.type == "binary_asset" ||
            entry.type == "bitmap_font_v1") {
            BundleResourceDescriptor resource;
            resource.id = entry.id;
            if (entry.type == "text_utf8") {
                resource.type = BundleResourceType::TextUtf8;
            } else if (entry.type == "bitmap_font_v1") {
                resource.type = BundleResourceType::BitmapFontV1;
            } else {
                resource.type = BundleResourceType::BinaryAsset;
            }
            resource.bundle_offset = header.payload_offset + entry.offset;
            resource.size = entry.size;
            resource.sha256 = entry.sha256;
            bundle.resources.push_back(std::move(resource));
        }
    }
    std::sort(ranges.begin(), ranges.end());
    for (std::size_t index = 1; index < ranges.size(); ++index) {
        if (ranges[index].first < ranges[index - 1U].second) {
            error = "Bundle TOC entries overlap";
            return false;
        }
    }
    if (manifest_entry == nullptr || manifest_entry->type != "manifest_json" ||
        ui_ir_entry == nullptr ||
        (ui_ir_entry->type != "ui_ir_v1" && ui_ir_entry->type != "ui_ir_v2" &&
         ui_ir_entry->type != "ui_ir_v3" && ui_ir_entry->type != "ui_ir_v4")) {
        error = "Bundle must contain manifest and ui_ir entries";
        return false;
    }
    if (header.payload_offset + manifest_entry->offset != header.manifest_offset ||
        manifest_entry->size != header.manifest_size) {
        error = "Manifest TOC entry differs from Header";
        return false;
    }

    std::vector<std::uint8_t> manifest_bytes;
    if (!read_vector(reader, header.manifest_offset, header.manifest_size,
                     manifest_bytes, error)) {
        return false;
    }
    bundle.manifest_json.assign(manifest_bytes.begin(), manifest_bytes.end());
    std::int64_t manifest_ir_version = 0;
    if (!validate_manifest(bundle.manifest_json, header, manifest_ir_version, error)) {
        error = "invalid Bundle Manifest: " + error;
        return false;
    }
    const auto expected_ir_type = manifest_ir_version == 1 ? "ui_ir_v1" :
                                  (manifest_ir_version == 2 ? "ui_ir_v2" :
                                   (manifest_ir_version == 3 ? "ui_ir_v3" : "ui_ir_v4"));
    if (ui_ir_entry->type != expected_ir_type) {
        error = "Bundle UI IR blob type differs from Manifest";
        return false;
    }
    if (!read_vector(reader, header.payload_offset + ui_ir_entry->offset,
                     ui_ir_entry->size, bundle.ui_ir, error)) {
        return false;
    }

    bundle.summary.sequence = header.bundle_sequence;
    bundle.summary.payload_size = header.payload_size;
    bundle.summary.customer_id = header.customer_id;
    bundle.summary.chair_profile_id = header.chair_profile_id;
    bundle.summary.display_profile_id = header.display_profile_id;
    bundle.summary.signature_verified = signature_verified;
    bundle.summary.development_unsigned = !signed_bundle;
    return true;
}

}  // namespace hmi::bundle
