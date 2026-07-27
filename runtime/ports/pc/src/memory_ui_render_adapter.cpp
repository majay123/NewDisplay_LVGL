#include "hmi/ports/pc/memory_ui_render_adapter.hpp"

#include <algorithm>
#include <sstream>
#include <utility>

namespace hmi::ports::pc {

MemoryUiRenderAdapter::MemoryUiRenderAdapter(
    std::vector<std::string> supported_components)
    : supported_components_(supported_components.begin(), supported_components.end()) {}

bool MemoryUiRenderAdapter::prepare_page(const ui_runtime::UiRenderPage& page,
                                         std::string& error) {
    if (page.page_id.empty() || page.display_profile.empty()) {
        error = "render page requires id and display profile";
        return false;
    }

    std::set<std::string> widget_ids;
    bool has_layout = false;
    bool has_widget_without_layout = false;
    for (const auto& widget : page.widgets) {
        if (widget.widget_id.empty() || widget.component_type.empty()) {
            error = "render widget requires id and component type";
            return false;
        }
        if (!widget_ids.insert(widget.widget_id).second) {
            error = "duplicate render widget id: " + widget.widget_id;
            return false;
        }
        if (supported_components_.find(widget.component_type) ==
            supported_components_.end()) {
            error = "PC render adapter does not support component: " +
                    widget.component_type;
            return false;
        }
        if (!widget.layout.has_value()) {
            has_widget_without_layout = true;
            continue;
        }
        has_layout = true;
        const auto& layout = *widget.layout;
        if (layout.x_percent > 99U || layout.y_percent > 99U ||
            layout.width_percent == 0U || layout.width_percent > 100U ||
            layout.height_percent == 0U || layout.height_percent > 100U ||
            layout.x_percent + layout.width_percent > 100U ||
            layout.y_percent + layout.height_percent > 100U) {
            error = "render widget has invalid normalized layout: " + widget.widget_id;
            return false;
        }
    }
    if (has_layout && has_widget_without_layout) {
        error = "render page cannot mix authored and automatic widget layouts";
        return false;
    }

    std::set<std::string> resource_ids;
    for (const auto& text : page.texts) {
        if (text.resource_id.empty() || !resource_ids.insert(text.resource_id).second) {
            error = "duplicate or empty render text resource id";
            return false;
        }
    }
    for (const auto& resource_id : page.verified_binary_resource_ids) {
        if (resource_id.empty() || !resource_ids.insert(resource_id).second) {
            error = "duplicate or empty render binary resource id";
            return false;
        }
    }
    if (page.font.has_value()) {
        const auto& font = *page.font;
        if (font.resource_id.empty() || font.cell_width == 0U ||
            font.cell_height == 0U || font.baseline == 0U ||
            font.baseline > font.cell_height || font.glyphs.empty()) {
            error = "render bitmap font metadata is invalid";
            return false;
        }
        if (!resource_ids.insert(font.resource_id).second) {
            error = "duplicate or empty render bitmap font resource id";
            return false;
        }
    }
    if (!page.title_resource_id.empty()) {
        const auto title = std::find_if(
            page.texts.begin(), page.texts.end(), [&](const auto& resource) {
                return resource.resource_id == page.title_resource_id;
            });
        if (title == page.texts.end()) {
            error = "render page title is not a prepared text resource: " +
                    page.title_resource_id;
            return false;
        }
    }
    for (const auto& widget : page.widgets) {
        if (widget.label_resource_id.empty()) {
            continue;
        }
        const auto label = std::find_if(
            page.texts.begin(), page.texts.end(), [&](const auto& resource) {
                return resource.resource_id == widget.label_resource_id;
            });
        if (label == page.texts.end()) {
            error = "render widget label is not a prepared text resource: " +
                    widget.label_resource_id;
            return false;
        }
    }

    prepared_page_ = page;
    lifecycle_events_.push_back("prepare:" + page.page_id);
    return true;
}

void MemoryUiRenderAdapter::leave_page(const std::string& from_page_id,
                                       const std::string& to_page_id) {
    lifecycle_events_.push_back("leave:" + from_page_id + "->" + to_page_id);
    if (active_page_.has_value() && active_page_->page_id == from_page_id) {
        active_page_.reset();
        widget_states_.clear();
        widget_update_counts_.clear();
    }
}

void MemoryUiRenderAdapter::enter_page(const std::string& page_id) {
    if (!prepared_page_.has_value() || prepared_page_->page_id != page_id) {
        last_error_ = "render adapter has no matching prepared page: " + page_id;
        return;
    }
    active_page_ = std::move(prepared_page_);
    prepared_page_.reset();
    widget_states_.clear();
    widget_update_counts_.clear();
    last_error_.clear();
    lifecycle_events_.push_back("enter:" + page_id);
}

void MemoryUiRenderAdapter::update_widget(const core::WidgetRenderState& state) {
    if (!active_page_.has_value()) {
        last_error_ = "widget update received without an active page: " + state.widget_id;
        return;
    }
    const auto widget = std::find_if(
        active_page_->widgets.begin(), active_page_->widgets.end(),
        [&](const auto& definition) { return definition.widget_id == state.widget_id; });
    if (widget == active_page_->widgets.end()) {
        last_error_ = "widget update targets a widget outside the active page: " +
                      state.widget_id;
        return;
    }
    if (widget->component_type != state.component_type) {
        last_error_ = "widget update component type mismatch: " + state.widget_id;
        return;
    }
    last_error_.clear();
    widget_states_[state.widget_id] = state;
    ++widget_update_counts_[state.widget_id];
}

const ui_runtime::UiRenderPage* MemoryUiRenderAdapter::active_page() const {
    return active_page_.has_value() ? &*active_page_ : nullptr;
}

const core::WidgetRenderState* MemoryUiRenderAdapter::widget_state(
    const std::string& widget_id) const {
    const auto found = widget_states_.find(widget_id);
    return found == widget_states_.end() ? nullptr : &found->second;
}

const std::string* MemoryUiRenderAdapter::text(const std::string& resource_id) const {
    if (!active_page_.has_value()) {
        return nullptr;
    }
    const auto found = std::find_if(active_page_->texts.begin(), active_page_->texts.end(),
                                    [&](const auto& resource) {
                                        return resource.resource_id == resource_id;
                                    });
    return found == active_page_->texts.end() ? nullptr : &found->text;
}

std::size_t MemoryUiRenderAdapter::widget_update_count(
    const std::string& widget_id) const {
    const auto found = widget_update_counts_.find(widget_id);
    return found == widget_update_counts_.end() ? 0U : found->second;
}

std::string MemoryUiRenderAdapter::snapshot() const {
    if (!active_page_.has_value()) {
        return "PAGE\t<none>\n";
    }
    std::ostringstream output;
    output << "PAGE\t" << active_page_->page_id << '\t'
           << active_page_->display_profile << '\n';
    if (!active_page_->title_resource_id.empty()) {
        output << "TITLE\t" << active_page_->title_resource_id << '\n';
    }
    if (active_page_->font.has_value()) {
        output << "FONT\t" << active_page_->font->resource_id << '\t'
               << active_page_->font->glyphs.size() << '\n';
    }
    for (const auto& text_resource : active_page_->texts) {
        output << "TEXT\t" << text_resource.resource_id << '\t'
               << text_resource.text.size() << '\n';
    }
    for (const auto& widget : active_page_->widgets) {
        output << "WIDGET\t" << widget.widget_id << '\t' << widget.component_type;
        if (!widget.label_resource_id.empty()) {
            output << "\tLABEL=" << widget.label_resource_id;
        }
        if (widget.layout.has_value()) {
            output << "\tLAYOUT=" << widget.layout->x_percent << ','
                   << widget.layout->y_percent << ','
                   << widget.layout->width_percent << ','
                   << widget.layout->height_percent;
        }
        const auto state = widget_states_.find(widget.widget_id);
        if (state != widget_states_.end()) {
            output << '\t' << core::format_widget_render_state(state->second);
        } else {
            output << "\t<unrendered>";
        }
        output << '\n';
    }
    return output.str();
}

}  // namespace hmi::ports::pc
