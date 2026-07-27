#include "hmi/bundle/bundle_integrity.hpp"

#include <algorithm>
#include <cstring>

namespace hmi::bundle {
namespace {

constexpr std::array<std::uint32_t, 64> kSha256RoundConstants = {
    0x428A2F98U, 0x71374491U, 0xB5C0FBCFU, 0xE9B5DBA5U, 0x3956C25BU, 0x59F111F1U,
    0x923F82A4U, 0xAB1C5ED5U, 0xD807AA98U, 0x12835B01U, 0x243185BEU, 0x550C7DC3U,
    0x72BE5D74U, 0x80DEB1FEU, 0x9BDC06A7U, 0xC19BF174U, 0xE49B69C1U, 0xEFBE4786U,
    0x0FC19DC6U, 0x240CA1CCU, 0x2DE92C6FU, 0x4A7484AAU, 0x5CB0A9DCU, 0x76F988DAU,
    0x983E5152U, 0xA831C66DU, 0xB00327C8U, 0xBF597FC7U, 0xC6E00BF3U, 0xD5A79147U,
    0x06CA6351U, 0x14292967U, 0x27B70A85U, 0x2E1B2138U, 0x4D2C6DFCU, 0x53380D13U,
    0x650A7354U, 0x766A0ABBU, 0x81C2C92EU, 0x92722C85U, 0xA2BFE8A1U, 0xA81A664BU,
    0xC24B8B70U, 0xC76C51A3U, 0xD192E819U, 0xD6990624U, 0xF40E3585U, 0x106AA070U,
    0x19A4C116U, 0x1E376C08U, 0x2748774CU, 0x34B0BCB5U, 0x391C0CB3U, 0x4ED8AA4AU,
    0x5B9CCA4FU, 0x682E6FF3U, 0x748F82EEU, 0x78A5636FU, 0x84C87814U, 0x8CC70208U,
    0x90BEFFFAU, 0xA4506CEBU, 0xBEF9A3F7U, 0xC67178F2U,
};

std::uint32_t rotate_right(std::uint32_t value, unsigned int bits) {
    return (value >> bits) | (value << (32U - bits));
}

}  // namespace

void Crc32State::update(const std::uint8_t* data, std::size_t size) {
    if (data == nullptr) {
        return;
    }
    for (std::size_t index = 0; index < size; ++index) {
        state_ ^= data[index];
        for (unsigned int bit = 0; bit < 8U; ++bit) {
            state_ = (state_ >> 1U) ^ (0xEDB88320U & (0U - (state_ & 1U)));
        }
    }
}

void Sha256State::update(const std::uint8_t* data, std::size_t size) {
    if (data == nullptr || size == 0U) {
        return;
    }
    total_size_ += static_cast<std::uint64_t>(size);
    while (size > 0U) {
        const auto copied = std::min(size, block_.size() - block_size_);
        std::memcpy(block_.data() + block_size_, data, copied);
        block_size_ += copied;
        data += copied;
        size -= copied;
        if (block_size_ == block_.size()) {
            transform(block_.data());
            block_size_ = 0;
        }
    }
}

std::array<std::uint8_t, 32> Sha256State::finish() {
    const std::uint64_t bit_count = total_size_ * 8U;
    block_[block_size_++] = 0x80U;
    if (block_size_ > 56U) {
        std::fill(block_.begin() + static_cast<std::ptrdiff_t>(block_size_), block_.end(), 0U);
        transform(block_.data());
        block_size_ = 0;
    }
    std::fill(block_.begin() + static_cast<std::ptrdiff_t>(block_size_),
              block_.begin() + 56, 0U);
    for (std::size_t index = 0; index < 8U; ++index) {
        block_[63U - index] = static_cast<std::uint8_t>(bit_count >> (index * 8U));
    }
    transform(block_.data());

    std::array<std::uint8_t, 32> digest{};
    for (std::size_t index = 0; index < state_.size(); ++index) {
        digest[index * 4U] = static_cast<std::uint8_t>(state_[index] >> 24U);
        digest[index * 4U + 1U] = static_cast<std::uint8_t>(state_[index] >> 16U);
        digest[index * 4U + 2U] = static_cast<std::uint8_t>(state_[index] >> 8U);
        digest[index * 4U + 3U] = static_cast<std::uint8_t>(state_[index]);
    }
    return digest;
}

void Sha256State::transform(const std::uint8_t* block) {
    std::array<std::uint32_t, 64> words{};
    for (std::size_t index = 0; index < 16U; ++index) {
        const std::size_t offset = index * 4U;
        words[index] = (static_cast<std::uint32_t>(block[offset]) << 24U) |
                       (static_cast<std::uint32_t>(block[offset + 1U]) << 16U) |
                       (static_cast<std::uint32_t>(block[offset + 2U]) << 8U) |
                       static_cast<std::uint32_t>(block[offset + 3U]);
    }
    for (std::size_t index = 16U; index < words.size(); ++index) {
        const auto s0 = rotate_right(words[index - 15U], 7U) ^
                        rotate_right(words[index - 15U], 18U) ^
                        (words[index - 15U] >> 3U);
        const auto s1 = rotate_right(words[index - 2U], 17U) ^
                        rotate_right(words[index - 2U], 19U) ^
                        (words[index - 2U] >> 10U);
        words[index] = words[index - 16U] + s0 + words[index - 7U] + s1;
    }

    auto a = state_[0];
    auto b = state_[1];
    auto c = state_[2];
    auto d = state_[3];
    auto e = state_[4];
    auto f = state_[5];
    auto g = state_[6];
    auto h = state_[7];
    for (std::size_t index = 0; index < words.size(); ++index) {
        const auto sum1 = rotate_right(e, 6U) ^ rotate_right(e, 11U) ^ rotate_right(e, 25U);
        const auto choice = (e & f) ^ ((~e) & g);
        const auto temp1 = h + sum1 + choice + kSha256RoundConstants[index] + words[index];
        const auto sum0 = rotate_right(a, 2U) ^ rotate_right(a, 13U) ^ rotate_right(a, 22U);
        const auto majority = (a & b) ^ (a & c) ^ (b & c);
        const auto temp2 = sum0 + majority;
        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }
    state_[0] += a;
    state_[1] += b;
    state_[2] += c;
    state_[3] += d;
    state_[4] += e;
    state_[5] += f;
    state_[6] += g;
    state_[7] += h;
}

std::uint32_t crc32(const std::uint8_t* data, std::size_t size) {
    Crc32State state;
    state.update(data, size);
    return state.finish();
}

std::array<std::uint8_t, 32> sha256(const std::uint8_t* data, std::size_t size) {
    Sha256State state;
    state.update(data, size);
    return state.finish();
}

}  // namespace hmi::bundle
