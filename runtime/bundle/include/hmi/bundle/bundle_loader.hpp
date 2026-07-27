#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace hmi::bundle {

struct RuntimeCompatibility {
    std::uint32_t runtime_abi{0};
    std::uint32_t customer_id{0};
    std::uint32_t chair_profile_id{0};
    std::uint32_t chair_profile_revision{0};
    std::uint32_t display_profile_id{0};
    std::uint64_t component_mask{0};
    std::size_t ui_bundle_max{0};
    std::uint64_t minimum_bundle_sequence{0};
    bool allow_unsigned_development{false};
};

struct BundleSummary {
    std::uint64_t sequence{0};
    std::uint32_t payload_size{0};
    std::uint32_t customer_id{0};
    std::uint32_t chair_profile_id{0};
    std::uint32_t display_profile_id{0};
    bool signature_verified{false};
    bool development_unsigned{false};
};

class IBundleReader {
public:
    virtual ~IBundleReader() = default;
    virtual bool read(std::size_t offset, void* output, std::size_t size) = 0;
    virtual std::size_t size() const = 0;
};

class IBundleLoader {
public:
    virtual ~IBundleLoader() = default;
    virtual bool validate_streaming(IBundleReader& reader,
                                    const RuntimeCompatibility& runtime,
                                    BundleSummary& summary,
                                    std::string& error) = 0;
};

}  // namespace hmi::bundle
