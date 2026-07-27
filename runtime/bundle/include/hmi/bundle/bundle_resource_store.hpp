#pragma once

#include "hmi/bundle/bundle_loader.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace hmi::bundle {

enum class BundleResourceType {
    TextUtf8,
    BinaryAsset,
    BitmapFontV1,
};

struct BundleResourceDescriptor {
    std::string id;
    BundleResourceType type{BundleResourceType::BinaryAsset};
    std::size_t bundle_offset{0};
    std::size_t size{0};
    std::array<std::uint8_t, 32> sha256{};
};

// 资源只能通过语义 ID 访问；页面不会获得 Bundle offset、文件路径或 IBundleReader。
class BundleResourceStore {
public:
    BundleResourceStore(IBundleReader& reader,
                        std::vector<BundleResourceDescriptor> resources);

    std::size_t resource_count() const { return resources_.size(); }
    bool contains(const std::string& resource_id) const;
    std::optional<BundleResourceType> type_of(const std::string& resource_id) const;
    std::optional<std::size_t> size_of(const std::string& resource_id) const;

    // 大资源按块读取，避免要求 Runtime 将全部资源装入 RAM。
    bool read_chunk(const std::string& resource_id,
                    std::size_t resource_offset,
                    void* output,
                    std::size_t size,
                    std::string& error) const;

    // 关键资源可按需重新计算摘要，以检测加载后的静默损坏。
    bool verify(const std::string& resource_id, std::string& error) const;

    // 文案必须是 text_utf8、大小不超过调用方预算、UTF-8 合法且不含 NUL。
    bool read_text(const std::string& resource_id,
                   std::size_t maximum_size,
                   std::string& output,
                   std::string& error) const;

private:
    const BundleResourceDescriptor* find(const std::string& resource_id) const;

    IBundleReader& reader_;
    std::vector<BundleResourceDescriptor> resources_;
};

}  // namespace hmi::bundle
