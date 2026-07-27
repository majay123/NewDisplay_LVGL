#include "hmi/bundle/bundle_integrity.hpp"
#include "hmi/bundle/bundle_resource_store.hpp"
#include "hmi/bundle/uipkg_reader.hpp"
#include "hmi/ui_ir/ui_ir_loader.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr std::size_t kHeaderSize = 256U;

class MemoryBundleReader final : public hmi::bundle::IBundleReader {
public:
    explicit MemoryBundleReader(const std::vector<std::uint8_t>& bytes) : bytes_(bytes) {}

    bool read(std::size_t offset, void* output, std::size_t size) override {
        if (output == nullptr || offset > bytes_.size() || size > bytes_.size() - offset) {
            return false;
        }
        if (size != 0U) {
            std::memcpy(output, bytes_.data() + offset, size);
        }
        return true;
    }

    std::size_t size() const override { return bytes_.size(); }

private:
    const std::vector<std::uint8_t>& bytes_;
};

struct TestState {
    int checks{0};
    int failures{0};

    void expect(bool condition, const std::string& message) {
        ++checks;
        if (!condition) {
            ++failures;
            std::cerr << "[FAIL] " << message << '\n';
        }
    }
};

std::vector<std::uint8_t> read_file(const std::string& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw std::runtime_error("cannot open fixture: " + path);
    }
    input.seekg(0, std::ios::end);
    const auto ending = input.tellg();
    if (ending < 0) {
        throw std::runtime_error("cannot determine fixture size: " + path);
    }
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(ending));
    input.seekg(0, std::ios::beg);
    if (!bytes.empty()) {
        input.read(reinterpret_cast<char*>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
    }
    if (!input && !input.eof()) {
        throw std::runtime_error("cannot read fixture: " + path);
    }
    return bytes;
}

std::uint32_t read_u32(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
    return static_cast<std::uint32_t>(bytes.at(offset)) |
           (static_cast<std::uint32_t>(bytes.at(offset + 1U)) << 8U) |
           (static_cast<std::uint32_t>(bytes.at(offset + 2U)) << 16U) |
           (static_cast<std::uint32_t>(bytes.at(offset + 3U)) << 24U);
}

void write_u16(std::vector<std::uint8_t>& bytes, std::size_t offset, std::uint16_t value) {
    bytes.at(offset) = static_cast<std::uint8_t>(value & 0xFFU);
    bytes.at(offset + 1U) = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
}

void write_u32(std::vector<std::uint8_t>& bytes, std::size_t offset, std::uint32_t value) {
    for (std::size_t index = 0; index < 4U; ++index) {
        bytes.at(offset + index) =
            static_cast<std::uint8_t>((value >> (index * 8U)) & 0xFFU);
    }
}

void refresh_header_crc(std::vector<std::uint8_t>& bytes) {
    std::fill(bytes.begin() + 0x6C, bytes.begin() + 0x70, 0U);
    write_u32(bytes, 0x6C, hmi::bundle::crc32(bytes.data(), kHeaderSize));
}


std::string hex_digest(const std::array<std::uint8_t, 32>& digest) {
    std::ostringstream output;
    output << std::hex << std::setfill('0');
    for (const auto byte : digest) {
        output << std::setw(2) << static_cast<unsigned int>(byte);
    }
    return output.str();
}

void refresh_payload_integrity(std::vector<std::uint8_t>& bytes) {
    const auto payload_offset = static_cast<std::size_t>(read_u32(bytes, 0x10));
    const auto payload_size = static_cast<std::size_t>(read_u32(bytes, 0x14));
    const auto payload_crc = hmi::bundle::crc32(bytes.data() + payload_offset, payload_size);
    const auto payload_sha = hmi::bundle::sha256(bytes.data() + payload_offset, payload_size);
    write_u32(bytes, 0x68, payload_crc);
    std::copy(payload_sha.begin(), payload_sha.end(), bytes.begin() + 0x70);
    refresh_header_crc(bytes);
}

hmi::bundle::RuntimeCompatibility compatible_runtime() {
    hmi::bundle::RuntimeCompatibility runtime;
    runtime.runtime_abi = 4;
    runtime.customer_id = 1145394737U;
    runtime.chair_profile_id = 1297040203U;
    runtime.chair_profile_revision = 1;
    runtime.display_profile_id = 1024600U;
    runtime.component_mask = std::numeric_limits<std::uint64_t>::max();
    runtime.ui_bundle_max = 4U * 1024U * 1024U;
    runtime.allow_unsigned_development = true;
    return runtime;
}

bool load_bundle(const std::vector<std::uint8_t>& bytes,
                 const hmi::bundle::RuntimeCompatibility& runtime,
                 hmi::bundle::LoadedBundle& loaded,
                 std::string& error) {
    MemoryBundleReader reader(bytes);
    hmi::bundle::UiPackageLoader loader;
    return loader.load(reader, runtime, loaded, error);
}

