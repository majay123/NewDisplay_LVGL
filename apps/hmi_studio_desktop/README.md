# 按摩椅 HMI Studio 桌面上位机

用户入口是独立桌面应用，不要求手动启动服务或打开外部浏览器。

~~~text
macOS .app / Windows .exe
  -> 原生应用窗口中的 WKWebView / WebView2
  -> 仅监听 127.0.0.1 随机端口的 Studio 核心
  -> StudioApp / UiPackageTool
  -> 工程 DSL、UI IR v4、HMI_UI_BUNDLE.uipkg
~~~

桌面宿主只负责窗口、文件选择、下载、进程生命周期和本机 URL 隔离。页面仍只能使用公共 UI 语义；真实 UART、对象字节、命令字、Profile 映射和硬件控制没有被加入桌面层。

## macOS

构建：

~~~sh
./scripts/build_hmi_studio_desktop_macos.sh
~~~

产物：

~~~text
build/desktop/macos/MassageChairHMIStudio.app
build/desktop/macos/MassageChairHMIStudio-macos-arm64.zip
~~~

双击该应用，或运行：

~~~sh
./scripts/run_hmi_studio_desktop_macos.sh
~~~

默认工程第一次启动时从 examples/itsu_ui 复制到：

~~~text
~/Library/Application Support/MassageChairHMIStudio/workspace
~~~

默认输出：

~~~text
~/Library/Application Support/MassageChairHMIStudio/output
~~~

当前 macOS 开发包依赖 Python 3.9+。宿主按以下顺序寻找：--python、HMI_STUDIO_PYTHON、App 内嵌 Python（若后续加入）、Homebrew、/usr/bin/python3、pyenv/PATH。缺失时显示原生错误，不会静默退出。

命令行自检：

~~~sh
HMI_STUDIO_HOME="$PWD/build/desktop/selftest-home" \
  "build/desktop/macos/MassageChairHMIStudio.app/Contents/MacOS/MassageChairHMIStudio" \
  --self-test
~~~

## Windows

要求：

- Windows 10/11；
- Visual Studio 2022 或 .NET 8 SDK；
- Microsoft Edge WebView2 Runtime；
- Python 3.9+；
- 首次还原 Microsoft.Web.WebView2 NuGet 包时需要可用包源。

在 Developer Command Prompt for VS 2022 或 PowerShell 中：

~~~powershell
.\scripts\build_hmi_studio_desktop_windows.bat win-x64
~~~

产物：

~~~text
build\desktop\windows\win-x64\MassageChairHMIStudio.exe
~~~

运行：

~~~powershell
.\scripts\run_hmi_studio_desktop_windows.bat
~~~

ARM64 Windows 可传 win-arm64。Windows 源码和构建入口已建立；截至 2026-07-25 尚未在 Windows 实机执行编译和可见窗口验收，不能把 macOS 结果冒充为 Windows 验证。

## 参数和目录覆盖

两端宿主支持：

~~~text
--project <目录>
--output <目录>
--template <目录>
--python <解释器路径>
~~~

还可设置：

~~~text
HMI_STUDIO_HOME      覆盖默认工作区/输出/日志根目录
HMI_STUDIO_PYTHON    指定 Python 3.9+ 解释器
~~~

核心服务固定绑定 127.0.0.1，端口传 0 由系统分配；宿主只允许 WebView 导航到该本机 origin。窗口退出时终止子进程，避免残留后台服务。
