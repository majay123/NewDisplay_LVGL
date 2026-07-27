#include "hmi/ui_ir/ui_navigator.hpp"

#include <algorithm>
#include <utility>

namespace hmi::ui_ir {

UiNavigator::UiNavigator(const UiDocument& document,
                         PreparePage prepare_page,
                         LeavePage leave_page,
                         EnterPage enter_page)
    : document_(document),
      prepare_page_(std::move(prepare_page)),
      leave_page_(std::move(leave_page)),
      enter_page_(std::move(enter_page)) {}

bool UiNavigator::start(std::string& error) {
    if (document_.entry_page_id.empty()) {
        error = "UI document has no entry page";
        return false;
    }
    return start(document_.entry_page_id, error);
}

bool UiNavigator::start(const std::string& page_id, std::string& error) {
    if (current_page_ != nullptr) {
        error = "UI navigator is already started";
        return false;
    }
    const auto* target = find_page(page_id);
    if (target == nullptr) {
        error = "unknown UI page: " + page_id;
        return false;
    }
    if (prepare_page_ && !prepare_page_(*target, error)) {
        error = "page preparation failed for " + page_id + ": " + error;
        return false;
    }
    if (enter_page_ && !enter_page_(*target, error)) {
        error = "page activation failed for " + page_id + ": " + error;
        return false;
    }
    current_page_ = target;
    return true;
}

bool UiNavigator::navigate(const std::string& page_id, std::string& error) {
    if (current_page_ == nullptr) {
        error = "UI navigator has not started";
        return false;
    }
    const auto* target = find_page(page_id);
    if (target == nullptr) {
        error = "unknown UI page: " + page_id;
        return false;
    }
    if (target == current_page_) {
        return true;
    }
    if (prepare_page_ && !prepare_page_(*target, error)) {
        error = "page preparation failed for " + page_id + ": " + error;
        return false;
    }
    if (leave_page_) {
        leave_page_(*current_page_, *target);
    }
    if (enter_page_ && !enter_page_(*target, error)) {
        error = "page activation failed for " + page_id + ": " + error;
        return false;
    }
    current_page_ = target;
    return true;
}

const UiPage* UiNavigator::find_page(const std::string& page_id) const {
    const auto it = std::find_if(document_.pages.begin(), document_.pages.end(),
                                 [&](const auto& page) { return page.id == page_id; });
    return it == document_.pages.end() ? nullptr : &*it;
}

}  // namespace hmi::ui_ir