void expect_load_failure(TestState& state,
                         const std::vector<std::uint8_t>& bytes,
                         const hmi::bundle::RuntimeCompatibility& runtime,
                         const std::string& expected_error) {
    hmi::bundle::LoadedBundle loaded;
    std::string error;
    const bool result = load_bundle(bytes, runtime, loaded, error);
    state.expect(!result, "Bundle mutation should be rejected: " + expected_error);
    state.expect(error.find(expected_error) != std::string::npos,
                 "expected error containing '" + expected_error + "', got '" + error + "'");
}

std::vector<std::uint8_t> bytes_of(const std::string& text) {
    return {text.begin(), text.end()};
}

void expect_ir_failure(TestState& state,
                       const std::string& text,
                       const std::string& expected_error) {
    hmi::ui_ir::UiDocument document;
    hmi::ui_ir::UiIrLoader loader;
    std::string error;
    const auto bytes = bytes_of(text);
    const bool result = loader.load(bytes, document, error);
    state.expect(!result, "malformed UI IR should be rejected: " + expected_error);
    state.expect(error.find(expected_error) != std::string::npos,
                 "expected UI IR error containing '" + expected_error + "', got '" + error + "'");
}

void test_integrity_vectors(TestState& state) {
    const std::string crc_input = "123456789";
    state.expect(hmi::bundle::crc32(
                     reinterpret_cast<const std::uint8_t*>(crc_input.data()), crc_input.size()) ==
                     0xCBF43926U,
                 "CRC32 standard vector");

    const std::string sha_input = "abc";
    const std::array<std::uint8_t, 32> expected = {
        0xBA, 0x78, 0x16, 0xBF, 0x8F, 0x01, 0xCF, 0xEA,
        0x41, 0x41, 0x40, 0xDE, 0x5D, 0xAE, 0x22, 0x23,
        0xB0, 0x03, 0x61, 0xA3, 0x96, 0x17, 0x7A, 0x9C,
        0xB4, 0x10, 0xFF, 0x61, 0xF2, 0x00, 0x15, 0xAD,
    };
    state.expect(hmi::bundle::sha256(
                     reinterpret_cast<const std::uint8_t*>(sha_input.data()), sha_input.size()) ==
                     expected,
                 "SHA-256 standard vector");
}

