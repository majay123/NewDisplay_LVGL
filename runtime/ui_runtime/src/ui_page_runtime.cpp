#include "hmi/ui_runtime/ui_page_runtime.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <utility>

namespace hmi::ui_runtime {
namespace {

constexpr std::array<std::uint8_t, 8> kBitmapFontMagic{
    'H', 'M', 'I', 'B', 'M', 'F', '1', 0,
};

std::uint16_t read_u16(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
    return static_cast<std::uint16_t>(bytes[offset]) |
           static_cast<std::uint16_t>(bytes[offset + 1U] << 8U);
}

std::uint32_t read_u32(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
    return static_cast<std::uint32_t>(bytes[offset]) |
           (static_cast<std::uint32_t>(bytes[offset + 1U]) << 8U) |
           (static_cast<std::uint32_t>(bytes[offset + 2U]) << 16U) |
           (static_cast<std::uint32_t>(bytes[offset + 3U]) << 24U);
}

bool is_unicode_scalar(std::uint32_t codepoint) {
    return codepoint <= 0x10FFFFU &&
           !(codepoint >= 0xD800U && codepoint <= 0xDFFFU);
}

bool decode_utf8(const std::string& text,
                 std::vector<std::uint32_t>& codepoints,
                 std::string& error) {
    codepoints.clear();
    std::size_t index = 0;
    while (index < text.size()) {
        const auto first = static_cast<std::uint8_t>(text[index]);
        std::size_t continuation_count = 0;
        std::uint32_t codepoint = 0;
        if (first <= 0x7FU) {
            codepoint = first;
        } else if (first >= 0xC2U && first <= 0xDFU) {
            continuation_count = 1U;
            codepoint = first & 0x1FU;
        } else if (first >= 0xE0U && first <= 0xEFU) {
            continuation_count = 2U;
            codepoint = first & 0x0FU;
        } else if (first >= 0xF0U && first <= 0xF4U) {
            continuation_count = 3U;
            codepoint = first & 0x07U;
        } else {
            error = "prepared text contains invalid UTF-8";
            return false;
        }
        if (continuation_count > text.size() - index - 1U) {
            error = "prepared text contains truncated UTF-8";
            return false;
        }
        for (std::size_t offset = 1U; offset <= continuation_count; ++offset) {
            const auto byte = static_cast<std::uint8_t>(text[index + offset]);
            if ((byte & 0xC0U) != 0x80U) {
                error = "prepared text contains invalid UTF-8 continuation";
                return false;
            }
            codepoint = (codepoint << 6U) | (byte & 0x3FU);
        }
        if ((continuation_count == 1U && codepoint < 0x80U) ||
            (continuation_count == 2U && codepoint < 0x800U) ||
            (continuation_count == 3U && codepoint < 0x10000U) ||
            !is_unicode_scalar(codepoint)) {
            error = "prepared text contains non-canonical UTF-8";
            return false;
        }
        codepoints.push_back(codepoint);
        index += continuation_count + 1U;
    }
    return true;
}

const UiRenderTextResource* find_text(const UiRenderPage& page,
                                      const std::string& resource_id) {
    const auto found = std::find_if(page.texts.begin(), page.texts.end(),
                                    [&](const auto& resource) {
                                        return resource.resource_id == resource_id;
                                    });
    return found == page.texts.end() ? nullptr : &*found;
}

bool font_covers_text(const UiRenderBitmapFont& font,
                      const UiRenderTextResource& text,
                      std::string& error) {
    std::vector<std::uint32_t> codepoints;
    if (!decode_utf8(text.text, codepoints, error)) {
        return false;
    }
    for (const auto codepoint : codepoints) {
        if (codepoint == '\r' || codepoint == '\n') {
            continue;
        }
        const auto found = std::lower_bound(
            font.glyphs.begin(), font.glyphs.end(), codepoint,
            [](const UiRenderBitmapGlyph& glyph, std::uint32_t value) {
                return glyph.codepoint < value;
            });
        if (found == font.glyphs.end() || found->codepoint != codepoint) {
            error = "bitmap font " + font.resource_id + " does not cover text resource " +
                    text.resource_id + " codepoint U+";
            constexpr char digits[] = "0123456789ABCDEF";
            for (int shift = 20; shift >= 0; shift -= 4) {
                error.push_back(digits[(codepoint >> shift) & 0x0FU]);
            }
            return false;
        }
    }
    return true;
}

}  // namespace


const char* to_string(UiInputEventType type) {
    switch (type) {
        case UiInputEventType::Activate: return "activate";
        case UiInputEventType::ValueChanged: return "value_changed";
        case UiInputEventType::Pressed: return "pressed";
        case UiInputEventType::Released: return "released";
        case UiInputEventType::Cancelled: return "cancelled";
    }
    return "unknown";
}

UiPageRuntime::UiPageRuntime(const ui_ir::UiDocument& document,
                             bundle::BundleResourceStore& resources,
                             core::BindingEngine& bindings,
                             core::CommandArbiter& arbiter,
                             IUiRenderAdapter& renderer,
                             Clock clock,
                             UiPageRuntimeConfig config)
    : resources_(resources),
      bindings_(bindings),
      arbiter_(arbiter),
      renderer_(renderer),
      clock_(std::move(clock)),
      config_(config),
      ir_version_(document.ir_version),
      visual_theme_(document.visual_theme),
      font_resource_id_(document.font_resource_id),
      navigator_(
          document,
          [this](const ui_ir::UiPage& page, std::string& error) {
              return prepare_page(page, error);
          },
          [this](const ui_ir::UiPage& from, const ui_ir::UiPage& to) {
              leave_page(from, to);
          },
          [this](const ui_ir::UiPage& page, std::string& error) {
              return enter_page(page, error);
          }) {}

bool UiPageRuntime::start(std::string& error) {
    return navigator_.start(error);
}

bool UiPageRuntime::start(const std::string& page_id, std::string& error) {
    return navigator_.start(page_id, error);
}

bool UiPageRuntime::navigate(const std::string& page_id, std::string& error) {
    return navigator_.navigate(page_id, error);
}

bool UiPageRuntime::dispatch_swipe(const UiSwipeDirection direction, std::string& error) {
    const auto* page = current_page();
    if (page == nullptr) {
        error = "UI swipe rejected before page runtime start";
        return false;
    }
    if (!page->swipe_navigation.has_value()) {
        return true;
    }
    const auto& swipe = *page->swipe_navigation;
    const auto& target = direction == UiSwipeDirection::Left
                             ? swipe.left_target_page_id
                             : swipe.right_target_page_id;
    if (target.empty()) {
        return true;
    }
    return navigator_.navigate(target, error);
}

bool UiPageRuntime::dispatch_input(const UiInputEvent& event, std::string& error) {
    const auto* page = current_page();
    if (page == nullptr) {
        error = "UI input rejected before page runtime start";
        return false;
    }
    const auto* widget = bindings_.find_widget(event.widget_id);
    if (widget == nullptr) {
        error = "UI input references widget outside current page: " + event.widget_id;
        return false;
    }
    const auto now_ms = clock_ ? clock_() : 0U;
    const std::string origin = "ui:" + page->id + ":" + event.widget_id + ":" +
                               to_string(event.type);

    if (event.type == UiInputEventType::Released ||
        event.type == UiInputEventType::Cancelled) {
        if (widget->release_action_id.empty()) {
            error = "UI release/cancel event has no declared release action: " +
                    event.widget_id;
            return false;
        }
        if (event.value.has_value()) {
            error = "UI release/cancel event must not carry a value: " + event.widget_id;
            return false;
        }
        const auto* release_spec = arbiter_.action_spec(widget->release_action_id);
        if (release_spec == nullptr || release_spec->kind != core::ActionKind::Release) {
            error = "declared UI release action is not a semantic release: " +
                    widget->release_action_id;
            return false;
        }
        return arbiter_.submit(widget->release_action_id, {}, origin, now_ms, error);
    }

    // RELEASE/CANCEL 是停止已启动 HOLD 的安全路径，不得因组件随后隐藏或禁用而拦截。
    // 新动作仍必须满足当前可见、可用条件。
    if (!bindings_.is_visible(event.widget_id)) {
        error = "UI input rejected for invisible widget: " + event.widget_id;
        return false;
    }
    if (!bindings_.is_enabled(event.widget_id)) {
        error = "UI input rejected for disabled widget: " + event.widget_id;
        return false;
    }

    const std::string navigation_target = widget->navigation_target;
    const bool has_navigation = !navigation_target.empty();
    if (!widget->input_action.has_value()) {
        if (!has_navigation) {
            error = "widget has no UI IR v4 input binding or navigation target: " +
                    event.widget_id;
            return false;
        }
        if (event.type != UiInputEventType::Activate) {
            error = "navigation-only widget accepts Activate only: " + event.widget_id;
            return false;
        }
        if (event.value.has_value()) {
            error = "navigation input must not carry a value: " + event.widget_id;
            return false;
        }
        return navigator_.navigate(navigation_target, error);
    }
    const auto& action = *widget->input_action;
    const auto* spec = arbiter_.action_spec(action.action_id);
    if (spec == nullptr) {
        error = "UI input action is unsupported by active Profile: " + action.action_id;
        return false;
    }

    const bool hold_event = event.type == UiInputEventType::Pressed;
    if (hold_event != (spec->kind == core::ActionKind::Hold)) {
        error = "UI input event is incompatible with semantic action kind: " +
                action.action_id;
        return false;
    }
    if (!hold_event && event.type != UiInputEventType::Activate &&
        event.type != UiInputEventType::ValueChanged) {
        error = "unsupported UI input event for semantic action: " + action.action_id;
        return false;
    }
    if (!hold_event && spec->kind != core::ActionKind::Set &&
        spec->kind != core::ActionKind::Step &&
        spec->kind != core::ActionKind::Trigger) {
        error = "UI activate/value event cannot request semantic action kind: " +
                action.action_id;
        return false;
    }

    std::map<std::string, core::Value> arguments;
    switch (action.value_source) {
        case core::UiActionValueSource::None:
            if (event.value.has_value()) {
                error = "argument-free UI action must not carry a value: " + action.action_id;
                return false;
            }
            break;
        case core::UiActionValueSource::ControlValue:
            if (!event.value.has_value()) {
                error = "UI action requires control value: " + action.action_id;
                return false;
            }
            if (action.argument_name.empty()) {
                error = "UI control-value binding has no argument name: " + action.action_id;
                return false;
            }
            arguments.emplace(action.argument_name, *event.value);
            break;
        case core::UiActionValueSource::Literal:
            if (event.value.has_value()) {
                error = "platform input cannot override UI literal action argument: " +
                        action.action_id;
                return false;
            }
            if (action.argument_name.empty() ||
                std::holds_alternative<std::monostate>(action.literal_value)) {
                error = "UI literal binding is incomplete: " + action.action_id;
                return false;
            }
            arguments.emplace(action.argument_name, action.literal_value);
            break;
    }
    if (has_navigation &&
        (spec->kind == core::ActionKind::Hold || !widget->release_action_id.empty())) {
        error = "hold/release widget must not declare automatic navigation: " +
                event.widget_id;
        return false;
    }
    if (!arbiter_.submit(action.action_id, std::move(arguments), origin, now_ms, error)) {
        return false;
    }
    if (has_navigation && event.type == UiInputEventType::Activate) {
        return navigator_.navigate(navigation_target, error);
    }
    return true;
}

bool UiPageRuntime::prepare_page(const ui_ir::UiPage& page, std::string& error) {
    std::vector<core::WidgetBinding> candidate_bindings;
    candidate_bindings.reserve(page.widgets.size());

    UiRenderPage candidate_render_page;
    candidate_render_page.page_id = page.id;
    candidate_render_page.display_profile = page.display_profile;
    candidate_render_page.title_resource_id = page.title_resource_id;
    candidate_render_page.artwork_resource_id = page.artwork_resource_id;
    if (visual_theme_.has_value()) {
        const auto convert_color = [](const ui_ir::UiColor& color) {
            return UiRenderColor{color.red, color.green, color.blue};
        };
        UiRenderTheme theme;
        theme.background = convert_color(visual_theme_->background);
        theme.surface = convert_color(visual_theme_->surface);
        theme.surface_disabled = convert_color(visual_theme_->surface_disabled);
        theme.foreground = convert_color(visual_theme_->foreground);
        theme.primary = convert_color(visual_theme_->primary);
        theme.pending = convert_color(visual_theme_->pending);
        theme.warning = convert_color(visual_theme_->warning);
        theme.error = convert_color(visual_theme_->error);
        candidate_render_page.theme = theme;
    }
    candidate_render_page.widgets.reserve(page.widgets.size());

    for (const auto& widget : page.widgets) {
        candidate_bindings.push_back(widget.binding);
        if (widget.layout.has_value()) {
            candidate_render_page.widgets.emplace_back(
                widget.binding.widget_id, widget.binding.component_type,
                UiRenderNormalizedRect{widget.layout->x_percent,
                                       widget.layout->y_percent,
                                       widget.layout->width_percent,
                                       widget.layout->height_percent});
        } else {
            candidate_render_page.widgets.emplace_back(
                widget.binding.widget_id, widget.binding.component_type);
        }
        candidate_render_page.widgets.back().label_resource_id = widget.label_resource_id;
        if (widget.visual.has_value()) {
            candidate_render_page.widgets.back().visual = UiRenderWidgetVisual{
                widget.visual->normal_resource_id,
                widget.visual->pressed_resource_id,
                widget.visual->selected_resource_id,
                widget.visual->disabled_resource_id,
            };
        }
    }
    if (!bindings_.validate_bindings(candidate_bindings, error)) {
        return false;
    }

    for (const auto& resource_id : page.resource_ids) {
        const auto type = resources_.type_of(resource_id);
        if (!type.has_value()) {
            error = "page references missing Bundle resource: " + resource_id;
            return false;
        }
        if (*type == bundle::BundleResourceType::TextUtf8) {
            std::string text;
            if (!resources_.read_text(resource_id, config_.maximum_text_resource_size,
                                      text, error)) {
                return false;
            }
            candidate_render_page.texts.push_back({resource_id, std::move(text)});
        } else if (*type == bundle::BundleResourceType::BitmapFontV1) {
            if (resource_id != font_resource_id_) {
                error = "page references non-primary bitmap font resource: " + resource_id;
                return false;
            }
            UiRenderBitmapFont font;
            if (!load_bitmap_font(resource_id, font, error)) {
                return false;
            }
            candidate_render_page.font = std::move(font);
        } else {
            if (!resources_.verify(resource_id, error)) {
                return false;
            }
            candidate_render_page.verified_binary_resource_ids.push_back(resource_id);
        }
    }

    if (!candidate_render_page.artwork_resource_id.empty()) {
        const auto artwork_type = resources_.type_of(candidate_render_page.artwork_resource_id);
        if (!artwork_type.has_value() ||
            *artwork_type != bundle::BundleResourceType::BinaryAsset) {
            error = "page artwork is not a binary_asset resource: " +
                    candidate_render_page.artwork_resource_id;
            return false;
        }
        if (std::find(candidate_render_page.verified_binary_resource_ids.begin(),
                      candidate_render_page.verified_binary_resource_ids.end(),
                      candidate_render_page.artwork_resource_id) ==
            candidate_render_page.verified_binary_resource_ids.end()) {
            error = "page artwork is not a verified page resource: " +
                    candidate_render_page.artwork_resource_id;
            return false;
        }
    }

    for (const auto& widget : candidate_render_page.widgets) {
        if (!widget.visual.has_value()) {
            continue;
        }
        const std::string* visual_ids[] = {
            &widget.visual->normal_resource_id,
            &widget.visual->pressed_resource_id,
            &widget.visual->selected_resource_id,
            &widget.visual->disabled_resource_id,
        };
        for (const auto* visual_id : visual_ids) {
            if (visual_id->empty()) {
                continue;
            }
            const auto type = resources_.type_of(*visual_id);
            if (!type.has_value() || *type != bundle::BundleResourceType::BinaryAsset) {
                error = "widget visual is not a binary_asset resource: " + *visual_id;
                return false;
            }
            if (std::find(candidate_render_page.verified_binary_resource_ids.begin(),
                          candidate_render_page.verified_binary_resource_ids.end(),
                          *visual_id) ==
                candidate_render_page.verified_binary_resource_ids.end()) {
                error = "widget visual is not a verified page resource: " + *visual_id;
                return false;
            }
        }
    }

    if (!candidate_render_page.title_resource_id.empty()) {
        const auto* title = find_text(candidate_render_page,
                                      candidate_render_page.title_resource_id);
        if (title == nullptr) {
            error = "page title is not a prepared text resource: " +
                    candidate_render_page.title_resource_id;
            return false;
        }
    }

    for (const auto& widget : candidate_render_page.widgets) {
        if (widget.label_resource_id.empty()) {
            continue;
        }
        if (find_text(candidate_render_page, widget.label_resource_id) == nullptr) {
            error = "widget label is not a prepared text resource: " +
                    widget.label_resource_id;
            return false;
        }
    }

    if (ir_version_ >= 3U) {
        if (!candidate_render_page.font.has_value() ||
            candidate_render_page.font->resource_id != font_resource_id_) {
            error = "UI IR v" + std::to_string(ir_version_) +
                    " primary bitmap font is not prepared: " + font_resource_id_;
            return false;
        }
        if (find_text(candidate_render_page, candidate_render_page.title_resource_id) != nullptr &&
            !font_covers_text(*candidate_render_page.font,
                              *find_text(candidate_render_page,
                                         candidate_render_page.title_resource_id), error)) {
            return false;
        }
        for (const auto& widget : candidate_render_page.widgets) {
            const auto* label = find_text(candidate_render_page, widget.label_resource_id);
            if (label != nullptr &&
                !font_covers_text(*candidate_render_page.font, *label, error)) {
                return false;
            }
        }
    }

    if (!renderer_.prepare_page(candidate_render_page, error)) {
        return false;
    }
    prepared_bindings_ = std::move(candidate_bindings);
    prepared_page_id_ = page.id;
    return true;
}

bool UiPageRuntime::load_bitmap_font(const std::string& resource_id,
                                     UiRenderBitmapFont& font,
                                     std::string& error) const {
    font = {};
    const auto type = resources_.type_of(resource_id);
    if (!type.has_value() || *type != bundle::BundleResourceType::BitmapFontV1) {
        error = "Bundle resource is not bitmap_font_v1: " + resource_id;
        return false;
    }
    const auto size = resources_.size_of(resource_id);
    if (!size.has_value()) {
        error = "unknown Bundle bitmap font resource: " + resource_id;
        return false;
    }
    if (*size < 20U || *size > config_.maximum_bitmap_font_resource_size) {
        error = "Bundle bitmap font resource exceeds structural/budget limits: " +
                resource_id;
        return false;
    }
    if (!resources_.verify(resource_id, error)) {
        return false;
    }
    std::vector<std::uint8_t> bytes(*size);
    if (!resources_.read_chunk(resource_id, 0U, bytes.data(), bytes.size(), error)) {
        return false;
    }
    if (!std::equal(kBitmapFontMagic.begin(), kBitmapFontMagic.end(), bytes.begin()) ||
        read_u16(bytes, 8U) != 20U) {
        error = "invalid bitmap_font_v1 header: " + resource_id;
        return false;
    }
    const auto cell_width = read_u16(bytes, 10U);
    const auto cell_height = read_u16(bytes, 12U);
    const auto baseline = read_u16(bytes, 14U);
    const auto glyph_count = read_u32(bytes, 16U);
    if (cell_width == 0U || cell_width > 32U || cell_height == 0U ||
        cell_height > 32U || baseline == 0U || baseline > cell_height ||
        glyph_count == 0U || glyph_count > 65535U) {
        error = "bitmap_font_v1 dimensions/count are invalid: " + resource_id;
        return false;
    }
    const auto row_bytes = (static_cast<std::size_t>(cell_width) + 7U) / 8U;
    const auto bitmap_size = row_bytes * cell_height;
    const auto record_size = 8U + bitmap_size;
    if (glyph_count > (std::numeric_limits<std::size_t>::max() - 20U) / record_size ||
        20U + static_cast<std::size_t>(glyph_count) * record_size != bytes.size()) {
        error = "bitmap_font_v1 size does not match glyph count: " + resource_id;
        return false;
    }

    font.resource_id = resource_id;
    font.cell_width = cell_width;
    font.cell_height = cell_height;
    font.baseline = baseline;
    font.glyphs.reserve(glyph_count);
    std::uint32_t previous_codepoint = 0U;
    for (std::uint32_t index = 0U; index < glyph_count; ++index) {
        const auto offset = 20U + static_cast<std::size_t>(index) * record_size;
        const auto codepoint = read_u32(bytes, offset);
        const auto advance = read_u16(bytes, offset + 4U);
        const auto reserved = read_u16(bytes, offset + 6U);
        if (!is_unicode_scalar(codepoint) || (index != 0U && codepoint <= previous_codepoint) ||
            advance == 0U || advance > cell_width || reserved != 0U) {
            error = "bitmap_font_v1 glyph record is invalid: " + resource_id;
            return false;
        }
        std::vector<std::uint8_t> bitmap(
            bytes.begin() + static_cast<std::ptrdiff_t>(offset + 8U),
            bytes.begin() + static_cast<std::ptrdiff_t>(offset + 8U + bitmap_size));
        if (cell_width % 8U != 0U) {
            const auto unused_mask = static_cast<std::uint8_t>(
                (1U << (8U - cell_width % 8U)) - 1U);
            for (std::size_t row = 0; row < cell_height; ++row) {
                if ((bitmap[row * row_bytes + row_bytes - 1U] & unused_mask) != 0U) {
                    error = "bitmap_font_v1 glyph has non-zero row padding: " + resource_id;
                    return false;
                }
            }
        }
        font.glyphs.push_back({codepoint, advance, std::move(bitmap)});
        previous_codepoint = codepoint;
    }
    const auto question = std::lower_bound(
        font.glyphs.begin(), font.glyphs.end(), 0x003FU,
        [](const UiRenderBitmapGlyph& glyph, std::uint32_t value) {
            return glyph.codepoint < value;
        });
    if (question == font.glyphs.end() || question->codepoint != 0x003FU) {
        error = "bitmap_font_v1 is missing required U+003F fallback glyph: " + resource_id;
        return false;
    }
    return true;
}

void UiPageRuntime::leave_page(const ui_ir::UiPage& from, const ui_ir::UiPage& to) {
    const auto now_ms = clock_ ? clock_() : 0U;
    arbiter_.release_all_holds(now_ms, "page_leave");
    renderer_.leave_page(from.id, to.id);
}

bool UiPageRuntime::enter_page(const ui_ir::UiPage& page, std::string& error) {
    if (prepared_page_id_ != page.id) {
        error = "prepared page does not match activation target";
        return false;
    }
    if (!bindings_.replace_bindings(prepared_bindings_, error)) {
        return false;
    }
    renderer_.enter_page(page.id);
    prepared_bindings_.clear();
    prepared_page_id_.clear();
    bindings_.render_all();
    return true;
}

}  // namespace hmi::ui_runtime
