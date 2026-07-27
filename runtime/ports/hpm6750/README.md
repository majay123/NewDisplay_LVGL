# HPM6750 Port（阶段 A 占位）

此目录只保留目标平台边界。阶段 A 不实现显示、触摸、SD、QSPI Flash、UART DMA 或看门狗，原因是当前尚未提供硬件工程、存储参数和真实椅型 UART 证据。

后续 Port 只能依赖 `runtime/core`、`runtime/ui_runtime`、`runtime/bundle`、`runtime/protocol` 的接口，不得把 HPM SDK、LVGL 对象或 UART 字节反向泄露到 UI 页面、Binding Engine 或 CommandArbiter。LVGL 端口必须实现平台无关 `IUiRenderAdapter`，不能要求页面解析或持有 LVGL 对象。