void test_valid_bundle(TestState& state, const std::vector<std::uint8_t>& fixture) {
    MemoryBundleReader reader(fixture);
    hmi::bundle::UiPackageLoader bundle_loader;
    hmi::bundle::LoadedBundle loaded;
    std::string error;
    state.expect(bundle_loader.load(reader, compatible_runtime(), loaded, error),
                 "valid development Bundle loads: " + error);
    state.expect(loaded.summary.sequence == 1U, "Bundle sequence is decoded");
    state.expect(loaded.summary.development_unsigned, "Bundle is marked development unsigned");
    state.expect(!loaded.summary.signature_verified, "unsigned Bundle is not signature verified");
    state.expect(!loaded.manifest_json.empty(), "Manifest is extracted");
    state.expect(!loaded.ui_ir.empty(), "UI IR is extracted");
    state.expect(loaded.resources.size() == 6U, "six semantic resources are indexed");

    hmi::ui_ir::UiDocument document;
    hmi::ui_ir::UiIrLoader ir_loader;
    error.clear();
    state.expect(ir_loader.load(loaded.ui_ir, document, error),
                 "extracted UI IR parses: " + error);
    state.expect(document.ir_version == 4U, "fixture uses UI IR v4");
    state.expect(document.font_resource_id == "font.ui.primary",
                 "UI IR v4 primary bitmap font is decoded");
    state.expect(document.visual_theme.has_value(), "UI IR v4 theme is decoded");
    state.expect(document.visual_theme.has_value() &&
                     document.visual_theme->background.red == 0x12U &&
                     document.visual_theme->primary.green == 0xBEU &&
                     document.visual_theme->error.blue == 0x4DU,
                 "UI IR v4 theme channels preserve author colors");
    state.expect(document.entry_page_id == "home", "first PAGE is the entry page");
    state.expect(document.pages.size() == 2U, "fixture contains two pages");
    state.expect(document.pages.size() >= 2U && document.pages[0].id == "home" &&
                     document.pages[0].title_resource_id == "text.app.title.en" &&
                     document.pages[0].widgets.size() == 3U &&
                     document.pages[0].widgets[0].layout ==
                         hmi::ui_ir::UiNormalizedRect{4U, 20U, 28U, 64U} &&
                     document.pages[0].widgets[0].label_resource_id ==
                         "text.control.power.en" &&
                     document.pages[0].resource_ids == std::vector<std::string>{
                         "font.ui.primary", "text.app.title.en", "text.control.power.en",
                         "text.control.intensity.en", "text.control.backrest.en"},
                 "home page contains font, title, labels and authored layouts");
    state.expect(document.pages.size() >= 2U && document.pages[1].id == "status" &&
                     document.pages[1].widgets.size() == 1U &&
                     document.pages[1].widgets[0].label_resource_id ==
                         "text.control.power.en" &&
                     document.pages[1].resource_ids == std::vector<std::string>{
                         "font.ui.primary", "text.status.title.en", "text.control.power.en"},
                 "status page contains font, title and label resources");

    hmi::bundle::BundleResourceStore resources(reader, loaded.resources);
    state.expect(resources.resource_count() == 6U, "resource store exposes six semantic IDs");
    state.expect(resources.contains("font.ui.primary"), "primary font resource exists");
    state.expect(resources.contains("text.app.title.en"), "home title resource exists");
    state.expect(!resources.contains("text.unknown"), "unknown resource is absent");
    state.expect(resources.type_of("font.ui.primary") ==
                     hmi::bundle::BundleResourceType::BitmapFontV1,
                 "primary font is bitmap_font_v1");
    state.expect(resources.type_of("text.app.title.en") ==
                     hmi::bundle::BundleResourceType::TextUtf8,
                 "home title is text_utf8");
    state.expect(resources.size_of("text.app.title.en") == 13U,
                 "home title byte size is exposed without Bundle offset");
    state.expect(resources.size_of("font.ui.primary").value_or(0U) >= 20U,
                 "bitmap font includes a structural header");
    state.expect(!resources.type_of("text.unknown").has_value(),
                 "unknown resource has no type");
    state.expect(!resources.size_of("text.unknown").has_value(),
                 "unknown resource has no size");

    std::string text;
    error.clear();
    state.expect(resources.read_text("text.app.title.en", 64U, text, error),
                 "home title text loads: " + error);
    state.expect(text == "CHAIR CONTROL", "home title UTF-8 content matches");

    std::array<std::uint8_t, 20> font_header{};
    error.clear();
    state.expect(resources.read_chunk("font.ui.primary", 0U, font_header.data(),
                                      font_header.size(), error),
                 "bitmap font header can be read through semantic resource API: " + error);
    constexpr std::array<std::uint8_t, 8> expected_font_magic{
        'H', 'M', 'I', 'B', 'M', 'F', '1', 0,
    };
    state.expect(std::equal(font_header.begin(), font_header.begin() + 8,
                            expected_font_magic.begin()),
                 "bitmap font magic is preserved in Bundle payload");
    state.expect(font_header[8] == 20U && font_header[9] == 0U &&
                     font_header[10] == 8U && font_header[11] == 0U &&
                     font_header[12] == 8U && font_header[13] == 0U,
                 "bitmap font header exposes v1 header and fixed 8x8 cell");

    const auto title_descriptor = std::find_if(
        loaded.resources.begin(), loaded.resources.end(), [](const auto& resource) {
            return resource.id == "text.app.title.en";
        });
    state.expect(title_descriptor != loaded.resources.end(),
                 "home title descriptor is indexed by semantic id");
    std::array<std::uint8_t, 8> chunk{};
    error.clear();
    state.expect(resources.read_chunk("text.app.title.en", 0U, chunk.data(), chunk.size(),
                                      error),
                 "resource can be read in bounded chunks: " + error);
    state.expect(title_descriptor != loaded.resources.end() &&
                     std::equal(chunk.begin(), chunk.end(),
                                fixture.begin() + static_cast<std::ptrdiff_t>(
                                    title_descriptor->bundle_offset)),
                 "chunk reader returns bytes from the indexed semantic resource");

    error.clear();
    state.expect(!resources.read_chunk("text.app.title.en", 13U, chunk.data(), 1U, error),
                 "out-of-bounds resource chunk is rejected");
    state.expect(error.find("outside resource bounds") != std::string::npos,
                 "out-of-bounds resource error reports the cause");
    error.clear();
    state.expect(!resources.read_text("text.app.title.en", 12U, text, error),
                 "text larger than caller budget is rejected");
    state.expect(error.find("exceeds caller budget") != std::string::npos,
                 "text budget error reports the cause");
    error.clear();
    state.expect(!resources.verify("text.unknown", error), "unknown resource verification fails");
    state.expect(error.find("unknown Bundle resource") != std::string::npos,
                 "unknown resource verification reports the cause");
}

