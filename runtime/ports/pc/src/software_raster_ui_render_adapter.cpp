#include "hmi/ports/pc/software_raster_ui_render_adapter.hpp"

#include <algorithm>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>
#include <utility>

namespace hmi::ports::pc {

bool RasterWidgetRegion::contains(const std::int32_t point_x,
                                  const std::int32_t point_y) const {
    if (point_x < 0 || point_y < 0) {
        return false;
    }
    const auto px = static_cast<std::uint32_t>(point_x);
    const auto py = static_cast<std::uint32_t>(point_y);
    return px >= x && py >= y && px - x < width && py - y < height;
}

namespace {

struct Color {
    std::uint8_t red;
    std::uint8_t green;
    std::uint8_t blue;
};

struct Palette {
    Color background;
    Color surface;
    Color surface_disabled;
    Color foreground;
    Color primary;
    Color pending;
    Color warning;
    Color error;
    Color border;
    Color muted;
};

struct PixelRect {
    std::uint32_t x;
    std::uint32_t y;
    std::uint32_t width;
    std::uint32_t height;
};

constexpr Palette kDefaultPalette{
    {18, 24, 32},
    {40, 52, 67},
    {31, 38, 47},
    {230, 237, 243},
    {44, 190, 120},
    {60, 170, 245},
    {235, 176, 57},
    {222, 77, 77},
    {96, 116, 137},
    {107, 126, 145},
};

Color to_color(const ui_runtime::UiRenderColor& color) {
    return {color.red, color.green, color.blue};
}

Color blend(const Color first, const Color second) {
    return {
        static_cast<std::uint8_t>((static_cast<unsigned>(first.red) + second.red) / 2U),
        static_cast<std::uint8_t>((static_cast<unsigned>(first.green) + second.green) / 2U),
        static_cast<std::uint8_t>((static_cast<unsigned>(first.blue) + second.blue) / 2U),
    };
}

Palette palette_for(const ui_runtime::UiRenderPage& page) {
    if (!page.theme.has_value()) {
        return kDefaultPalette;
    }
    const auto& theme = *page.theme;
    Palette palette{
        to_color(theme.background),
        to_color(theme.surface),
        to_color(theme.surface_disabled),
        to_color(theme.foreground),
        to_color(theme.primary),
        to_color(theme.pending),
        to_color(theme.warning),
        to_color(theme.error),
        {},
        {},
    };
    palette.border = blend(palette.foreground, palette.surface);
    palette.muted = blend(palette.foreground, palette.surface_disabled);
    return palette;
}

std::uint64_t fnv1a_append(std::uint64_t hash, const std::uint8_t byte) {
    constexpr std::uint64_t prime = 1099511628211ULL;
    return (hash ^ byte) * prime;
}

std::uint64_t hash_text(const std::string& value) {
    std::uint64_t hash = 1469598103934665603ULL;
    for (const unsigned char byte : value) {
        hash = fnv1a_append(hash, byte);
    }
    return hash;
}

Color quality_color(const Palette& palette, const core::Quality quality) {
    switch (quality) {
        case core::Quality::Valid:
            return palette.primary;
        case core::Quality::Stale:
            return palette.warning;
        case core::Quality::Invalid:
            return palette.error;
        case core::Quality::Unknown:
            return palette.muted;
    }
    return palette.muted;
}

bool value_is_active(const std::optional<core::Value>& value) {
    if (!value.has_value()) {
        return false;
    }
    if (const auto* boolean = std::get_if<bool>(&*value)) {
        return *boolean;
    }
    if (const auto* integer = std::get_if<std::int64_t>(&*value)) {
        return *integer != 0;
    }
    if (const auto* text = std::get_if<std::string>(&*value)) {
        return *text == "on" || *text == "true" || *text == "1" ||
               *text == "open" || *text == "enabled";
    }
    return false;
}

PixelRect map_layout(const ui_runtime::UiRenderNormalizedRect& layout,
                     const std::uint32_t display_width,
                     const std::uint32_t display_height) {
    return {
        static_cast<std::uint32_t>(static_cast<std::uint64_t>(display_width) *
                                   layout.x_percent / 100U),
        static_cast<std::uint32_t>(static_cast<std::uint64_t>(display_height) *
                                   layout.y_percent / 100U),
        static_cast<std::uint32_t>(static_cast<std::uint64_t>(display_width) *
                                   layout.width_percent / 100U),
        static_cast<std::uint32_t>(static_cast<std::uint64_t>(display_height) *
                                   layout.height_percent / 100U),
    };
}

bool pixel_rect_fits(const PixelRect& rect,
                     const std::uint32_t display_width,
                     const std::uint32_t display_height) {
    return rect.width != 0U && rect.height != 0U && rect.x < display_width &&
           rect.y < display_height && rect.width <= display_width - rect.x &&
           rect.height <= display_height - rect.y;
}

class Canvas {
public:
    Canvas(std::uint32_t width, std::uint32_t height, std::vector<std::uint8_t>& pixels)
        : width_(width), height_(height), pixels_(pixels) {}

