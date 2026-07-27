# Protocol Adapter 边界

阶段 A 仅提供 `IProtocolAdapter` 接口，不提供任何真实对象 ID、对象长度、命令字、位域、地址或安全规则映射。

创建真实实现前必须完成 `docs/contracts/chair_model_profile_evidence_v1.md`。当前 PC 闭环使用 `runtime/mock` 的语义命令，不生成或解析 UART 字节。