void test_resource_store_rejections(TestState& state,
                                    const std::vector<std::uint8_t>& fixture) {
    auto damaged = fixture;
    MemoryBundleReader damaged_reader(damaged);
    hmi::bundle::UiPackageLoader loader;
    hmi::bundle::LoadedBundle loaded;
    std::string error;
    state.expect(loader.load(damaged_reader, compatible_runtime(), loaded, error),
                 "resource corruption fixture first loads: " + error);
    state.expect(!loaded.resources.empty(), "resource corruption fixture has a resource");
    if (!loaded.resources.empty()) {
        hmi::bundle::BundleResourceStore store(damaged_reader, loaded.resources);
        damaged.at(loaded.resources.front().bundle_offset) ^= 0x01U;
        error.clear();
        state.expect(!store.verify(loaded.resources.front().id, error),
                     "post-load resource corruption is detected");
        state.expect(error.find("SHA256 mismatch") != std::string::npos,
                     "resource corruption reports SHA256 mismatch");
    }

    std::vector<std::uint8_t> invalid_utf8 = {0xC0U, 0xAFU};
    MemoryBundleReader invalid_utf8_reader(invalid_utf8);
    hmi::bundle::BundleResourceDescriptor invalid_text;
    invalid_text.id = "text.invalid";
    invalid_text.type = hmi::bundle::BundleResourceType::TextUtf8;
    invalid_text.size = invalid_utf8.size();
    invalid_text.sha256 = hmi::bundle::sha256(invalid_utf8.data(), invalid_utf8.size());
    hmi::bundle::BundleResourceStore invalid_text_store(invalid_utf8_reader, {invalid_text});
    std::string text;
    error.clear();
    state.expect(!invalid_text_store.read_text("text.invalid", 8U, text, error),
                 "digest-valid malformed UTF-8 text is rejected");
    state.expect(error.find("not valid NUL-free UTF-8") != std::string::npos,
                 "malformed UTF-8 reports the cause");

    std::vector<std::uint8_t> binary_bytes = {0x01U, 0x02U, 0x03U};
    MemoryBundleReader binary_reader(binary_bytes);
    hmi::bundle::BundleResourceDescriptor binary;
    binary.id = "asset.binary";
    binary.type = hmi::bundle::BundleResourceType::BinaryAsset;
    binary.size = binary_bytes.size();
    binary.sha256 = hmi::bundle::sha256(binary_bytes.data(), binary_bytes.size());
    hmi::bundle::BundleResourceStore binary_store(binary_reader, {binary});
    error.clear();
    state.expect(!binary_store.read_text("asset.binary", 8U, text, error),
                 "binary_asset cannot be read through the text API");
    state.expect(error.find("is not text_utf8") != std::string::npos,
                 "binary-as-text rejection reports the cause");
}

void test_header_and_payload_rejections(TestState& state,
                                        const std::vector<std::uint8_t>& fixture) {
    auto bad_magic = fixture;
    bad_magic[0] = 'X';
    expect_load_failure(state, bad_magic, compatible_runtime(), "bad Bundle magic");

    auto bad_header_crc = fixture;
    bad_header_crc[0x58] ^= 0x01U;
    expect_load_failure(state, bad_header_crc, compatible_runtime(), "header CRC32 mismatch");

    auto bad_payload_crc = fixture;
    bad_payload_crc[kHeaderSize] ^= 0x01U;
    expect_load_failure(state, bad_payload_crc, compatible_runtime(), "payload CRC32 mismatch");

    auto bad_payload_sha = fixture;
    bad_payload_sha[0x70] ^= 0x01U;
    refresh_header_crc(bad_payload_sha);
    expect_load_failure(state, bad_payload_sha, compatible_runtime(), "payload SHA256 mismatch");

    auto reserved = fixture;
    reserved[0x9C] = 1U;
    refresh_header_crc(reserved);
    expect_load_failure(state, reserved, compatible_runtime(), "reserved Bundle header fields");
}

void test_runtime_compatibility_rejections(TestState& state,
                                           const std::vector<std::uint8_t>& fixture) {
    auto runtime = compatible_runtime();
    runtime.allow_unsigned_development = false;
    expect_load_failure(state, fixture, runtime, "unsigned development Bundle is disabled");

    runtime = compatible_runtime();
    runtime.runtime_abi = 2;
    expect_load_failure(state, fixture, runtime, "Runtime ABI is incompatible");

    runtime = compatible_runtime();
    runtime.customer_id += 1U;
    expect_load_failure(state, fixture, runtime, "identity or Chair Profile compatibility mismatch");

    runtime = compatible_runtime();
    runtime.component_mask = 0U;
    expect_load_failure(state, fixture, runtime, "missing required UI components");

    runtime = compatible_runtime();
    runtime.minimum_bundle_sequence = 2U;
    expect_load_failure(state, fixture, runtime, "sequence is below");

    runtime = compatible_runtime();
    runtime.ui_bundle_max = fixture.size() - 1U;
    expect_load_failure(state, fixture, runtime, "exceeds configured UI_BUNDLE_MAX");
}

void test_signed_bundle_requires_verifier(TestState& state,
                                          const std::vector<std::uint8_t>& fixture) {
    auto signed_bytes = fixture;
    const auto signature_offset = static_cast<std::uint32_t>(signed_bytes.size());
    signed_bytes.resize(signed_bytes.size() + 64U, 0U);
    write_u16(signed_bytes, 0x0A, 1U);
    write_u32(signed_bytes, 0x0C, static_cast<std::uint32_t>(signed_bytes.size()));
    write_u16(signed_bytes, 0x90, 1U);
    write_u16(signed_bytes, 0x92, 1U);
    write_u32(signed_bytes, 0x94, signature_offset);
    write_u32(signed_bytes, 0x98, 64U);
    refresh_header_crc(signed_bytes);
    expect_load_failure(state, signed_bytes, compatible_runtime(),
                        "requires a configured Ed25519 verifier");
}