    void clear(const Color color) {
        pixels_.assign(static_cast<std::size_t>(width_) * height_ * 3U, 0U);
        fill_rect(0, 0, width_, height_, color);
    }

    void fill_rect(std::uint32_t x, std::uint32_t y, std::uint32_t width,
                   std::uint32_t height, const Color color) {
        if (x >= width_ || y >= height_) {
            return;
        }
        const auto end_x = std::min(width_, x + std::min(width, width_ - x));
        const auto end_y = std::min(height_, y + std::min(height, height_ - y));
        for (auto row = y; row < end_y; ++row) {
            for (auto column = x; column < end_x; ++column) {
                set_pixel(column, row, color);
            }
        }
    }

    void outline_rect(std::uint32_t x, std::uint32_t y, std::uint32_t width,
                      std::uint32_t height, std::uint32_t thickness,
                      const Color color) {
        if (width == 0U || height == 0U || thickness == 0U) {
            return;
        }
        const auto horizontal_thickness = std::min(thickness, height);
        const auto vertical_thickness = std::min(thickness, width);
        fill_rect(x, y, width, horizontal_thickness, color);
        fill_rect(x, y + height - horizontal_thickness, width,
                  horizontal_thickness, color);
        fill_rect(x, y, vertical_thickness, height, color);
        fill_rect(x + width - vertical_thickness, y, vertical_thickness, height, color);
    }

    void horizontal_line(std::uint32_t x, std::uint32_t y, std::uint32_t width,
                         std::uint32_t thickness, const Color color) {
        fill_rect(x, y, width, thickness, color);
    }

private:
    void set_pixel(std::uint32_t x, std::uint32_t y, const Color color) {
        if (x >= width_ || y >= height_) {
            return;
        }
        const auto index = (static_cast<std::size_t>(y) * width_ + x) * 3U;
        pixels_[index] = color.red;
        pixels_[index + 1U] = color.green;
        pixels_[index + 2U] = color.blue;
    }

