# 按摩椅 HMI Studio

阶段 A 低代码作者工具。面向用户的主入口已经改为独立桌面上位机：macOS 使用原生 WKWebView 宿主，Windows 使用 WinForms + WebView2 宿主；用户不需要手动启动服务或打开外部浏览器。两端共用同一 Python StudioApp、UiPackageTool、静态编辑器和工程格式。

## 桌面程序启动

macOS：

~~~sh
./scripts/build_hmi_studio_desktop_macos.sh
./scripts/run_hmi_studio_desktop_macos.sh
~~~

产物为 build/desktop/macos/MassageChairHMIStudio.app。

Windows PowerShell 或 Developer Command Prompt：

~~~powershell
.\scripts\build_hmi_studio_desktop_windows.bat win-x64
.\scripts\run_hmi_studio_desktop_windows.bat
~~~

产物为 build\desktop\windows\win-x64\MassageChairHMIStudio.exe。Windows 源码和构建入口已建立，但截至 2026-07-25 尚未在 Windows 实机编译和可见窗口验收。

默认桌面工程第一次启动时从 examples/itsu_ui 复制到用户应用数据目录；不会直接改写示例源工程。桌面宿主支持 --project、--output、--template、--python，以及 HMI_STUDIO_HOME、HMI_STUDIO_PYTHON。详细说明见 apps/hmi_studio_desktop/README.md。

## 外部浏览器开发入口

以下脚本保留用于前端调试，不再是面向用户的主要入口：

~~~sh
./scripts/run_hmi_studio.sh --project examples/itsu_ui --output build/itsu_ui_output --port 8766
~~~

~~~powershell
.\scripts\run_hmi_studio.bat --project examples\itsu_ui --output build\itsu_ui_output --port 8766
~~~

服务只绑定 127.0.0.1。传 --no-browser 可禁止自动打开浏览器；桌面宿主始终使用随机端口和 --no-browser。

## 当前可操作能力

- 页面新增、删除、切换；
- 从组件面板拖入组件；
- 画布拖动、右下角缩放；
- 编辑组件 ID、类型、文案、布局、状态字段、动作和 HOLD/RELEASE；
- 使用 JSON 编辑 `visible_if` / `enabled_if` 的受限条件树；
- 新增和编辑 UTF-8 文案；
- 上传 BDF 字体或二进制图片资源；
- 编辑 Bundle 基本信息、主字体和八角色主题颜色；
- Mock 字段面板、延迟确认和交互日志；
- 调用真实 `UiPackageTool` 校验并生成 UI IR v4 和 `.uipkg`；
- 页面视觉稿 `reference_image` 与透明导航热点 `navigate_to`；
- Widget `normal/pressed/selected/disabled` 图片资源；pointer down 立即显示 pressed，up/cancel 恢复；
- 下载 Bundle 或 ZIP 工程。

## 权限边界

Studio 只读取公共语义注册表中的 `customer_ui` 字段和动作。保存、校验和打包均递归拒绝以下类型的 DSL 键：UART、对象号、地址、命令字、字节/位、Codec 和原始帧等。

当前不存在真实椅型 Profile/UART 映射。Mock 状态和动作只用于 UI 作者预览，不代表任何真实按摩椅协议或安全规则。

## 产物

默认输出：

```text
build/hmi_studio_output/ui.ir
build/hmi_studio_output/HMI_UI_BUNDLE.uipkg
```

生成的 Bundle 仍是开发版未签名包，且 Manifest 明确为 `mock_only`、`contains_protocol_mapping=false`。
