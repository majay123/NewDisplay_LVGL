#pragma once

#include "hmi/ui_ir/ui_document.hpp"

#include <functional>
#include <string>

namespace hmi::ui_ir {

// 导航器只管理已校验 UiDocument 中的页面 ID 和生命周期顺序。
// 它不读取 DSL、不访问资源 offset，也不提交硬件命令；安全清理由宿主回调完成。
// PreparePage 必须无副作用；只有目标页准备成功后才离开当前页。
class UiNavigator {
public:
    using PreparePage = std::function<bool(const UiPage&, std::string&)>;
    using LeavePage = std::function<void(const UiPage&, const UiPage&)>;
    using EnterPage = std::function<bool(const UiPage&, std::string&)>;

    UiNavigator(const UiDocument& document,
                PreparePage prepare_page,
                LeavePage leave_page,
                EnterPage enter_page);

    bool start(std::string& error);
    bool start(const std::string& page_id, std::string& error);
    bool navigate(const std::string& page_id, std::string& error);

    const UiPage* current_page() const { return current_page_; }
    const UiPage* find_page(const std::string& page_id) const;

private:
    const UiDocument& document_;
    PreparePage prepare_page_;
    LeavePage leave_page_;
    EnterPage enter_page_;
    const UiPage* current_page_{nullptr};
};

}  // namespace hmi::ui_ir
