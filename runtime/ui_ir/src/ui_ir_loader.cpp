#include "hmi/ui_ir/ui_ir_loader.hpp"

#include "hmi/core/condition.hpp"

#include <algorithm>
#include <charconv>
#include <optional>
#include <set>
#include <sstream>
#include <utility>

namespace hmi::ui_ir {
namespace {

std::vector<std::string> split_tabs(const std::string& line) {
    std::vector<std::string> parts;
    std::size_t begin = 0;
    while (true) {
        const auto separator = line.find('\t', begin);
        if (separator == std::string::npos) {
            parts.push_back(line.substr(begin));
            return parts;
        }
        parts.push_back(line.substr(begin, separator - begin));
        begin = separator + 1;
    }
}

bool parse_optional_condition(const std::string& encoded,
                              std::optional<core::ConditionExpr>& output,
                              std::string& error) {
    if (encoded.empty()) {
        output.reset();
        return true;
    }
    core::ConditionExpr condition;
    if (!core::parse_condition_postfix(encoded, condition, error)) {
        return false;
    }
    output = std::move(condition);
    return true;
}

bool parse_u16(const std::string& text, std::uint16_t& value,
               const unsigned int maximum) {
    if (text.empty()) {
        return false;
    }
    unsigned int parsed = 0;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), parsed, 10);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size() ||
        parsed > maximum) {
        return false;
    }
    value = static_cast<std::uint16_t>(parsed);
    return true;
}

bool parse_decimal(const std::string& text, std::uint16_t& value) {
    return parse_u16(text, value, 100U);
}

int hex_digit(const char value) {
    if (value >= '0' && value <= '9') return value - '0';
    if (value >= 'a' && value <= 'f') return value - 'a' + 10;
    if (value >= 'A' && value <= 'F') return value - 'A' + 10;
    return -1;
}

bool parse_color(const std::string& text, UiColor& color) {
    if (text.size() != 6U) {
        return false;
    }
    std::uint8_t channels[3]{};
    for (std::size_t index = 0; index < 3U; ++index) {
        const auto high = hex_digit(text[index * 2U]);
        const auto low = hex_digit(text[index * 2U + 1U]);
        if (high < 0 || low < 0) {
            return false;
        }
        channels[index] = static_cast<std::uint8_t>((high << 4) | low);
    }
    color = {channels[0], channels[1], channels[2]};
    return true;
}

bool parse_layout(const std::vector<std::string>& columns,
                  std::size_t first_column,
                  UiNormalizedRect& layout) {
    if (!parse_decimal(columns[first_column], layout.x_percent) ||
        !parse_decimal(columns[first_column + 1U], layout.y_percent) ||
        !parse_decimal(columns[first_column + 2U], layout.width_percent) ||
        !parse_decimal(columns[first_column + 3U], layout.height_percent)) {
        return false;
    }
    return layout.x_percent <= 99U && layout.y_percent <= 99U &&
           layout.width_percent >= 1U && layout.height_percent >= 1U &&
           layout.x_percent + layout.width_percent <= 100U &&
           layout.y_percent + layout.height_percent <= 100U;
}

bool parse_literal_value(const std::string& type,
                         const std::string& encoded,
                         core::Value& value) {
    if (type == "bool") {
        if (encoded == "true") {
            value = true;
            return true;
        }
        if (encoded == "false") {
            value = false;
            return true;
        }
        return false;
    }
    if (type == "int") {
        std::int64_t parsed = 0;
        const auto result = std::from_chars(encoded.data(), encoded.data() + encoded.size(),
                                            parsed, 10);
        if (encoded.empty() || result.ec != std::errc{} ||
            result.ptr != encoded.data() + encoded.size()) {
            return false;
        }
        value = parsed;
        return true;
    }
    if (type == "string" && !encoded.empty()) {
        value = encoded;
        return true;
    }
    return false;
}

}  // namespace

