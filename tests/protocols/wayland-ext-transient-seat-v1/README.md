# ext-transient-seat-v1

C 客户端请求临时 seat，销毁 manager 后按 ready 返回的 global 名绑定 wl_seat，
检查 seat 名称，再销毁临时对象并确认收到对应的 global_remove。
未覆盖拒绝、跨会话隔离和虚拟设备输入。
