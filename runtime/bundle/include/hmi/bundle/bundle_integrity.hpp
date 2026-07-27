#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace hmi::bundle {

class Crc32State {
public:
    void update(const std::uint8_t* data, std::size_t size);
    std::uint32_t finish() const { return state_ ^ 0xFFFFFFFFU; }

private:
    std::uint32_t state_{0xFFFFFFFFU};
};

class Sha256State {
public:
    void update(const std::uint8_t* data, std::size_t size);
    std::array<std::uint8_t, 32> finish();

private:
    void transform(const std::uint8_t* block);

    std::array<std::uint32_t, 8> state_ = {
        0x6A09E667U, 0xBB67AE85U, 0x3C6EF372U, 0xA54FF53AU,
        0x510E527FU, 0x9B05688CU, 0x1F83D9ABU, 0x5BE0CD19U,
    };
    std::array<std::uint8_t, 64> block_{};
    std::size_t block_size_{0};
    std::uint64_t total_size_{0};
};

std::uint32_t crc32(const std::uint8_t* data, std::size_t size);
std::array<std::uint8_t, 32> sha256(const std::uint8_t* data, std::size_t size);

}  // namespace hmi::bundle
