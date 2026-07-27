#pragma once

#include "hmi/bundle/bundle_loader.hpp"
#include "hmi/bundle/bundle_resource_store.hpp"

#include <array>
#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

namespace hmi::bundle {

class FileBundleReader final : public IBundleReader {
public:
    explicit FileBundleReader(const std::string& path);

    bool is_open() const;
    const std::string& open_error() const { return open_error_; }
    bool read(std::size_t offset, void* output, std::size_t size) override;
    std::size_t size() const override { return size_; }

private:
    std::ifstream stream_;
    std::size_t size_{0};
    std::string open_error_;
};

class IBundleSignatureVerifier {
public:
    virtual ~IBundleSignatureVerifier() = default;
    virtual bool verify_ed25519(
        std::uint16_t public_key_id,
        const std::array<std::uint8_t, 256>& header,
        const std::array<std::uint8_t, 32>& payload_sha256,
        const std::vector<std::uint8_t>& signature,
        std::string& error) const = 0;
};

struct LoadedBundle {
    BundleSummary summary;
    std::string manifest_json;
    std::vector<std::uint8_t> ui_ir;
    std::vector<BundleResourceDescriptor> resources;
};

class UiPackageLoader final : public IBundleLoader {
public:
    explicit UiPackageLoader(const IBundleSignatureVerifier* signature_verifier = nullptr)
        : signature_verifier_(signature_verifier) {}

    bool validate_streaming(IBundleReader& reader,
                            const RuntimeCompatibility& runtime,
                            BundleSummary& summary,
                            std::string& error) override;

    bool load(IBundleReader& reader,
              const RuntimeCompatibility& runtime,
              LoadedBundle& bundle,
              std::string& error);

private:
    const IBundleSignatureVerifier* signature_verifier_{nullptr};
};

}  // namespace hmi::bundle
