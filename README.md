# WebSocket Client (Linux)

基于 [libwebsockets](https://libwebsockets.org/) + [mbedTLS](https://github.com/Mbed-TLS/mbedtls) 的 Linux 平台 WSS（WebSocket Secure）客户端实现。

## 项目简介

本项目实现了一个完整的 WebSocket Secure（WSS）客户端，涵盖从 DNS 解析、TCP 连接、TLS 握手、HTTP 升级到 WebSocket 数据收发的完整协议栈。适用于嵌入式系统、IoT 设备及需要安全实时通信的服务端应用。

## 项目结构

```
websocket_client_linux/
├── CMakeLists.txt                  # CMake 构建配置
├── ws_client.c                     # 主程序（WSS 客户端示例）
├── analyze_libwebsockets.sh        # 静态库分析脚本
├── libwebsockets_analysis.txt      # 编译产物大小分析报告
├── lws_optimization_analysis.md   # libwebsockets 裁剪优化分析
├── libwebosockets/                 # libwebsockets 源码（v4.5.2，精简版）
│   ├── include/                    # 公共头文件
│   └── src/                        # 源代码（63 个 .c 文件）
│       ├── core/                   # 核心基础设施
│       ├── core-net/               # 网络层（客户端连接管理）
│       ├── event-libs/poll/        # 基于 poll() 的事件循环
│       ├── roles/                  # 协议角色（WS / HTTP / Raw Socket）
│       ├── plat/unix/              # UNIX/Linux 平台层
│       ├── tls/mbedtls/            # mbedTLS TLS 集成
│       ├── system/async-dns/       # 异步 DNS 解析
│       └── misc/                   # 工具类（Base64、SHA-1 等）
└── external/
    └── mbedtls/                    # mbedTLS 密码学库头文件
```

## 依赖

| 依赖 | 说明 |
|------|------|
| libwebsockets v4.5.2 | WebSocket 协议栈（随源码附带） |
| mbedTLS | TLS/SSL 加密（随源码附带头文件，需单独编译） |
| CMake >= 3.10 | 构建系统 |
| GCC / Clang（支持 C99） | C 编译器 |
| pthread | POSIX 线程库（系统自带） |

## 构建

```bash
mkdir build && cd build
cmake ..
make
```

构建产物：
- `libwebsockets.a` — libwebsockets 静态库（约 526 KB）
- `ws_client` — WSS 客户端可执行文件

## 运行

### 前置条件

1. 服务端在 `127.0.0.1:8443` 监听并支持 WSS
2. CA 证书文件放置于：

```
$HOME/certs/my_ca.pem
```

### 启动客户端

```bash
./ws_client
```

示例输出：

```
[C CLIENT] Starting event loop...
[C CLIENT] Connected!
[C CLIENT] Received: <来自服务端的消息>
[C CLIENT] Connection closed
```

## 核心实现

[ws_client.c](ws_client.c) 为主程序入口，约 94 行，演示了标准的 libwebsockets 回调驱动模式：

| 回调事件 | 说明 |
|----------|------|
| `LWS_CALLBACK_CLIENT_ESTABLISHED` | 连接建立 |
| `LWS_CALLBACK_CLIENT_RECEIVE` | 接收到数据 |
| `LWS_CALLBACK_CLIENT_WRITEABLE` | 可写事件（发送数据） |
| `LWS_CALLBACK_CLIENT_CONNECTION_ERROR` | 连接失败 |
| `LWS_CALLBACK_CLOSED` | 连接关闭 |

连接参数配置：
- **服务端地址**：`127.0.0.1:8443`
- **TLS 模式**：启用（`LWS_SERVER_OPTION_DO_SSL_GLOBAL_INIT`）
- **CA 证书**：`$HOME/certs/my_ca.pem`（用于验证服务端证书）
- **事件循环超时**：1 秒

## WSS 通信流程

```
lws_create_context()          ← 初始化上下文 & TLS
        ↓
lws_client_connect_via_info() ← 创建 WSI 连接对象
        ↓
TCP 连接建立                   ← 非阻塞 socket + poll()
        ↓
TLS 握手                       ← mbedTLS X.509 证书验证
        ↓
HTTP Upgrade (→ WebSocket)    ← Sec-WebSocket-Key/Accept 握手
        ↓
WebSocket 数据收发             ← 帧封装 / 解析（含掩码）
        ↓
连接关闭                       ← Close 帧 + TLS shutdown
```

## 架构特点

- **非阻塞 I/O**：基于 POSIX `poll()` 的事件驱动架构
- **回调驱动**：应用逻辑响应 WebSocket 生命周期事件
- **单一事件循环**：`lws_service()` 驱动所有 I/O
- **透明 TLS**：通过 mbedTLS 完成证书验证与加密传输
- **模块化角色**：HTTP/1.1、WebSocket、Raw Socket 协议角色解耦

## 编译产物大小分析

运行以下脚本查看静态库中各模块的编译大小：

```bash
bash analyze_libwebsockets.sh
```

详细分析结果见 [libwebsockets_analysis.txt](libwebsockets_analysis.txt)。关于裁剪优化的深度分析见 [lws_optimization_analysis.md](lws_optimization_analysis.md)。

## 相关技术

- [WebSocket 协议 RFC 6455](https://www.rfc-editor.org/rfc/rfc6455)
- [libwebsockets 官方文档](https://libwebsockets.org/lws-api-doc-main/html/)
- [mbedTLS 文档](https://mbed-tls.readthedocs.io/)
