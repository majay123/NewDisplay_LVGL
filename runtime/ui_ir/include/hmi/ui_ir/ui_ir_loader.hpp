#pragma once

#include "hmi/ui_ir/ui_document.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace hmi::ui_ir {

class UiIrLoader {
public:
    bool load(const std::uint8_t* data,
              std::size_t size,
              UiDocument& document,
              std::string& error) const;

    bool load(const std::vector<std::uint8_t>& data,
              UiDocument& document,
              std::string& error) const {
        return load(data.data(), data.size(), document, error);
    }
};

}  // namespace hmi::ui_ir