bool UiIrLoader::load(const std::uint8_t* data,
                      std::size_t size,
                      UiDocument& document,
                      std::string& error) const {
    document = {};
    if (data == nullptr || size == 0U) {
        error = "UI IR is empty";
        return false;
    }
    if (std::find(data, data + size, std::uint8_t{0}) != data + size) {
        error = "UI IR contains NUL byte";
        return false;
    }

    const std::string text(reinterpret_cast<const char*>(data), size);
    std::istringstream input(text);
    std::string line;
    bool header_seen = false;
    bool theme_seen = false;
    bool font_seen = false;
    UiPage* current_page = nullptr;
    std::set<std::string> page_ids;
    std::set<std::string> widget_ids;
    std::size_t line_number = 0;

    while (std::getline(input, line)) {
        ++line_number;
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty() || line.front() == '#') {
            continue;
        }
        const auto columns = split_tabs(line);
        if (!header_seen) {
            if (columns.size() != 2U || columns[0] != "UIIR" ||
                (columns[1] != "1" && columns[1] != "2" && columns[1] != "3" &&
                 columns[1] != "4")) {
                error = "unsupported UI IR header at line " + std::to_string(line_number);
                return false;
            }
            document.ir_version = columns[1] == "1" ? 1U :
                                  (columns[1] == "2" ? 2U :
                                   (columns[1] == "3" ? 3U : 4U));
            header_seen = true;
            continue;
        }

        if (columns[0] == "THEME") {
            if (document.ir_version == 1U || columns.size() != 9U || theme_seen ||
                current_page != nullptr) {
                error = "invalid THEME record at line " + std::to_string(line_number);
                return false;
            }
            UiVisualTheme theme;
            if (!parse_color(columns[1], theme.background) ||
                !parse_color(columns[2], theme.surface) ||
                !parse_color(columns[3], theme.surface_disabled) ||
                !parse_color(columns[4], theme.foreground) ||
                !parse_color(columns[5], theme.primary) ||
                !parse_color(columns[6], theme.pending) ||
                !parse_color(columns[7], theme.warning) ||
                !parse_color(columns[8], theme.error)) {
                error = "invalid THEME color at line " + std::to_string(line_number);
                return false;
            }
            document.visual_theme = theme;
            theme_seen = true;
            continue;
        }

        if (columns[0] == "FONT") {
            if (document.ir_version < 3U || columns.size() != 2U ||
                columns[1].empty() || font_seen || !theme_seen ||
                current_page != nullptr) {
                error = "invalid FONT record at line " + std::to_string(line_number);
                return false;
            }
            document.font_resource_id = columns[1];
            font_seen = true;
            continue;
        }

        if (columns[0] == "PAGE") {
            const auto expected_columns = document.ir_version == 1U ? 3U : 4U;
            if (columns.size() != expected_columns || columns[1].empty() ||
                columns[2].empty() || (document.ir_version >= 2U && columns[3].empty())) {
                error = "invalid PAGE record at line " + std::to_string(line_number);
                return false;
            }
            if (document.ir_version >= 2U && !theme_seen) {
                error = "UI IR v" + std::to_string(document.ir_version) +
                        " PAGE appears before THEME";
                return false;
            }
            if (document.ir_version >= 3U && !font_seen) {
                error = "UI IR v" + std::to_string(document.ir_version) +
                        " PAGE appears before FONT";
                return false;
            }
            if (!page_ids.insert(columns[1]).second) {
                error = "duplicate page id: " + columns[1];
                return false;
            }
            UiPage page;
            page.id = columns[1];
            page.display_profile = columns[2];
            if (document.ir_version >= 2U) {
                page.title_resource_id = columns[3];
            }
            document.pages.push_back(std::move(page));
            current_page = &document.pages.back();
            continue;
        }

        if (columns[0] == "RESOURCE") {
            if (columns.size() != 2U || columns[1].empty()) {
                error = "invalid RESOURCE record at line " + std::to_string(line_number);
                return false;
            }
            if (current_page == nullptr) {
                error = "RESOURCE appears before PAGE at line " + std::to_string(line_number);
                return false;
            }
            if (std::find(current_page->resource_ids.begin(), current_page->resource_ids.end(),
                          columns[1]) != current_page->resource_ids.end()) {
                error = "duplicate page resource id: " + columns[1];
                return false;
            }
            current_page->resource_ids.push_back(columns[1]);
            continue;
        }

        if (columns[0] == "ARTWORK") {
            if (document.ir_version != 4U || columns.size() != 2U ||
                columns[1].empty() || current_page == nullptr ||
                !current_page->artwork_resource_id.empty()) {
                error = "invalid ARTWORK record at line " + std::to_string(line_number);
                return false;
            }
            current_page->artwork_resource_id = columns[1];
            continue;
        }

        if (columns[0] == "SWIPE") {
            UiPageSwipeNavigation swipe;
            if (document.ir_version != 4U || columns.size() != 4U ||
                current_page == nullptr || current_page->swipe_navigation.has_value() ||
                (columns[1].empty() && columns[2].empty()) ||
                !parse_u16(columns[3], swipe.transition_ms, 1000U) ||
                swipe.transition_ms < 80U || swipe.transition_ms > 1000U) {
                error = "invalid SWIPE record at line " + std::to_string(line_number);
                return false;
            }
            swipe.left_target_page_id = columns[1];
            swipe.right_target_page_id = columns[2];
            current_page->swipe_navigation = std::move(swipe);
            continue;
        }

        if (columns[0] == "WIDGET_VISUAL") {
            if (document.ir_version != 4U || columns.size() != 4U ||
                columns[1].empty() || columns[2].empty() || columns[3].empty() ||
                current_page == nullptr) {
                error = "invalid WIDGET_VISUAL record at line " +
                        std::to_string(line_number);
                return false;
            }
            const auto found = std::find_if(
                current_page->widgets.begin(), current_page->widgets.end(),
                [&](const UiWidget& widget) {
                    return widget.binding.widget_id == columns[1];
                });
            if (found == current_page->widgets.end()) {
                error = "WIDGET_VISUAL references unknown current-page widget: " + columns[1];
                return false;
            }
            if (std::find(current_page->resource_ids.begin(),
                          current_page->resource_ids.end(), columns[3]) ==
                current_page->resource_ids.end()) {
                error = "WIDGET_VISUAL references undeclared page resource: " + columns[3];
                return false;
            }
            if (!found->visual.has_value()) {
                found->visual = UiWidgetVisual{};
            }
            std::string* target = nullptr;
            if (columns[2] == "normal") {
                target = &found->visual->normal_resource_id;
            } else if (columns[2] == "pressed") {
                target = &found->visual->pressed_resource_id;
            } else if (columns[2] == "selected") {
                target = &found->visual->selected_resource_id;
            } else if (columns[2] == "disabled") {
                target = &found->visual->disabled_resource_id;
            } else {
                error = "WIDGET_VISUAL has unknown state at line " +
                        std::to_string(line_number);
                return false;
            }
            if (!target->empty()) {
                error = "duplicate WIDGET_VISUAL state for widget: " + columns[1];
                return false;
            }
            *target = columns[3];
            continue;
        }

        if (columns[0] == "NAVIGATE") {
            if (document.ir_version != 4U || columns.size() != 3U ||
                columns[1].empty() || columns[2].empty() || current_page == nullptr) {
                error = "invalid NAVIGATE record at line " + std::to_string(line_number);
                return false;
            }
            const auto found = std::find_if(
                current_page->widgets.begin(), current_page->widgets.end(),
                [&](const UiWidget& widget) {
                    return widget.binding.widget_id == columns[1];
                });
            if (found == current_page->widgets.end()) {
                error = "NAVIGATE references unknown current-page widget: " + columns[1];
                return false;
            }
            if (!found->binding.navigation_target.empty()) {
                error = "duplicate NAVIGATE binding for widget: " + columns[1];
                return false;
            }
            found->binding.navigation_target = columns[2];
            continue;
        }

        const auto expected_columns = document.ir_version == 1U ? 8U :
                                      (document.ir_version == 2U ? 12U :
                                       (document.ir_version == 3U ? 13U : 17U));
        if (columns[0] != "WIDGET" || columns.size() != expected_columns) {
            error = "invalid UI IR v" + std::to_string(document.ir_version) +
                    " record at line " + std::to_string(line_number);
            return false;
        }
        if (current_page == nullptr) {
            error = "WIDGET appears before PAGE at line " + std::to_string(line_number);
            return false;
        }
        if (columns[1].empty() || columns[2].empty()) {
            error = "WIDGET requires id and component type at line " +
                    std::to_string(line_number);
            return false;
        }
        if (!widget_ids.insert(columns[1]).second) {
            error = "duplicate widget id: " + columns[1];
            return false;
        }

        core::WidgetBinding binding;
        binding.widget_id = columns[1];
        binding.component_type = columns[2];
        binding.field_path = columns[3];
        binding.action_id = columns[4];
        binding.action_argument = columns[5];

        const std::size_t visible_column = document.ir_version == 4U ? 10U : 6U;
        const std::size_t enabled_column = document.ir_version == 4U ? 11U : 7U;
        if (!parse_optional_condition(columns[visible_column], binding.visible_if, error) ||
            !parse_optional_condition(columns[enabled_column], binding.enabled_if, error)) {
            error = "widget " + binding.widget_id + " condition decode failed: " + error;
            return false;
        }

        if (document.ir_version == 4U) {
            binding.release_action_id = columns[9];
            if (binding.action_id.empty()) {
                if (!binding.action_argument.empty() || !columns[6].empty() ||
                    !columns[7].empty() || !columns[8].empty() ||
                    !binding.release_action_id.empty()) {
                    error = "widget " + binding.widget_id +
                            " has input metadata without primary action";
                    return false;
                }
            } else {
                core::UiActionBinding input_action;
                input_action.action_id = binding.action_id;
                input_action.argument_name = binding.action_argument;
                if (columns[6] == "none") {
                    if (!input_action.argument_name.empty() || !columns[7].empty() ||
                        !columns[8].empty()) {
                        error = "widget " + binding.widget_id +
                                " has invalid argument-free action encoding";
                        return false;
                    }
                    input_action.value_source = core::UiActionValueSource::None;
                } else if (columns[6] == "control") {
                    if (input_action.argument_name.empty() || !columns[7].empty() ||
                        !columns[8].empty()) {
                        error = "widget " + binding.widget_id +
                                " has invalid control-value action encoding";
                        return false;
                    }
                    input_action.value_source = core::UiActionValueSource::ControlValue;
                } else if (columns[6] == "literal") {
                    if (input_action.argument_name.empty() ||
                        !parse_literal_value(columns[7], columns[8],
                                             input_action.literal_value)) {
                        error = "widget " + binding.widget_id +
                                " has invalid literal action encoding";
                        return false;
                    }
                    input_action.value_source = core::UiActionValueSource::Literal;
                } else {
                    error = "widget " + binding.widget_id +
                            " has unsupported action value source";
                    return false;
                }
                binding.input_action = std::move(input_action);
            }
        }

        UiWidget widget;
        widget.binding = std::move(binding);
        if (document.ir_version >= 2U) {
            UiNormalizedRect layout;
            const std::size_t layout_column = document.ir_version == 4U ? 12U : 8U;
            if (!parse_layout(columns, layout_column, layout)) {
                error = "widget " + widget.binding.widget_id +
                        " layout decode failed at line " + std::to_string(line_number);
                return false;
            }
            widget.layout = layout;
        }
        if (document.ir_version >= 3U) {
            const std::size_t label_column = document.ir_version == 4U ? 16U : 12U;
            if (columns[label_column].empty()) {
                error = "widget " + widget.binding.widget_id +
                        " label resource is empty at line " + std::to_string(line_number);
                return false;
            }
            widget.label_resource_id = columns[label_column];
        }
        current_page->widgets.push_back(std::move(widget));
    }

    if (!header_seen) {
        error = "UI IR header is missing";
        return false;
    }
    if (document.pages.empty()) {
        error = "UI IR contains no PAGE record";
        return false;
    }
    if (document.ir_version >= 2U) {
        if (!theme_seen) {
            error = "UI IR v" + std::to_string(document.ir_version) +
                    " THEME record is missing";
            return false;
        }
        if (document.ir_version >= 3U && !font_seen) {
            error = "UI IR v" + std::to_string(document.ir_version) +
                    " FONT record is missing";
            return false;
        }
        for (const auto& page : document.pages) {
            if (!page.artwork_resource_id.empty() &&
                std::find(page.resource_ids.begin(), page.resource_ids.end(),
                          page.artwork_resource_id) == page.resource_ids.end()) {
                error = "page artwork resource is not declared: " +
                        page.artwork_resource_id;
                return false;
            }
            if (page.swipe_navigation.has_value()) {
                const auto& swipe = *page.swipe_navigation;
                for (const auto* target : {&swipe.left_target_page_id,
                                           &swipe.right_target_page_id}) {
                    if (target->empty()) {
                        continue;
                    }
                    if (*target == page.id || page_ids.find(*target) == page_ids.end()) {
                        error = "page swipe target is not another PAGE: " + *target;
                        return false;
                    }
                }
            }
            if (std::find(page.resource_ids.begin(), page.resource_ids.end(),
                          page.title_resource_id) == page.resource_ids.end()) {
                error = "page title resource is not declared: " + page.title_resource_id;
                return false;
            }
            if (document.ir_version >= 3U) {
                if (std::find(page.resource_ids.begin(), page.resource_ids.end(),
                              document.font_resource_id) == page.resource_ids.end()) {
                    error = "page font resource is not declared: " +
                            document.font_resource_id;
                    return false;
                }
                for (const auto& widget : page.widgets) {
                    if (!widget.binding.navigation_target.empty() &&
                        page_ids.find(widget.binding.navigation_target) == page_ids.end()) {
                        error = "widget navigation target is not a PAGE: " +
                                widget.binding.navigation_target;
                        return false;
                    }
                    if (std::find(page.resource_ids.begin(), page.resource_ids.end(),
                                  widget.label_resource_id) == page.resource_ids.end()) {
                        error = "widget label resource is not declared: " +
                                widget.label_resource_id;
                        return false;
                    }
                }
            }
        }
    }
    document.entry_page_id = document.pages.front().id;
    return true;
}

}  // namespace hmi::ui_ir