    std::uint32_t width_;
    std::uint32_t height_;
    std::vector<std::uint8_t>& pixels_;
};

void draw_fingerprint(Canvas& canvas, const std::string& seed,
                      std::uint32_t x, std::uint32_t y,
                      std::uint32_t width, std::uint32_t height,
                      const Color foreground) {
    if (width < 8U || height == 0U) {
        return;
    }
    const auto hash = hash_text(seed);
    constexpr std::uint32_t bar_count = 16U;
    const auto bar_width = std::max<std::uint32_t>(1U, width / (bar_count * 2U));
    const auto gap = bar_width;
    for (std::uint32_t index = 0; index < bar_count; ++index) {
        const auto shift = static_cast<unsigned>((index % 8U) * 8U);
        const auto byte = static_cast<std::uint8_t>((hash >> shift) & 0xFFU);
        const auto bar_height = 1U +
            (static_cast<std::uint32_t>(byte) * (height - 1U) / 255U);
        const auto bar_x = x + index * (bar_width + gap);
        if (bar_x >= x + width) {
            break;
        }
        canvas.fill_rect(bar_x, y + height - bar_height, bar_width, bar_height,
                         foreground);
    }
}

const ui_runtime::UiRenderTextResource* find_text_resource(
    const ui_runtime::UiRenderPage& page, const std::string& resource_id) {
    const auto found = std::find_if(
        page.texts.begin(), page.texts.end(), [&](const auto& resource) {
            return resource.resource_id == resource_id;
        });
    return found == page.texts.end() ? nullptr : &*found;
}

std::vector<std::uint32_t> decode_utf8_for_render(const std::string& text) {
    std::vector<std::uint32_t> result;
    std::size_t index = 0U;
    while (index < text.size()) {
        const auto first = static_cast<std::uint8_t>(text[index]);
        std::size_t continuation_count = 0U;
        std::uint32_t codepoint = 0U;
        if (first <= 0x7FU) {
            codepoint = first;
        } else if (first <= 0xDFU) {
            continuation_count = 1U;
            codepoint = first & 0x1FU;
        } else if (first <= 0xEFU) {
            continuation_count = 2U;
            codepoint = first & 0x0FU;
        } else {
            continuation_count = 3U;
            codepoint = first & 0x07U;
        }
        for (std::size_t offset = 1U; offset <= continuation_count; ++offset) {
            codepoint = (codepoint << 6U) |
                        (static_cast<std::uint8_t>(text[index + offset]) & 0x3FU);
        }
        result.push_back(codepoint);
        index += continuation_count + 1U;
    }
    return result;
}

const ui_runtime::UiRenderBitmapGlyph* find_glyph(
    const ui_runtime::UiRenderBitmapFont& font, std::uint32_t codepoint) {
    const auto found = std::lower_bound(
        font.glyphs.begin(), font.glyphs.end(), codepoint,
        [](const ui_runtime::UiRenderBitmapGlyph& glyph, std::uint32_t value) {
            return glyph.codepoint < value;
        });
    if (found != font.glyphs.end() && found->codepoint == codepoint) {
        return &*found;
    }
    const auto fallback = std::lower_bound(
        font.glyphs.begin(), font.glyphs.end(), 0x003FU,
        [](const ui_runtime::UiRenderBitmapGlyph& glyph, std::uint32_t value) {
            return glyph.codepoint < value;
        });
    return fallback != font.glyphs.end() && fallback->codepoint == 0x003FU
               ? &*fallback
               : nullptr;
}

void draw_bitmap_text(Canvas& canvas,
                      const ui_runtime::UiRenderBitmapFont& font,
                      const std::string& text,
                      std::uint32_t x, std::uint32_t y,
                      std::uint32_t width, std::uint32_t height,
                      const Color foreground) {
    if (width == 0U || height == 0U || font.cell_width == 0U ||
        font.cell_height == 0U) {
        return;
    }
    const auto codepoints = decode_utf8_for_render(text);
    std::uint64_t unscaled_width = 0U;
    for (const auto codepoint : codepoints) {
        if (codepoint == '\r' || codepoint == '\n') {
            break;
        }
        const auto* glyph = find_glyph(font, codepoint);
        if (glyph != nullptr) {
            unscaled_width += glyph->advance;
        }
    }
    if (unscaled_width == 0U) {
        return;
    }
    const auto scale_by_height = std::max<std::uint32_t>(1U, height / font.cell_height);
    const auto scale_by_width = std::max<std::uint32_t>(
        1U, static_cast<std::uint32_t>(width / unscaled_width));
    const auto scale = std::min(scale_by_height, scale_by_width);
    const auto rendered_width = static_cast<std::uint64_t>(scale) * unscaled_width;
    auto cursor_x = x + (rendered_width < width
                             ? static_cast<std::uint32_t>((width - rendered_width) / 2U)
                             : 0U);
    const auto rendered_height = static_cast<std::uint32_t>(font.cell_height) * scale;
    const auto top = y + (rendered_height < height ? (height - rendered_height) / 2U : 0U);
    const auto row_bytes = (static_cast<std::size_t>(font.cell_width) + 7U) / 8U;
    for (const auto codepoint : codepoints) {
        if (codepoint == '\r' || codepoint == '\n') {
            break;
        }
        const auto* glyph = find_glyph(font, codepoint);
        if (glyph == nullptr) {
            continue;
        }
        for (std::uint32_t row = 0U; row < font.cell_height; ++row) {
            for (std::uint32_t column = 0U; column < font.cell_width; ++column) {
                const auto byte = glyph->bitmap[static_cast<std::size_t>(row) * row_bytes +
                                                column / 8U];
                if ((byte & (0x80U >> (column % 8U))) != 0U) {
                    canvas.fill_rect(cursor_x + column * scale, top + row * scale,
                                     scale, scale, foreground);
                }
            }
        }
        cursor_x += static_cast<std::uint32_t>(glyph->advance) * scale;
        if (cursor_x >= x + width) {
            break;
        }
    }
}

void draw_toggle(Canvas& canvas, const core::WidgetRenderState& state,
                 std::uint32_t x, std::uint32_t y,
                 std::uint32_t width, std::uint32_t height,
                 const Palette& palette) {
    if (width == 0U || height == 0U) {
        return;
    }
    const auto track_width = std::min(width, std::max<std::uint32_t>(12U, width / 2U));
    const auto track_height = std::min(height, std::max<std::uint32_t>(8U, height / 5U));
    const auto track_x = x + (width - track_width) / 2U;
    const auto track_y = y + (height - track_height) / 2U;
    const auto active = value_is_active(state.reported_value);
    canvas.fill_rect(track_x, track_y, track_width, track_height,
                     active ? palette.primary : palette.muted);

    const auto knob_margin = std::min<std::uint32_t>(3U, track_height / 4U);
    const auto knob_size = std::max<std::uint32_t>(1U, track_height - 2U * knob_margin);
    const auto knob_x = active ? track_x + track_width - std::min(track_width, knob_size + knob_margin)
                               : track_x + std::min(knob_margin, track_width - 1U);
    canvas.fill_rect(knob_x, track_y + knob_margin,
                     std::min(knob_size, track_width),
                     std::min(knob_size, track_height - knob_margin),
                     palette.foreground);
}

void draw_level_selector(Canvas& canvas, const core::WidgetRenderState& state,
                         std::uint32_t x, std::uint32_t y,
                         std::uint32_t width, std::uint32_t height,
                         const Palette& palette) {
    if (width == 0U || height == 0U) {
        return;
    }
    const auto side_margin = width / 8U;
    const auto track_x = x + side_margin;
    const auto track_width = width - 2U * side_margin;
    const auto track_y = y + height / 2U;
    const auto track_height = std::min<std::uint32_t>(6U, height);
    canvas.fill_rect(track_x, track_y, track_width, track_height, palette.muted);
    if (state.reported_value.has_value() && track_width > 1U) {
        const auto marker_width = std::min<std::uint32_t>(8U, track_width);
        const auto marker_span = track_width - marker_width;
        const auto encoded = core::to_string(*state.reported_value);
        const auto marker_x = track_x + (marker_span == 0U ? 0U :
            static_cast<std::uint32_t>(hash_text(encoded) % (marker_span + 1U)));
        const auto marker_height = std::min<std::uint32_t>(22U, height);
        const auto marker_y = y + (height - marker_height) / 2U;
        canvas.fill_rect(marker_x, marker_y, marker_width, marker_height,
                         quality_color(palette, state.quality));
    }
    if (state.desired_value.has_value()) {
        draw_fingerprint(canvas, core::to_string(*state.desired_value), track_x,
                         y + height / 5U, track_width,
                         std::max<std::uint32_t>(1U, height / 6U), palette.warning);
    }
}

void draw_motion_control(Canvas& canvas, std::uint32_t x, std::uint32_t y,
                         std::uint32_t width, std::uint32_t height,
                         const Color color) {
    if (width == 0U || height == 0U) {
        return;
    }
    const auto center_x = x + width / 2U;
    const auto center_y = y + height / 2U;
    const auto stem_width = std::min(width, std::max<std::uint32_t>(1U, width / 14U));
    const auto stem_height = std::min(height, std::max<std::uint32_t>(1U, height / 3U));
    canvas.fill_rect(center_x - stem_width / 2U, center_y - stem_height / 2U,
                     stem_width, stem_height, color);
    const auto arrow_steps = std::min(stem_width * 2U,
                                      std::min(width, height) / 2U);
    for (std::uint32_t step = 0; step < arrow_steps; ++step) {
        const auto row_width = step * 2U + stem_width;
        if (row_width > width || center_y < stem_height / 2U + step + 1U ||
            center_y + stem_height / 2U + step >= y + height) {
            break;
        }
        canvas.horizontal_line(center_x - row_width / 2U,
                               center_y - stem_height / 2U - step - 1U,
                               row_width, 1U, color);
        canvas.horizontal_line(center_x - row_width / 2U,
                               center_y + stem_height / 2U + step,
                               row_width, 1U, color);
    }
}

void draw_widget(Canvas& canvas, const ui_runtime::UiRenderWidgetDefinition& definition,
                 const core::WidgetRenderState* state,
                 std::uint32_t x, std::uint32_t y,
                 std::uint32_t width, std::uint32_t height,
                 const Palette& palette,
                 const ui_runtime::UiRenderBitmapFont* font,
                 const std::string* label) {
    if (width == 0U || height == 0U) {
        return;
    }
    const bool visible = state == nullptr || state->visible;
    const bool enabled = state == nullptr || state->enabled;
    canvas.fill_rect(x, y, width, height,
                     visible && enabled ? palette.surface : palette.surface_disabled);
    const auto border = state == nullptr ? palette.border
                                         : quality_color(palette, state->quality);
    canvas.outline_rect(x, y, width, height, 3U, border);

    const auto horizontal_inset = width / 12U;
    const auto content_x = x + horizontal_inset;
    const auto content_y = y + height / 5U;
    const auto content_width = width - 2U * horizontal_inset;
    const auto content_height = height - height / 3U;

    const auto label_height = std::max<std::uint32_t>(1U, height / 8U);
    if (font != nullptr && label != nullptr) {
        draw_bitmap_text(canvas, *font, *label, content_x, y + height / 18U,
                         content_width, label_height, palette.foreground);
    } else {
        draw_fingerprint(canvas, definition.widget_id + ":" + definition.component_type,
                         content_x, y + height / 14U, content_width,
                         std::max<std::uint32_t>(1U, height / 12U), palette.foreground);
    }

    if (state != nullptr && visible) {
        if (definition.component_type == "toggle") {
            draw_toggle(canvas, *state, content_x, content_y,
                        content_width, content_height, palette);
        } else if (definition.component_type == "level_selector") {
            draw_level_selector(canvas, *state, content_x, content_y,
                                content_width, content_height, palette);
        } else if (definition.component_type == "motion_control") {
            draw_motion_control(canvas, content_x, content_y,
                                content_width, content_height,
                                state->pending ? palette.pending : palette.foreground);
        }

        if (state->pending && width > 12U && height > 12U) {
            canvas.outline_rect(x + 6U, y + 6U, width - 12U, height - 12U,
                                3U, palette.pending);
        }
        if (state->desired_value.has_value() && width > width / 4U) {
            canvas.horizontal_line(x + width / 8U, y + height - 1U,
                                   width - width / 4U,
                                   std::min<std::uint32_t>(5U, height), palette.warning);
        }
        if (!state->error_text.empty() && width > width / 4U) {
            const auto error_y = y + (height > 22U ? height - 22U : height / 2U);
            canvas.horizontal_line(x + width / 8U, error_y,
                                   width - width / 4U,
                                   std::min<std::uint32_t>(5U, height), palette.error);
        }
    } else if (!visible) {
        canvas.horizontal_line(x + width / 8U, y + height / 2U,
                               width - width / 4U,
                               std::min<std::uint32_t>(5U, height), palette.muted);
    }
}

std::string title_seed(const ui_runtime::UiRenderPage& page) {
    if (!page.title_resource_id.empty()) {
        const auto title = std::find_if(
            page.texts.begin(), page.texts.end(), [&](const auto& resource) {
                return resource.resource_id == page.title_resource_id;
            });
        if (title != page.texts.end()) {
            return title->resource_id + ":" + title->text;
        }
    }
    return page.page_id + ":" + page.display_profile;
}

}  // namespace

SoftwareRasterUiRenderAdapter::SoftwareRasterUiRenderAdapter(
    std::vector<RasterDisplayProfile> display_profiles,
    std::vector<std::string> supported_components)
    : display_profiles_(std::move(display_profiles)),
      state_store_(std::move(supported_components)) {}

const RasterDisplayProfile* SoftwareRasterUiRenderAdapter::find_profile(
    const std::string& id) const {
    const auto found = std::find_if(display_profiles_.begin(), display_profiles_.end(),
                                    [&](const auto& profile) {
                                        return profile.id == id;
                                    });
    return found == display_profiles_.end() ? nullptr : &*found;
}

bool SoftwareRasterUiRenderAdapter::prepare_page(const ui_runtime::UiRenderPage& page,
                                                 std::string& error) {
    const auto* profile = find_profile(page.display_profile);
    if (profile == nullptr) {
        error = "software raster adapter has no display profile: " +
                page.display_profile;
        return false;
    }
    if (profile->width < 160U || profile->height < 120U ||
        profile->width > 4096U || profile->height > 4096U ||
        profile->width > std::numeric_limits<std::size_t>::max() /
                             (static_cast<std::size_t>(profile->height) * 3U)) {
        error = "software raster display profile dimensions are invalid: " +
                page.display_profile;
        return false;
    }

    const bool authored_layout = !page.widgets.empty() &&
                                 page.widgets.front().layout.has_value();
    if (authored_layout) {
        for (const auto& widget : page.widgets) {
            if (!widget.layout.has_value()) {
                error = "software raster page mixes authored and automatic layouts";
                return false;
            }
            const auto rect = map_layout(*widget.layout, profile->width, profile->height);
            if (!pixel_rect_fits(rect, profile->width, profile->height)) {
                error = "software raster widget layout maps outside display or to zero pixels: " +
                        widget.widget_id;
                return false;
            }
        }
    } else if (!page.widgets.empty()) {
        const auto widget_count = static_cast<std::uint32_t>(page.widgets.size());
        const auto columns = std::min<std::uint32_t>(3U, widget_count);
        const auto rows = (widget_count + columns - 1U) / columns;
        const auto header_height = std::max<std::uint32_t>(48U, profile->height / 8U);
        const auto margin = std::max<std::uint32_t>(12U, profile->width / 64U);
        if (profile->height <= header_height + 2U * margin +
                                   (rows - 1U) * margin) {
            error = "software raster display profile cannot fit page widgets: " +
                    page.display_profile;
            return false;
        }
        const auto cell_height = (profile->height - header_height - 2U * margin -
                                  (rows - 1U) * margin) / rows;
        if (cell_height < 48U) {
            error = "software raster display profile has insufficient widget height: " +
                    page.display_profile;
            return false;
        }
    }
    if (!state_store_.prepare_page(page, error)) {
        return false;
    }
    prepared_profile_ = profile;
    return true;
}

void SoftwareRasterUiRenderAdapter::leave_page(const std::string& from_page_id,
                                               const std::string& to_page_id) {
    state_store_.leave_page(from_page_id, to_page_id);
    active_profile_ = nullptr;
    width_ = 0U;
    height_ = 0U;
    pixels_.clear();
    widget_regions_.clear();
    last_error_.clear();
}

void SoftwareRasterUiRenderAdapter::enter_page(const std::string& page_id) {
    state_store_.enter_page(page_id);
    active_profile_ = prepared_profile_;
    prepared_profile_ = nullptr;
    last_error_ = state_store_.last_error();
    render_frame();
}

void SoftwareRasterUiRenderAdapter::update_widget(
    const core::WidgetRenderState& state) {
    state_store_.update_widget(state);
    last_error_ = state_store_.last_error();
    if (last_error_.empty()) {
        render_frame();
    }
}

void SoftwareRasterUiRenderAdapter::render_frame() {
    widget_regions_.clear();
    const auto* page = state_store_.active_page();
    if (page == nullptr || active_profile_ == nullptr) {
        width_ = 0U;
        height_ = 0U;
        pixels_.clear();
        return;
    }

    width_ = active_profile_->width;
    height_ = active_profile_->height;
    const auto palette = palette_for(*page);
    Canvas canvas(width_, height_, pixels_);
    canvas.clear(palette.background);

    const auto header_height = std::max<std::uint32_t>(48U, height_ / 8U);
    canvas.fill_rect(0U, 0U, width_, header_height, palette.surface);
    const auto* title = find_text_resource(*page, page->title_resource_id);
    if (page->font.has_value() && title != nullptr) {
        draw_bitmap_text(canvas, *page->font, title->text,
                         width_ / 20U, header_height / 8U,
                         width_ * 3U / 5U, header_height * 3U / 4U,
                         palette.foreground);
    } else {
        draw_fingerprint(canvas, title_seed(*page), width_ / 20U, header_height / 4U,
                         width_ * 2U / 5U, header_height / 2U, palette.foreground);
    }

    const auto widget_count = static_cast<std::uint32_t>(page->widgets.size());
    if (widget_count == 0U) {
        return;
    }

    if (page->widgets.front().layout.has_value()) {
        for (const auto& definition : page->widgets) {
            const auto rect = map_layout(*definition.layout, width_, height_);
            widget_regions_.push_back({definition.widget_id, definition.component_type,
                                       rect.x, rect.y, rect.width, rect.height});
            const auto* label = find_text_resource(*page, definition.label_resource_id);
            draw_widget(canvas, definition,
                        state_store_.widget_state(definition.widget_id),
                        rect.x, rect.y, rect.width, rect.height, palette,
                        page->font.has_value() ? &*page->font : nullptr,
                        label == nullptr ? nullptr : &label->text);
        }
        return;
    }

    const auto columns = std::min<std::uint32_t>(3U, widget_count);
    const auto rows = (widget_count + columns - 1U) / columns;
    const auto margin = std::max<std::uint32_t>(12U, width_ / 64U);
    const auto gap = margin;
    const auto content_y = header_height + margin;
    const auto available_width = width_ - 2U * margin - (columns - 1U) * gap;
    const auto available_height = height_ - content_y - margin - (rows - 1U) * gap;
    const auto cell_width = available_width / columns;
    const auto cell_height = available_height / rows;

    for (std::uint32_t index = 0U; index < widget_count; ++index) {
        const auto row = index / columns;
        const auto column = index % columns;
        const auto x = margin + column * (cell_width + gap);
        const auto y = content_y + row * (cell_height + gap);
        const auto& definition = page->widgets[index];
        widget_regions_.push_back({definition.widget_id, definition.component_type,
                                   x, y, cell_width, cell_height});
        const auto* label = find_text_resource(*page, definition.label_resource_id);
        draw_widget(canvas, definition, state_store_.widget_state(definition.widget_id),
                    x, y, cell_width, cell_height, palette,
                    page->font.has_value() ? &*page->font : nullptr,
                    label == nullptr ? nullptr : &label->text);
    }
}

const RasterWidgetRegion* SoftwareRasterUiRenderAdapter::widget_region(
    const std::string& widget_id) const {
    const auto found = std::find_if(
        widget_regions_.begin(), widget_regions_.end(),
        [&](const auto& region) { return region.widget_id == widget_id; });
    return found == widget_regions_.end() ? nullptr : &*found;
}

const RasterWidgetRegion* SoftwareRasterUiRenderAdapter::hit_test(
    const std::int32_t x, const std::int32_t y) const {
    const auto found = std::find_if(
        widget_regions_.rbegin(), widget_regions_.rend(),
        [&](const auto& region) { return region.contains(x, y); });
    return found == widget_regions_.rend() ? nullptr : &*found;
}

std::uint64_t SoftwareRasterUiRenderAdapter::frame_hash() const {
    std::uint64_t hash = 1469598103934665603ULL;
    for (unsigned shift = 0U; shift < 32U; shift += 8U) {
        hash = fnv1a_append(hash,
                            static_cast<std::uint8_t>((width_ >> shift) & 0xFFU));
        hash = fnv1a_append(hash,
                            static_cast<std::uint8_t>((height_ >> shift) & 0xFFU));
    }
    for (const auto byte : pixels_) {
        hash = fnv1a_append(hash, byte);
    }
    return hash;
}

std::string SoftwareRasterUiRenderAdapter::frame_hash_hex() const {
    std::ostringstream output;
    output << std::hex << std::setfill('0') << std::setw(16) << frame_hash();
    return output.str();
}

std::vector<std::uint8_t> SoftwareRasterUiRenderAdapter::ppm_bytes() const {
    if (width_ == 0U || height_ == 0U || pixels_.empty()) {
        return {};
    }
    const auto header = "P6\n" + std::to_string(width_) + " " +
                        std::to_string(height_) + "\n255\n";
    std::vector<std::uint8_t> result;
    result.reserve(header.size() + pixels_.size());
    result.insert(result.end(), header.begin(), header.end());
    result.insert(result.end(), pixels_.begin(), pixels_.end());
    return result;
}

bool SoftwareRasterUiRenderAdapter::write_ppm(const std::string& path,
                                              std::string& error) const {
    const auto bytes = ppm_bytes();
    if (bytes.empty()) {
        error = "software raster adapter has no active frame";
        return false;
    }
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output) {
        error = "cannot open raster output: " + path;
        return false;
    }
    output.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    if (!output) {
        error = "cannot write raster output: " + path;
        return false;
    }
    return true;
}

}  // namespace hmi::ports::pc