void test_manifest_header_cross_check(TestState& state,
                                      const std::vector<std::uint8_t>& fixture) {
    auto mismatch = fixture;
    const auto manifest_offset = static_cast<std::size_t>(read_u32(mismatch, 0x18));
    const auto manifest_size = static_cast<std::size_t>(read_u32(mismatch, 0x1C));
    const auto toc_offset = static_cast<std::size_t>(read_u32(mismatch, 0x20));
    const auto toc_size = static_cast<std::size_t>(read_u32(mismatch, 0x24));

    const auto old_manifest_sha = hmi::bundle::sha256(
        mismatch.data() + manifest_offset, manifest_size);
    std::string manifest(reinterpret_cast<const char*>(mismatch.data() + manifest_offset),
                         manifest_size);
    const std::string old_id = "1145394737";
    const std::string new_id = "1145394738";
    const auto id_position = manifest.find(old_id);
    state.expect(id_position != std::string::npos, "fixture Manifest contains customer id");
    if (id_position == std::string::npos) {
        return;
    }
    std::copy(new_id.begin(), new_id.end(),
              mismatch.begin() + static_cast<std::ptrdiff_t>(manifest_offset + id_position));

    const auto new_manifest_sha = hmi::bundle::sha256(
        mismatch.data() + manifest_offset, manifest_size);
    std::string toc(reinterpret_cast<const char*>(mismatch.data() + toc_offset), toc_size);
    const auto old_hex = hex_digest(old_manifest_sha);
    const auto new_hex = hex_digest(new_manifest_sha);
    const auto digest_position = toc.find(old_hex);
    state.expect(digest_position != std::string::npos,
                 "fixture TOC contains Manifest SHA-256");
    if (digest_position == std::string::npos) {
        return;
    }
    std::copy(new_hex.begin(), new_hex.end(),
              mismatch.begin() + static_cast<std::ptrdiff_t>(toc_offset + digest_position));
    refresh_payload_integrity(mismatch);
    expect_load_failure(state, mismatch, compatible_runtime(),
                        "Manifest compatibility identity differs from Header");
}

void test_toc_rejection(TestState& state, const std::vector<std::uint8_t>& fixture) {
    auto unsupported_type = fixture;
    const auto toc_offset = static_cast<std::size_t>(read_u32(unsupported_type, 0x20));
    const auto toc_size = static_cast<std::size_t>(read_u32(unsupported_type, 0x24));
    std::string toc(reinterpret_cast<const char*>(unsupported_type.data() + toc_offset), toc_size);
    const std::string original = "text_utf8";
    const std::string replacement = "evil_code";
    const auto position = toc.find(original);
    state.expect(position != std::string::npos, "fixture TOC contains text_utf8 resource");
    if (position == std::string::npos) {
        return;
    }
    std::copy(replacement.begin(), replacement.end(),
              unsupported_type.begin() + static_cast<std::ptrdiff_t>(toc_offset + position));
    refresh_payload_integrity(unsupported_type);
    expect_load_failure(state, unsupported_type, compatible_runtime(),
                        "unsupported Bundle blob type");

    auto ir_type_mismatch = fixture;
    const auto mismatch_toc_offset =
        static_cast<std::size_t>(read_u32(ir_type_mismatch, 0x20));
    const auto mismatch_toc_size =
        static_cast<std::size_t>(read_u32(ir_type_mismatch, 0x24));
    std::string mismatch_toc(
        reinterpret_cast<const char*>(ir_type_mismatch.data() + mismatch_toc_offset),
        mismatch_toc_size);
    const std::string ir_v4 = "ui_ir_v4";
    const std::string ir_v2 = "ui_ir_v2";
    const auto ir_type_position = mismatch_toc.find(ir_v4);
    state.expect(ir_type_position != std::string::npos,
                 "fixture TOC contains UI IR v4 blob type");
    if (ir_type_position == std::string::npos) {
        return;
    }
    std::copy(ir_v2.begin(), ir_v2.end(),
              ir_type_mismatch.begin() + static_cast<std::ptrdiff_t>(
                  mismatch_toc_offset + ir_type_position));
    refresh_payload_integrity(ir_type_mismatch);
    expect_load_failure(state, ir_type_mismatch, compatible_runtime(),
                        "UI IR blob type differs from Manifest");
}

