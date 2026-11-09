# 已撤回的客户端 opcode shim 实验

`client-opcode-shim.patch` 仅为研究归档，**不要应用或构建部署**。
它尝试保留服务端私有 set_position，再在客户端偏移 opcode，未通过桌面验收，已撤回。

简单偏移会使 libwayland 使用错误的本地请求签名进行序列化；还未处理所有 marshal 入口，
按 method_count 判断私有/标准也不可靠。客户端 header 的内部布局同样不是稳定 ABI。
生产 `tools/libwfix.c`、`tools/wfix-client.c` 和已有二进制保持本次实验前版本。
桌面恢复和后续待办见 `docs/external-display-copy.md`。
