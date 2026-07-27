#include "hmi/bundle/bundle_resource_store.hpp"

#include "hmi/bundle/bundle_integrity.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace hmi::bundle {
namespace {

constexpr std::size_t kDigestBlockSize = 16U * 1024U;

bool valid_utf8(const std::string& text) {
    std::size_t index = 0;
    while (index < text.size()) {
        const auto first = static_cast<std::uint8_t>(text[index]);
        if (first <= 0x7FU) {
            ++index;
            continue;
        }

        std::size_t continuation_count = 0;
        std::uint32_t code_point = 0;
        if (first >= 0xC2U && first <= 0xDFU) {
            continuation_count = 1U;
            code_point = first & 0x1FU;
        } else if (first >= 0xE0U && first <= 0xEFU) {
            continuation_count = 2U;
            code_point = first & 0x0FU;
        } else if (first >= 0xF0U && first <= 0xF4U) {
            continuation_count = 3U;
            code_point = first & 0x07U;
        } else {
            return false;
        }
        if (continuation_count > text.size() - index - 1U) {
            return false;
        }
        for (std::size_t offset = 1U; offset <= continuation_count; ++offset) {
            const auto byte = static_cast<std::uint8_t>(text[index + offset]);
            if ((byte & 0xC0U) != 0x80U) {
                return false;
            }
            code_point = (code_point << 6U) | (byte & 0x3FU);
        }
        if ((continuation_count == 2U && code_point < 0x800U) ||
            (continuation_count == 3U && code_point < 0x10000U) ||
            (code_point >= 0xD800U && code_point <= 0xDFFFU) ||
            code_point > 0x10FFFFU) {
            return false;
        }
        index += continuation_count + 1U;
    }
    return true;
}

}  // namespace

BundleResourceStore::BundleResourceStore(
    IBundleReader& reader,
    std::vector<BundleResourceDescriptor> resources)
    : reader_(reader), resources_(std::move(resources)) {}

bool BundleResourceStore::contains(const std::string& resource_id) const {
    return find(resource_id) != nullptr;
}

std::optional<BundleResourceType> BundleResourceStore::type_of(
    const std::string& resource_id) const {
    const auto* resource = find(resource_id);
    return resource == nullptr ? std::nullopt
                               : std::optional<BundleResourceType>{resource->type};
}

std::optional<std::size_t> BundleResourceStore::size_of(
    const std::string& resource_id) const {
    const auto* resource = find(resource_id);
    return resource == nullptr ? std::nullopt
                               : std::optional<std::size_t>{resource->size};
}

bool BundleResourceStore::read_chunk(const std::string& resource_id,
                                     std::size_t resource_offset,
                                     void* output,
                                     std::size_t size,
                                     std::string& error) const {
    const auto* resource = find(resource_id);
    if (resource == nullptr) {
        error = "unknown Bundle resource: " + resource_id;
        return false;
    }
    if ((output == nullptr && size != 0U) || resource_offset > resource->size ||
        size > resource->size - resource_offset) {
        error = "Bundle resource read is outside resource bounds: " + resource_id;
        return false;
    }
    if (size != 0U &&
        !reader_.read(resource->bundle_offset + resource_offset, output, size)) {
        error = "Bundle resource read failed: " + resource_id;
        return false;
    }
    return true;
}

bool BundleResourceStore::verify(const std::string& resource_id, std::string& error) const {
    const auto* resource = find(resource_id);
    if (resource == nullptr) {
        error = "unknown Bundle resource: " + resource_id;
        return false;
    }

    Sha256State digest;
    std::array<std::uint8_t, kDigestBlockSize> buffer{};
    std::size_t consumed = 0;
    while (consumed < resource->size) {
        const auto chunk = std::min(buffer.size(), resource->size - consumed);
        if (!reader_.read(resource->bundle_offset + consumed, buffer.data(), chunk)) {
            error = "Bundle resource verification read failed: " + resource_id;
            return false;
        }
        digest.update(buffer.data(), chunk);
        consumed += chunk;
    }
    if (digest.finish() != resource->sha256) {
        error = "Bundle resource SHA256 mismatch: " + resource_id;
        return false;
    }
    return true;
}

bool BundleResourceStore::read_text(const std::string& resource_id,
                                    std::size_t maximum_size,
                                    std::string& output,
                                    std::string& error) const {
    output.clear();
    const auto* resource = find(resource_id);
    if (resource == nullptr) {
        error = "unknown Bundle resource: " + resource_id;
        return false;
    }
    if (resource->type != BundleResourceType::TextUtf8) {
        error = "Bundle resource is not text_utf8: " + resource_id;
        return false;
    }
    if (resource->size > maximum_size) {
        error = "Bundle text resource exceeds caller budget: " + resource_id;
        return false;
    }
    if (!verify(resource_id, error)) {
        return false;
    }

    output.assign(resource->size, '\0');
    if (resource->size != 0U &&
        !reader_.read(resource->bundle_offset, output.data(), resource->size)) {
        output.clear();
        error = "Bundle text resource read failed: " + resource_id;
        return false;
    }
    if (output.find('\0') != std::string::npos || !valid_utf8(output)) {
        output.clear();
        error = "Bundle text resource is not valid NUL-free UTF-8: " + resource_id;
        return false;
    }
    return true;
}

const BundleResourceDescriptor* BundleResourceStore::find(
    const std::string& resource_id) const {
    const auto it = std::find_if(resources_.begin(), resources_.end(),
                                 [&](const auto& resource) {
                                     return resource.id == resource_id;
                                 });
    return it == resources_.end() ? nullptr : &*it;
}

}  // namespace hmi::bundle