void test_ui_ir_rejections(TestState& state) {
    expect_ir_failure(state, "UIIR\t5\n", "unsupported UI IR header");
    expect_ir_failure(state, "UIIR\t1\nWIDGET\tw\ttoggle\tfield\taction\targ\t\t\n",
                      "WIDGET appears before PAGE");
    expect_ir_failure(state, "UIIR\t1\nPAGE\thome\tdisplay\nWIDGET\tw\ttoggle\tfield\taction\targ\t\n",
                      "invalid UI IR v1 record");
    expect_ir_failure(state,
                      "UIIR\t1\nPAGE\thome\tdisplay\n"
                      "WIDGET\tw\ttoggle\tfield\taction\targ\ta:2\t\n",
                      "condition decode failed");
    expect_ir_failure(state,
                      "UIIR\t1\nPAGE\thome\tdisplay\nPAGE\thome\tdisplay\n",
                      "duplicate page id");
    expect_ir_failure(state, "UIIR\t1\nRESOURCE\ttext.title\n",
                      "RESOURCE appears before PAGE");
    expect_ir_failure(state, "UIIR\t1\nPAGE\thome\tdisplay\nRESOURCE\ttext.title\textra\n",
                      "invalid RESOURCE record");
    expect_ir_failure(state,
                      "UIIR\t1\nPAGE\thome\tdisplay\n"
                      "RESOURCE\ttext.title\nRESOURCE\ttext.title\n",
                      "duplicate page resource id");
    expect_ir_failure(state,
                      "UIIR\t1\nPAGE\thome\tdisplay\n"
                      "WIDGET\tw\ttoggle\tfield\taction\targ\t\t\n"
                      "WIDGET\tw\ttoggle\tfield\taction\targ\t\t\n",
                      "duplicate widget id");

    const std::string theme =
        "THEME\t121820\t283443\t1F262F\tE6EDF3\t2CBE78\t3CAAF5\tEBB039\tDE4D4D\n";
    expect_ir_failure(state,
                      "UIIR\t2\nPAGE\thome\tdisplay\ttext.title\n",
                      "PAGE appears before THEME");
    expect_ir_failure(state,
                      "UIIR\t2\n" + theme +
                          "THEME\t121820\t283443\t1F262F\tE6EDF3\t2CBE78\t3CAAF5\tEBB039\tDE4D4D\n",
                      "invalid THEME record");
    expect_ir_failure(state,
                      "UIIR\t2\n"
                      "THEME\tZZ1820\t283443\t1F262F\tE6EDF3\t2CBE78\t3CAAF5\tEBB039\tDE4D4D\n",
                      "invalid THEME color");
    expect_ir_failure(state,
                      "UIIR\t2\n" + theme +
                          "PAGE\thome\tdisplay\ttext.title\n"
                          "RESOURCE\ttext.title\n"
                          "WIDGET\tw\ttoggle\tfield\taction\targ\t\t\t80\t20\t28\t64\n",
                      "layout decode failed");
    expect_ir_failure(state,
                      "UIIR\t2\n" + theme +
                          "PAGE\thome\tdisplay\ttext.title\n"
                          "RESOURCE\ttext.other\n",
                      "page title resource is not declared");

    const std::string font = "FONT\tfont.primary\n";
    expect_ir_failure(state,
                      "UIIR\t3\n" + theme +
                          "PAGE\thome\tdisplay\ttext.title\n",
                      "PAGE appears before FONT");
    expect_ir_failure(state,
                      "UIIR\t3\n" + theme + font + font,
                      "invalid FONT record");
    expect_ir_failure(state,
                      "UIIR\t3\n" + theme + font +
                          "PAGE\thome\tdisplay\ttext.title\n"
                          "RESOURCE\ttext.title\n"
                          "RESOURCE\ttext.label\n"
                          "WIDGET\tw\ttoggle\tfield\taction\targ\t\t\t4\t20\t28\t64\ttext.label\n",
                      "page font resource is not declared");
    expect_ir_failure(state,
                      "UIIR\t3\n" + theme + font +
                          "PAGE\thome\tdisplay\ttext.title\n"
                          "RESOURCE\tfont.primary\n"
                          "RESOURCE\ttext.title\n"
                          "WIDGET\tw\ttoggle\tfield\taction\targ\t\t\t4\t20\t28\t64\t\n",
                      "label resource is empty");
    expect_ir_failure(state,
                      "UIIR\t3\n" + theme + font +
                          "PAGE\thome\tdisplay\ttext.title\n"
                          "RESOURCE\tfont.primary\n"
                          "RESOURCE\ttext.title\n"
                          "WIDGET\tw\ttoggle\tfield\taction\targ\t\t\t4\t20\t28\t64\ttext.label\n",
                      "widget label resource is not declared");

    hmi::ui_ir::UiDocument document;
    hmi::ui_ir::UiIrLoader loader;
    std::string error;
    const std::vector<std::uint8_t> with_nul = {'U', 'I', 'I', 'R', '\t', '1', '\n', 0U};
    state.expect(!loader.load(with_nul, document, error), "UI IR with NUL is rejected");
    state.expect(error.find("NUL byte") != std::string::npos,
                 "UI IR NUL rejection reports the cause");

    const auto valid_v1 = bytes_of(
        "UIIR\t1\nPAGE\thome\tdisplay\nRESOURCE\ttext.home\n"
        "PAGE\tstatus\tdisplay\nRESOURCE\ttext.status\n");
    error.clear();
    state.expect(loader.load(valid_v1, document, error),
                 "UI IR v1 remains readable: " + error);
    state.expect(document.ir_version == 1U && !document.visual_theme.has_value(),
                 "UI IR v1 has no visual theme");
    state.expect(document.entry_page_id == "home", "first PAGE remains the entry page");
    state.expect(document.pages.size() == 2U &&
                     document.pages[0].resource_ids == std::vector<std::string>{"text.home"} &&
                     document.pages[1].resource_ids == std::vector<std::string>{"text.status"},
                 "v1 page resource dependencies remain scoped to their PAGE");

    const auto valid_v2 = bytes_of(
        "UIIR\t2\n" + theme +
        "PAGE\thome\tdisplay\ttext.home\n"
        "RESOURCE\ttext.home\n"
        "WIDGET\tw\ttoggle\tfield\taction\targ\t\t\t4\t20\t28\t64\n");
    error.clear();
    state.expect(loader.load(valid_v2, document, error),
                 "UI IR v2 theme, title and layout load: " + error);
    state.expect(document.ir_version == 2U && document.visual_theme.has_value() &&
                     document.pages.size() == 1U &&
                     document.pages[0].title_resource_id == "text.home" &&
                     document.pages[0].widgets.size() == 1U &&
                     document.pages[0].widgets[0].layout ==
                         hmi::ui_ir::UiNormalizedRect{4U, 20U, 28U, 64U},
                 "UI IR v2 visual fields are preserved");

    const auto valid_v3 = bytes_of(
        "UIIR\t3\n" + theme + font +
        "PAGE\thome\tdisplay\ttext.home\n"
        "RESOURCE\tfont.primary\n"
        "RESOURCE\ttext.home\n"
        "RESOURCE\ttext.label\n"
        "WIDGET\tw\ttoggle\tfield\taction\targ\t\t\t4\t20\t28\t64\ttext.label\n");
    error.clear();
    state.expect(loader.load(valid_v3, document, error),
                 "UI IR v3 font and widget label load: " + error);
    state.expect(document.ir_version == 3U && document.visual_theme.has_value() &&
                     document.font_resource_id == "font.primary" &&
                     document.pages.size() == 1U &&
                     document.pages[0].widgets.size() == 1U &&
                     document.pages[0].widgets[0].label_resource_id == "text.label",
                 "UI IR v3 visual and resource fields are preserved");

    const auto valid_v4 = bytes_of(
        "UIIR\t4\n" + theme + font +
        "PAGE\thome\tdisplay\ttext.home\n"
        "RESOURCE\tfont.primary\n"
        "RESOURCE\ttext.home\n"
        "RESOURCE\ttext.label\n"
        "WIDGET\tw\ttoggle\tfield\taction\targ\tcontrol\t\t\t\t\t\t4\t20\t28\t64\ttext.label\n");
    error.clear();
    state.expect(loader.load(valid_v4, document, error),
                 "UI IR v4 input binding loads: " + error);
    state.expect(document.ir_version == 4U && document.pages.size() == 1U &&
                     document.pages[0].widgets.size() == 1U &&
                     document.pages[0].widgets[0].binding.input_action.has_value() &&
                     document.pages[0].widgets[0].binding.input_action->argument_name == "arg" &&
                     document.pages[0].widgets[0].binding.input_action->value_source ==
                         hmi::core::UiActionValueSource::ControlValue,
                 "UI IR v4 control-value input metadata is preserved");

    const auto artwork_navigation_v4 = bytes_of(
        "UIIR\t4\n" + theme + font +
        "PAGE\thome\tdisplay\ttext.home\n"
        "RESOURCE\tfont.primary\n"
        "RESOURCE\ttext.home\n"
        "RESOURCE\ttext.label\n"
        "RESOURCE\tartwork.home\n"
        "ARTWORK\tartwork.home\n"
        "SWIPE\tstatus\t\t260\n"
        "WIDGET\tgo\ticon\t\t\t\t\t\t\t\t\t\t0\t0\t100\t100\ttext.label\n"
        "NAVIGATE\tgo\tstatus\n"
        "PAGE\tstatus\tdisplay\ttext.home\n"
        "RESOURCE\tfont.primary\n"
        "RESOURCE\ttext.home\n");
    error.clear();
    state.expect(loader.load(artwork_navigation_v4, document, error),
                 "UI IR v4 artwork/navigation loads: " + error);
    state.expect(document.pages.size() == 2U &&
                     document.pages[0].artwork_resource_id == "artwork.home" &&
                     document.pages[0].swipe_navigation.has_value() &&
                     document.pages[0].swipe_navigation->left_target_page_id == "status" &&
                     document.pages[0].swipe_navigation->transition_ms == 260U &&
                     document.pages[0].widgets[0].binding.navigation_target == "status",
                 "UI IR v4 artwork, swipe and navigation metadata are preserved");

    const auto widget_visual_v4 = bytes_of(
        "UIIR\t4\n" + theme + font +
        "PAGE\thome\tdisplay\ttext.home\n"
        "RESOURCE\tfont.primary\n"
        "RESOURCE\ttext.home\n"
        "RESOURCE\ttext.label\n"
        "RESOURCE\tasset.button.normal\n"
        "RESOURCE\tasset.button.pressed\n"
        "WIDGET\tbutton\ticon\t\t\t\t\t\t\t\t\t\t10\t20\t30\t40\ttext.label\n"
        "WIDGET_VISUAL\tbutton\tnormal\tasset.button.normal\n"
        "WIDGET_VISUAL\tbutton\tpressed\tasset.button.pressed\n");
    error.clear();
    state.expect(loader.load(widget_visual_v4, document, error),
                 "UI IR v4 widget visual states load: " + error);
    state.expect(document.pages.size() == 1U &&
                     document.pages[0].widgets.size() == 1U &&
                     document.pages[0].widgets[0].visual.has_value() &&
                     document.pages[0].widgets[0].visual->normal_resource_id ==
                         "asset.button.normal" &&
                     document.pages[0].widgets[0].visual->pressed_resource_id ==
                         "asset.button.pressed" &&
                     document.pages[0].widgets[0].visual->selected_resource_id.empty() &&
                     document.pages[0].widgets[0].visual->disabled_resource_id.empty(),
                 "UI IR v4 widget visual resource IDs are preserved");

    expect_ir_failure(
        state,
        "UIIR\t4\n" + theme + font +
            "PAGE\thome\tdisplay\ttext.home\n"
            "RESOURCE\tfont.primary\n"
            "RESOURCE\ttext.home\n"
            "RESOURCE\ttext.label\n"
            "WIDGET\tbutton\ticon\t\t\t\t\t\t\t\t\t\t10\t20\t30\t40\ttext.label\n"
            "WIDGET_VISUAL\tbutton\tnormal\tasset.button.normal\n",
        "WIDGET_VISUAL references undeclared page resource");

    expect_ir_failure(
        state,
        "UIIR\t4\n" + theme + font +
            "PAGE\thome\tdisplay\ttext.home\n"
            "RESOURCE\tfont.primary\n"
            "RESOURCE\ttext.home\n"
            "RESOURCE\ttext.label\n"
            "RESOURCE\tasset.button.normal\n"
            "WIDGET\tbutton\ticon\t\t\t\t\t\t\t\t\t\t10\t20\t30\t40\ttext.label\n"
            "WIDGET_VISUAL\tbutton\tfocused\tasset.button.normal\n",
        "WIDGET_VISUAL has unknown state");

    expect_ir_failure(
        state,
        "UIIR\t4\n" + theme + font +
            "PAGE\thome\tdisplay\ttext.home\n"
            "RESOURCE\tfont.primary\n"
            "RESOURCE\ttext.home\n"
            "RESOURCE\ttext.label\n"
            "WIDGET\tgo\ticon\t\t\t\t\t\t\t\t\t\t0\t0\t100\t100\ttext.label\n"
            "NAVIGATE\tgo\tmissing\n",
        "navigation target is not a PAGE");

    expect_ir_failure(
        state,
        "UIIR\t4\n" + theme + font +
            "PAGE\thome\tdisplay\ttext.home\n"
            "RESOURCE\tfont.primary\n"
            "RESOURCE\ttext.home\n"
            "SWIPE\tmissing\t\t260\n",
        "swipe target is not another PAGE");

    expect_ir_failure(
        state,
        "UIIR\t4\n" + theme + font +
            "PAGE\thome\tdisplay\ttext.home\n"
            "RESOURCE\tfont.primary\n"
            "RESOURCE\ttext.home\n"
            "RESOURCE\ttext.label\n"
            "WIDGET\tw\tmotion_control\t\taction\targ\tliteral\tstring\t\trelease\t\t\t4\t20\t28\t64\ttext.label\n",
        "invalid literal action encoding");
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: hmi_bundle_tests <HMI_UI_BUNDLE.uipkg>\n";
        return 2;
    }

    TestState state;
    try {
        const auto fixture = read_file(argv[1]);
        test_integrity_vectors(state);
        test_valid_bundle(state, fixture);
        test_resource_store_rejections(state, fixture);
        test_header_and_payload_rejections(state, fixture);
        test_runtime_compatibility_rejections(state, fixture);
        test_signed_bundle_requires_verifier(state, fixture);
        test_manifest_header_cross_check(state, fixture);
        test_toc_rejection(state, fixture);
        test_ui_ir_rejections(state);
    } catch (const std::exception& error) {
        std::cerr << "[FATAL] " << error.what() << '\n';
        return 1;
    }

    std::cout << "[bundle-tests] checks=" << state.checks
              << " failures=" << state.failures << '\n';
    return state.failures == 0 ? 0 : 1;
}
