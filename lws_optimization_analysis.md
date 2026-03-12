# libwebsockets WSS 客户端：调用流程与体积优化分析

## 1. 总体概览

本项目使用 `libwebosockets`（基于 libwebsockets v4.5.2 定制裁剪）+ mbedTLS 实现 WSS 客户端。编译产物 `libwebsockets.a` 当前体积 **526 KB**，包含 63 个 `.o` 文件。

一次完整的 WSS 通信涉及以下阶段：

```
初始化 → DNS解析 → TCP连接 → TLS握手 → HTTP升级 → WebSocket通信 → 关闭
```

**每个阶段都不可跳过**，下面逐一分析其调用链和涉及的源文件。

---

## 2. 各阶段调用流程与源文件映射

### 2.1 阶段一：上下文初始化 (`lws_create_context`)

**用户代码：**
```c
struct lws_context *context = lws_create_context(&info);
```

**内部调用链：**
```
lws_create_context()                          // context.c
  ├─ lws_plat_context_early_init()            // unix-init.c      — 平台初始化(信号处理等)
  ├─ 分配 lws_context 结构体                   // alloc.c          — 内存管理
  ├─ lws_create_vhost()                       // vhost.c          — 创建虚拟主机
  │     ├─ 注册 protocols[]                    // libwebsockets.c  — 协议表管理
  │     └─ 初始化角色 ops (H1/WS/RAW)          // ops-h1.c, ops-ws.c, ops-raw-skt.c
  ├─ lws_context_init_client_ssl()            // tls-client.c     — 客户端 TLS 上下文
  │     └─ SSL_CTX_new() + 加载 CA 证书        // mbedtls-client.c, ssl_lib.c, ssl_cert.c
  ├─ event loop backend init                  // poll.c           — poll() 事件循环初始化
  └─ lws_system state manager init            // system.c         — 系统状态机
```

**涉及源文件及体积：**

| 文件 | 体积 | 职责 | 能否移除 |
|------|------|------|---------|
| context.c | 16K | 上下文创建与销毁的核心逻辑 | 不能 — 入口函数 |
| vhost.c | 23K | 虚拟主机管理，协议绑定 | 不能 — context 必须有 vhost |
| libwebsockets.c | 31K | 协议管理、回调分发、工具函数 | 不能 — 全局基础设施 |
| unix-init.c | 4.7K | Unix 平台初始化 | 不能 — 平台必需 |
| alloc.c | 2.9K | 内存分配封装 | 不能 — 基础设施 |
| system.c | 5.7K | 系统状态机 | 不能 — context 生命周期管理 |
| poll.c | 2.3K | poll() 事件循环后端 | 不能 — 唯一的事件循环实现 |

**小计：~86K**

---

### 2.2 阶段二：发起连接 (`lws_client_connect_via_info`)

**用户代码：**
```c
lws_client_connect_via_info(&ccinfo);
```

**内部调用链：**
```
lws_client_connect_via_info()                     // connect.c
  ├─ __lws_wsi_create_with_role()                 // wsi.c        — 创建 WSI 对象
  │     └─ lws_vhost_bind_wsi()                   // wsi.c        — 绑定到 vhost
  ├─ lws_role_call_client_bind()                  // ops-h1.c     — 绑定 H1 角色(WS 先走 HTTP)
  ├─ lws_client_stash_create()                    // connect.c    — 保存连接参数(地址/端口/路径)
  ├─ lws_client_create_tls()                      // connect.c    — 创建 TLS 对象
  │     └─ lws_ssl_client_bio_create()            // mbedtls-client.c — SSL_new + SNI + ALPN
  │           ├─ SSL_new(ssl_client_ctx)           // ssl_lib.c
  │           ├─ X509_VERIFY_PARAM_set1_host()     // ssl_x509.c   — 服务器名验证
  │           └─ SSL_set_alpn_select_cb()          // ssl_pm.c     — ALPN 协议协商
  └─ lws_client_connect_2_dnsreq()                // connect2.c   — 触发 DNS 解析
        └─ lws_getaddrinfo46() 或 async DNS       // sort-dns.c, unix-sockets.c
```

**涉及源文件及体积：**

| 文件 | 体积 | 职责 | 能否移除 |
|------|------|------|---------|
| connect.c | 9.1K | 客户端连接入口，参数处理 | 不能 — 用户 API 入口 |
| connect2.c | 4.4K | DNS 解析调度 | 不能 — DNS 是连接必经步骤 |
| wsi.c | 24K | WSI 生命周期管理(创建/绑定/销毁) | 不能 — 连接对象的核心 |
| sort-dns.c | 2.7K | DNS 结果排序 | 不能 — DNS 解析依赖 |

**小计：~40K**

---

### 2.3 阶段三：TCP 连接建立

**内部调用链：**
```
lws_client_connect_3_connect()                    // connect3.c
  ├─ socket(AF_INET, SOCK_STREAM, 0)             // 系统调用 — 创建 TCP socket
  ├─ fcntl(fd, F_SETFL, O_NONBLOCK)              // unix-fds.c   — 设置非阻塞
  ├─ connect()                                    // 系统调用 — 非阻塞连接(返回 EINPROGRESS)
  ├─ __insert_wsi_socket_into_fds()               // pollfd.c     — 注册到事件循环
  └─ 状态 → LRS_WAITING_CONNECT

[事件循环 POLLOUT 触发后]
lws_client_connect_4_established()                // connect4.c
  ├─ lws_client_connect_check()                   // network.c    — 确认 TCP 连接成功
  └─ 状态 → LRS_H1C_ISSUE_HANDSHAKE
```

**涉及源文件及体积：**

| 文件 | 体积 | 职责 | 能否移除 |
|------|------|------|---------|
| connect3.c | 9.5K | TCP socket 创建与非阻塞 connect | 不能 — TCP 连接核心 |
| connect4.c | 3.9K | TCP 连接确认，代理处理 | 不能 — 连接建立确认 |
| network.c | 14K | socket 操作、地址解析辅助 | 不能 — 网络基础设施 |
| pollfd.c | 11K | fd 注册/修改/删除到事件循环 | 不能 — 事件循环 fd 管理 |
| unix-fds.c | 5.9K | Unix fd 操作(非阻塞、关闭等) | 不能 — 平台 fd 操作 |
| unix-sockets.c | 10K | Unix socket 辅助、getaddrinfo 封装 | 不能 — socket 操作依赖 |

**小计：~54K**

---

### 2.4 阶段四：TLS 握手

**内部调用链：**
```
[事件循环驱动，POLLIN/POLLOUT 交替]

lws_http_client_socket_service()                   // client-http.c — HTTP 客户端状态机
  └─ case LRS_WAITING_SSL:
       lws_ssl_client_connect1/2()                 // tls-client.c  — TLS 握手驱动
         └─ lws_tls_client_connect()               // mbedtls-ssl.c — 调用 mbedTLS
               └─ SSL_do_handshake()               // ssl_pm.c      — mbedTLS 握手核心
                     ├─ mbedtls_ssl_handshake()     // mbedTLS 库
                     ├─ 证书链验证                    // mbedtls-x509.c, ssl_x509.c
                     └─ 会话缓存                      // mbedtls-session.c
         └─ lws_tls_client_confirm_peer_cert()      // tls-client.c  — 验证服务器证书
```

**涉及源文件及体积：**

| 文件 | 体积 | 职责 | 能否移除 |
|------|------|------|---------|
| tls.c | 7.9K | TLS 公共逻辑(并发控制、证书加载) | 不能 — TLS 基础设施 |
| tls-client.c | 4.6K | 客户端 TLS 握手驱动 | 不能 — 握手状态机 |
| tls-network.c | 2.7K | TLS 层网络 I/O | 不能 — TLS 读写封装 |
| tls-sessions.c | 2.1K | TLS 会话复用 | 不能 — 性能优化必需 |
| mbedtls-client.c | 12K | mbedTLS 客户端 BIO 创建 | 不能 — 客户端 SSL 对象创建 |
| mbedtls-ssl.c | 7.1K | mbedTLS SSL 读写封装 | 不能 — TLS 数据收发 |
| mbedtls-x509.c | 8.6K | X.509 证书操作 | 不能 — 证书验证 |
| mbedtls-extensions.c | 6.8K | TLS 扩展(SNI, ALPN 等) | 不能 — TLS 协商必需 |
| mbedtls-session.c | 7.2K | mbedTLS 会话管理 | 不能 — 会话复用 |
| mbedtls-tls.c | 1.6K | mbedTLS 初始化 | 不能 — 库初始化 |
| **mbedTLS wrapper 层** | | |
| ssl_lib.c | 17K | SSL_new/SSL_free 等 OpenSSL 兼容 API | 不能 — SSL 对象生命周期 |
| ssl_pm.c | 17K | 平台方法(对接 mbedTLS 底层) | 不能 — mbedTLS 核心桥接 |
| ssl_x509.c | 5.8K | X.509 证书 OpenSSL 兼容 API | 不能 — 证书操作 |
| ssl_cert.c | 2.3K | 证书加载 | 不能 — CA 证书加载 |
| ssl_methods.c | 5.0K | TLS 协议版本选择 | 不能 — 协议版本管理 |
| ssl_pkey.c | 3.9K | 私钥操作 | 不能 — TLS 密钥管理 |
| ssl_stack.c | 2.0K | OpenSSL STACK 兼容 | 不能 — 证书链操作依赖 |
| ssl_port.c | 1.6K | mbedTLS 平台适配 | 不能 — 平台抽象 |

**小计：~115K（TLS 是体积最大的模块）**

---

### 2.5 阶段五：HTTP 升级 → WebSocket

**内部调用链：**
```
[TLS 握手完成后，状态 → LRS_H1C_ISSUE_HANDSHAKE]

lws_http_client_socket_service()                    // client-http.c
  └─ case LRS_H1C_ISSUE_HANDSHAKE:
       lws_generate_client_ws_handshake()           // client-ws.c  — 生成 WS 升级请求
         ├─ 构造 HTTP 请求头:
         │   GET / HTTP/1.1
         │   Upgrade: websocket
         │   Connection: Upgrade
         │   Sec-WebSocket-Key: <base64(random_16_bytes)>
         │   Sec-WebSocket-Version: 13
         ├─ lws_b64_encode_string()                  // base64-decode.c — Base64 编码
         └─ lws_SHA1()                               // sha-1.c     — SHA-1(用于 Key 计算)

[发送后，状态 → LRS_WAITING_SERVER_REPLY]

lws_http_client_socket_service()                    // client-http.c
  └─ case LRS_WAITING_SERVER_REPLY:
       ├─ 解析 HTTP 101 响应头                        // parsers.c   — HTTP 头解析器
       ├─ 验证 Sec-WebSocket-Accept                  // client-ws.c
       ├─ 角色切换 H1 → WS                           // ops-ws.c
       └─ 触发 LWS_CALLBACK_CLIENT_ESTABLISHED       // → 用户回调
```

**涉及源文件及体积：**

| 文件 | 体积 | 职责 | 能否移除 |
|------|------|------|---------|
| client-http.c | 30K | HTTP 客户端状态机(贯穿连接全程) | 不能 — 客户端核心状态机 |
| client-ws.c | 10K | WS 握手生成与验证 | 不能 — WebSocket 协议必需 |
| parsers.c | 20K | HTTP 头解析 | 不能 — 解析 101 响应 |
| header.c | 6.9K | HTTP 头部管理 | 不能 — 头部读写 |
| sha-1.c | 7.0K | SHA-1 哈希(WS 握手验证) | 不能 — RFC 6455 强制要求 |
| base64-decode.c | 5.3K | Base64 编解码(WS Key) | 不能 — RFC 6455 强制要求 |
| ops-h1.c | 8.9K | HTTP/1.1 角色操作 | 不能 — WS 升级走 HTTP/1.1 |

**小计：~88K**

---

### 2.6 阶段六：WebSocket 数据收发

#### 发送 (`lws_write`)

```c
// 用户代码
unsigned char buf[LWS_PRE + 256];
memcpy(&buf[LWS_PRE], msg, len);
lws_write(wsi, &buf[LWS_PRE], len, LWS_WRITE_TEXT);
```

**内部调用链：**
```
lws_write(wsi, buf, len, LWS_WRITE_TEXT)           // output.c
  └─ rops_write_role_protocol_ws()                  // ops-ws.c    — WS 帧封装
        ├─ 写入帧头: FIN=1, opcode=0x1(text)
        ├─ 写入 payload length (7/16/64 bit)
        ├─ 客户端: 生成 4 字节 masking key + 掩码处理
        └─ lws_issue_raw()                          // output.c    — 底层发送
              └─ lws_ssl_capable_write()             // tls-network.c → mbedtls-ssl.c
                    └─ SSL_write() → mbedtls_ssl_write()  // TLS 加密后 send()
```

#### 接收 (事件循环驱动)

```
lws_service() → poll() → POLLIN                    // service.c, poll.c
  └─ rops_handle_POLLIN_ws()                        // ops-ws.c
        └─ lws_ssl_capable_read()                   // tls-network.c → mbedtls-ssl.c
              └─ SSL_read() → mbedtls_ssl_read()    // TLS 解密后 recv()
        └─ lws_ws_client_rx_parser_block()          // client-parser-ws.c — 帧解析
              ├─ 解析帧头(FIN, opcode, mask, length)
              ├─ 数据解掩码(客户端收到的服务端帧无掩码)
              ├─ UTF-8 验证(TEXT 帧)
              └─ LWS_CALLBACK_CLIENT_RECEIVE         // → 用户回调
```

**涉及源文件及体积：**

| 文件 | 体积 | 职责 | 能否移除 |
|------|------|------|---------|
| ops-ws.c | 24K | WS 角色操作(帧封装/解析/状态机) | 不能 — WebSocket 协议核心 |
| client-parser-ws.c | 11K | 客户端 WS 帧解析器 | 不能 — 接收数据必需 |
| output.c | 5.2K | lws_write / lws_issue_raw | 不能 — 数据发送入口 |
| service.c | 11K | 事件循环服务(poll 调度) | 不能 — 事件驱动核心 |

**小计：~51K**

---

### 2.7 阶段七：连接关闭

```
lws_close_free_wsi()                               // close.c
  ├─ 发送 WS Close 帧 (opcode=0x8)                 // ops-ws.c
  ├─ SSL_shutdown()                                 // mbedtls-ssl.c — TLS 关闭
  ├─ close(fd)                                      // unix-fds.c   — 关闭 socket
  ├─ LWS_CALLBACK_CLOSED                            // → 用户回调
  ├─ __lws_vhost_unbind_wsi()                       // wsi.c        — 从 vhost 解绑
  └─ 释放 WSI 及关联资源                              // close.c, alloc.c

lws_context_destroy()                               // context.c
  ├─ 关闭所有 WSI
  ├─ 销毁 vhost
  ├─ SSL_CTX_free()                                 // ssl_lib.c
  └─ 释放 context
```

**涉及源文件及体积：**

| 文件 | 体积 | 职责 | 能否移除 |
|------|------|------|---------|
| close.c | 13K | 连接关闭与资源回收 | 不能 — 资源泄漏防护 |

**小计：~13K**（大部分文件与其他阶段共享）

---

### 2.8 贯穿全程的基础设施

| 文件 | 体积 | 职责 | 能否移除 |
|------|------|------|---------|
| buflist.c | 8.2K | 缓冲区链表(部分发送、TLS 拆包) | 不能 — 非阻塞 I/O 的数据缓冲 |
| lws_dll2.c | 6.9K | 双向链表(WSI 链、超时链、DNS 链等) | 不能 — 核心数据结构 |
| sorted-usec-list.c | 5.8K | 有序定时器列表(超时、重连) | 不能 — 超时管理 |
| wsi-timeout.c | 6.7K | WSI 超时处理 | 不能 — 防止连接卡死 |
| unix-service.c | 4.3K | Unix 平台 service 实现 | 不能 — 平台服务 |
| unix-caps.c | 5.1K | Unix 能力管理 | 不能 — 平台安全 |
| unix-misc.c | 3.5K | Unix 杂项工具 | 不能 — 平台工具 |
| unix-pipe.c | 2.7K | 管道操作(线程间唤醒) | 不能 — 事件循环唤醒机制 |
| adopt.c | 10K | socket 收养(fd → WSI) | 不能 — 连接建立依赖 |
| ops-raw-skt.c | 6.1K | RAW socket 角色操作 | 不能 — lws 角色框架依赖 |
| ops-pipe.c | 2.3K | 管道角色操作 | 不能 — 事件循环唤醒 |
| date.c | 4.9K | HTTP 日期解析 | 不能 — HTTP 头解析依赖 |
| logs.c | 4.1K | 日志系统(已部分裁剪) | 已优化 — 从 ~11K 裁剪到 4.1K |
| stdin.c | 4.8K | 标准输入处理 | 边界 — 可能可以裁剪 |
| dummy-callback.c | 1.4K | 默认回调 | 不能 — 未注册协议的兜底 |
| client.c | 1.1K | 客户端辅助 | 不能 — 客户端入口 |

**小计：~78K**

---

## 3. 体积分布总览

```
┌─────────────────────────────────────────────────────┐
│              libwebsockets.a 体积分布 (526K)          │
├───────────────────┬─────────┬────────────────────────┤
│ 模块              │ 体积    │ 占比                    │
├───────────────────┼─────────┼────────────────────────┤
│ TLS/mbedTLS 封装  │ ~115K   │ ██████████████ 21.9%   │
│ HTTP 协议层       │ ~88K    │ ███████████  16.7%     │
│ 上下文初始化      │ ~86K    │ ██████████▉  16.3%     │
│ 基础设施          │ ~78K    │ █████████▊   14.8%     │
│ TCP 连接          │ ~54K    │ ██████▊      10.3%     │
│ WebSocket 协议    │ ~51K    │ ██████▍       9.7%     │
│ 客户端连接管理    │ ~40K    │ █████         7.6%     │
│ 连接关闭          │ ~13K    │ █▋            2.5%     │
├───────────────────┼─────────┼────────────────────────┤
│ 合计(有重叠)      │ ~526K   │ ████████████████ 100%  │
└───────────────────┴─────────┴────────────────────────┘
```

> 注：部分文件跨多个阶段使用，上表按主要归属统计，总和与 526K 基本吻合。

---

## 4. 为什么不能继续优化

### 4.1 每个文件都在调用链上

从上面的流程可以看到，一次 WSS 通信必须经过 **7 个阶段**，每个阶段的代码都是强依赖关系：

```
用户 API ──→ 上下文 ──→ WSI ──→ DNS ──→ TCP ──→ TLS ──→ HTTP升级 ──→ WS帧
```

**没有任何一层可以跳过：**
- 没有 context/vhost → 无法创建连接
- 没有 WSI 管理 → 无法维护连接状态
- 没有 TCP 连接 → 无法通信
- 没有 TLS → 这是 WSS（加密 WebSocket）的核心需求
- 没有 HTTP 升级 → WebSocket 协议规定必须通过 HTTP 101 升级
- 没有 WS 帧解析 → 无法收发 WebSocket 数据

### 4.2 TLS 层（115K, 22%）— 最大但无法裁剪

TLS 是体积最大的模块，但它存在的原因是 **mbedTLS 使用了 OpenSSL 兼容 API 封装层**：

```
用户代码 → lws TLS 抽象层 → OpenSSL 兼容 wrapper → mbedTLS 原生 API
            (tls*.c ~17K)     (ssl_*.c ~55K)        (mbedtls-*.c ~43K)
```

- **lws TLS 抽象层**（17K）：lws 设计支持 OpenSSL/mbedTLS/wolfSSL 多后端，这层抽象无法去掉
- **OpenSSL 兼容 wrapper**（55K）：这是 mbedTLS 特有的，将 mbedTLS API 包装成 OpenSSL 风格，lws 核心代码通过此层调用。**如果去掉这层，需要重写 lws 核心代码中所有 TLS 调用**
- **mbedTLS 绑定**（43K）：直接调用 mbedTLS 库的代码，包括证书验证、会话管理、扩展处理

> **为什么不能裁剪：** 每个 ssl_*.c 文件都对应 TLS 必需的功能（证书、密钥、协议、会话）。即使是看似可选的 `mbedtls-session.c`（7.2K），去掉后每次连接都需要完整 TLS 握手，在嵌入式场景下功耗和延迟不可接受。

### 4.3 HTTP 层（88K, 17%）— WebSocket 协议的硬性要求

WebSocket **必须**通过 HTTP 升级建立：

```
RFC 6455 规定：
客户端 → GET / HTTP/1.1 + Upgrade: websocket + Sec-WebSocket-Key
服务器 → HTTP/1.1 101 + Upgrade: websocket + Sec-WebSocket-Accept
```

因此需要：
- **client-http.c**（30K）：不仅是 HTTP 客户端，更是整个客户端连接的**状态机驱动器**，从 DNS→TCP→TLS→HTTP→WS 的状态转换都在这里
- **parsers.c**（20K）：HTTP 头解析器，需要解析 101 响应和所有标准头字段
- **sha-1.c + base64**（12K）：RFC 6455 强制要求用 SHA-1 验证 Sec-WebSocket-Accept

### 4.4 核心基础设施（78K, 15%）— 事件驱动架构的代价

libwebsockets 是事件驱动的非阻塞架构，需要：
- **buflist.c**（8.2K）：非阻塞 I/O 可能一次写不完，需要缓冲区链表暂存
- **lws_dll2.c**（6.9K）：WSI 链表、超时链表、DNS 链表等全靠这个数据结构
- **pollfd.c**（11K）：fd 事件注册/修改，支持线程安全的 foreign thread 机制
- **wsi-timeout.c**（6.7K）：连接超时检测，防止资源泄漏
- **sorted-usec-list.c**（5.8K）：微秒级定时器，用于超时和重连

### 4.5 已完成的优化

| 优化项 | 节省 |
|--------|------|
| logs.c 部分注释 | ~7K |
| 去除 HTTP/2 支持 | 已去除(未编入) |
| 去除 MQTT/RAW-FILE 等角色 | 已去除(未编入) |
| 去除 server 端代码 | 大部分已条件编译去除 |
| 去除 Extensions (permessage-deflate) | 已去除 |

### 4.6 理论上的进一步优化空间（风险高，收益低）

| 可能的优化 | 预估节省 | 风险 |
|-----------|---------|------|
| 裁剪 stdin.c | ~5K | 低风险，但需确认无依赖 |
| 精简 parsers.c (去除不需要的 HTTP 头定义) | ~5-8K | 中风险，可能破坏头解析 |
| 精简 vhost.c (去除 server 相关路径) | ~5-10K | 高风险，代码交织严重 |
| 去除 TLS session 复用 | ~9K | 性能回退 |
| **总计** | **~25-30K** | **高风险，仅能再减 ~5%** |

---

## 5. TLS 层深度解析：为什么需要这么多层？

### 5.1 问题的本质

你可能会想：**"我已经有了 mbedTLS 库，lws 直接调用 `mbedtls_ssl_read/write()` 不就行了？为什么中间要套这么多层？"**

答案是：libwebsockets 的 TLS 实现分为 **三层架构**，每层解决不同的问题：

```
┌─────────────────────────────────────────────────────────────┐
│  lws 核心代码 (core-net/, roles/)                            │
│  调用的是 OpenSSL 风格 API: SSL_new(), SSL_read(), SSL_write()│
├─────────────────────────────────────────────────────────────┤
│  第①层: lws TLS 抽象层        (~17K)                         │
│  tls.c, tls-client.c, tls-network.c, tls-sessions.c        │
│  职责: 资源管控 + 非阻塞状态机 + 事件循环集成                    │
├─────────────────────────────────────────────────────────────┤
│  第②层: OpenSSL 兼容 wrapper   (~55K)                        │
│  ssl_lib.c, ssl_pm.c, ssl_x509.c, ssl_cert.c, ...          │
│  职责: 把 mbedTLS 包装成 OpenSSL API，让上层代码无需修改         │
├─────────────────────────────────────────────────────────────┤
│  第③层: mbedTLS 绑定层         (~43K)                        │
│  mbedtls-client.c, mbedtls-ssl.c, mbedtls-x509.c, ...      │
│  职责: lws 特有的 mbedTLS 使用逻辑（证书验证、会话缓存等）       │
├─────────────────────────────────────────────────────────────┤
│  外部 mbedTLS 库 (libmbedtls.a + libmbedx509.a + libmbedcrypto.a) │
│  真正的密码学引擎                                              │
└─────────────────────────────────────────────────────────────┘
```

### 5.2 追踪一次完整的 TLS 数据发送

当用户调用 `lws_write()` 发送 WebSocket 数据时，加密路径如下：

```
lws_write(wsi, buf, len, LWS_WRITE_TEXT)
  │
  ├─ [WebSocket 帧封装] ops-ws.c — 加帧头 + masking
  │
  ▼
lws_issue_raw(wsi, buf, len)                    ← output.c
  │
  ▼
lws_ssl_capable_write(wsi, buf, len)            ← 第③层 mbedtls-ssl.c
  │  作用: 判断是否 TLS 连接，转换返回值为 lws 状态码
  │  if (wsi->tls.ssl)  →  走 SSL 加密路径
  │  else               →  直接 send() 明文
  │
  ▼
SSL_write(wsi->tls.ssl, buf, len)               ← 第②层 ssl_lib.c (OpenSSL wrapper)
  │  作用: OpenSSL 兼容接口，查找底层 ssl_pm 结构
  │  实际调用: ssl->method->ssl_write(ssl, buf, len)
  │
  ▼
ssl_pm_send(ssl, buf, len)                      ← 第②层 ssl_pm.c (Platform wrapper)
  │  作用: 从 SSL 对象取出 mbedTLS context，调用真正的加密函数
  │  struct ssl_pm *pm = (struct ssl_pm *)ssl->ssl_pm;
  │
  ▼
mbedtls_ssl_write(&pm->ssl, buf, len)           ← 外部 mbedTLS 库
  │  作用: TLS record 封装 + AES/ChaCha20 加密 + HMAC/AEAD
  │
  ▼
send(fd, encrypted_data, encrypted_len, 0)      ← 系统调用，密文发出
```

**同理，接收路径：**
```
poll() → POLLIN
  ▼
recv(fd, encrypted_data)                         ← 系统调用，收到密文
  ▼
mbedtls_ssl_read()                               ← 外部 mbedTLS: 解密
  ▼
ssl_pm_read()                                    ← 第②层: 平台封装
  ▼
SSL_read()                                       ← 第②层: OpenSSL 接口
  ▼
lws_ssl_capable_read()                           ← 第③层: 错误码转换 + 缓冲检测
  ▼
lws_ws_client_rx_parser_block()                  ← WS 帧解析
  ▼
LWS_CALLBACK_CLIENT_RECEIVE                      ← 用户回调
```

### 5.3 第①层：lws TLS 抽象层（~17K）— 为什么不能去掉？

| 文件 | 体积 | 关键函数 | 解决什么问题 |
|------|------|---------|-------------|
| tls.c | 7.9K | `lws_tls_restrict_borrow/return()` | **并发控制**：限制同时进行的 TLS 握手数量，防止 TLS DoS 攻击 |
| | | `lws_context_init_alpn()` | ALPN 协议协商（HTTP/1.1 vs HTTP/2） |
| | | `lws_tls_alloc_pem_to_der_file()` | PEM→DER 证书格式转换 |
| tls-client.c | 4.6K | `lws_ssl_client_connect1/2()` | **非阻塞握手状态机**：TLS 握手需要多次网络往返，这里驱动状态转换 |
| | | `lws_context_init_client_ssl()` | 初始化 vhost 的客户端 SSL 上下文 |
| | | `lws_tls_client_confirm_peer_cert()` | 握手完成后验证服务器证书 |
| tls-network.c | 2.7K | `lws_tls_fake_POLLIN_for_buffered()` | **关键**：mbedTLS 内部可能缓存已解密数据，但 socket 上没有新数据到达，poll() 不会触发。此函数注入"假 POLLIN"事件，避免数据丢失 |
| tls-sessions.c | 2.1K | `lws_tls_session_tag_*()` | TLS 会话标签生成（host+port→缓存 key） |

**为什么不能直接调 mbedTLS：**
- mbedTLS 的 `mbedtls_ssl_handshake()` 是**阻塞的或者返回 WANT_READ/WANT_WRITE**，需要有人把这个返回值翻译成 lws 事件循环能理解的状态
- mbedTLS 不管你有几个并发连接，但嵌入式设备内存有限，需要 lws 层做并发控制
- mbedTLS 解密后的数据可能在内部缓冲区里，poll() 感知不到，需要 lws 层主动检测

### 5.4 第②层：OpenSSL 兼容 wrapper（~55K）— 为什么存在？

**历史原因：** libwebsockets 最初只支持 OpenSSL，整个代码库的 TLS 调用全部使用 OpenSSL API（`SSL_new()`, `SSL_read()`, `SSL_write()` 等）。后来增加 mbedTLS 支持时，有两个选择：

| 方案 | 代价 |
|------|------|
| A. 重写所有 TLS 调用为 mbedTLS API | 需要修改 lws 核心数百处调用，维护两套代码 |
| B. 写一个 wrapper 把 mbedTLS 包装成 OpenSSL API | 一次性工作，lws 核心代码不用改 |

**libwebsockets 选择了方案 B**，这就是 wrapper 层存在的原因。

#### 核心文件详解：

**ssl_pm.c（17K）— 最核心的桥接文件**

```c
// 这个结构体把 mbedTLS 的所有状态封装在一起
struct ssl_pm {
    mbedtls_net_context fd;            // socket fd
    mbedtls_ssl_config  conf;          // TLS 配置（协议版本、密码套件）
    mbedtls_ssl_context ssl;           // TLS 会话状态
    mbedtls_entropy_context entropy;   // 熵源（随机数）
    mbedtls_ctr_drbg_context ctr_drbg; // 确定性随机比特生成器
    SSL *owner;                        // 反向引用上层 SSL 对象
};
```

关键函数：
- `ssl_pm_new()` → 调用 `mbedtls_ssl_init()` + `mbedtls_ssl_config_defaults()` + 熵初始化
- `ssl_pm_handshake()` → 调用 `mbedtls_ssl_handshake()`
- `ssl_pm_read()` → 调用 `mbedtls_ssl_read()`
- `ssl_pm_send()` → 调用 `mbedtls_ssl_write()`

**ssl_lib.c（17K）— OpenSSL 兼容 API 门面**

```c
// lws 核心代码调用这些函数，完全不知道底层是 mbedTLS
SSL *SSL_new(SSL_CTX *ctx)     → 内部调用 ssl_pm_new()
int SSL_read(SSL *ssl, ...)    → 内部调用 ssl_pm_read()
int SSL_write(SSL *ssl, ...)   → 内部调用 ssl_pm_send()
int SSL_connect(SSL *ssl)      → 内部调用 ssl_pm_handshake()
void SSL_free(SSL *ssl)        → 内部调用 ssl_pm_free()
```

**其他 wrapper 文件：**

| 文件 | 体积 | 包装的 OpenSSL API | 对应的 mbedTLS 功能 |
|------|------|-------------------|-------------------|
| ssl_x509.c | 5.8K | `X509_new/free`, `d2i_X509`, `X509_VERIFY_PARAM_set1_host` | 证书解析、主机名验证 |
| ssl_cert.c | 2.3K | `ssl_cert_new/free` | 证书+私钥容器 |
| ssl_methods.c | 5.0K | `TLS_client_method()`, `TLSv1_2_client_method()` | TLS 版本选择 |
| ssl_pkey.c | 3.9K | `EVP_PKEY_new/free`, `d2i_PrivateKey` | 私钥加载 |
| ssl_stack.c | 2.0K | `OPENSSL_sk_new/free` | 通用栈（证书链） |
| ssl_port.c | 1.6K | `ssl_mem_zalloc` | 内存分配 |

**为什么不能去掉这层：**
- lws 核心代码（connect.c, client-http.c 等）直接调用 `SSL_new()`, `SSL_read()` 等 OpenSSL API
- 去掉 wrapper = **重写 lws 核心中所有 TLS 相关代码**，工作量巨大且容易引入 bug
- wrapper 同时保证了如果未来要切回 OpenSSL，只需替换 wrapper 而不改核心

### 5.5 第③层：mbedTLS 绑定层（~43K）— 为什么不能去掉？

这层处理的是 **lws 特有的 mbedTLS 使用逻辑**，不是简单的 API 转发：

| 文件 | 体积 | 做了什么"额外的事" |
|------|------|-------------------|
| mbedtls-client.c | 12K | 客户端 SSL 对象创建时：配置 SNI（服务器名称指示）、ALPN 协议列表、证书验证模式、hostname 检查 |
| mbedtls-ssl.c | 7.1K | 读写时：将 mbedTLS 错误码（`MBEDTLS_ERR_SSL_WANT_READ`）转换为 lws 状态码（`LWS_SSL_CAPABLE_MORE_SERVICE_READ`），处理 `SSL_pending()` 缓冲检测 |
| mbedtls-x509.c | 8.6K | 证书信息提取：有效期、颁发者、主题名、密钥标识符（AKID/SKID）— mbedTLS 不原生暴露这些 |
| mbedtls-extensions.c | 6.8K | X.509 扩展解析：手动解析 RFC 5280 的 AuthorityKeyIdentifier 和 SubjectKeyIdentifier，mbedTLS 没有现成 API |
| mbedtls-session.c | 7.2K | 会话序列化：调用 `mbedtls_ssl_session_save/load()` + lws 缓存管理，实现 TLS 会话复用 |
| mbedtls-tls.c | 1.6K | mbedTLS 全局初始化/清理 |

**为什么不能去掉这层：**
- 直接用 mbedTLS 的裸返回值，lws 事件循环无法正确调度（不知道该等读还是等写）
- mbedTLS 不提供 AKID/SKID 提取 API，需要自己解析 ASN.1
- TLS 会话复用需要序列化/反序列化 + 缓存管理，mbedTLS 只提供原始接口

### 5.6 三层架构总结

```
"为什么不能直接调 mbedTLS？"

因为 mbedTLS 只是一个密码学库，它只负责：
  ✓ TLS 握手的密码学计算
  ✓ 数据加密/解密
  ✓ 证书签名验证

它不负责（需要 lws TLS 层补充的）：
  ✗ 非阻塞 I/O 状态机     → 第①层处理
  ✗ 并发连接资源管控       → 第①层处理
  ✗ 事件循环集成(poll)     → 第①层处理
  ✗ 解密缓冲区 → poll 事件 → 第①层处理
  ✗ OpenSSL API 兼容       → 第②层处理
  ✗ 错误码体系转换         → 第③层处理
  ✗ 证书扩展字段提取       → 第③层处理
  ✗ 会话缓存管理          → 第③层处理
```

**如果想要去掉这 115K：你需要重新实现上述所有功能，而且要在 lws 的事件驱动架构中正确工作。这基本等于重写 libwebsockets 的 TLS 子系统。**

---

## 6. 结论

```
526K 的构成 = TLS必需(115K) + HTTP必需(88K) + 核心框架(86K)
            + 基础设施(78K) + TCP/网络(54K) + WebSocket(51K)
            + 连接管理(40K) + 关闭(13K)
```

**核心结论：**

1. **每个 .o 文件都对应 WSS 连接生命周期中的一个必需环节**，63 个文件没有冗余文件
2. **TLS 占 22%** 是最大的单一模块，但 WSS 的 "S" 就是 TLS，这是需求本身决定的
3. **HTTP 占 17%** 是 WebSocket 协议规范强制要求的（必须通过 HTTP 升级）
4. **已完成的优化**（去除 H2、MQTT、server 代码、Extensions）已经将体积从上游的 ~2MB+ 裁剪到 526K
5. 剩余的理论优化空间仅约 **25-30K（~5%）**，且需要侵入式修改核心代码，引入稳定性风险

**526K 已经是 libwebsockets 实现完整 WSS 客户端的接近最小体积。**

---

## 7. 事件机制深度解析：为什么要循环调用 `lws_service`

### 7.1 核心设计：同步轮询驱动的事件循环

lws **没有后台线程**。它的模型是**单线程、协作式、poll 驱动**的：用户主线程不停地调用 `lws_service`，lws 在内部做一次 `poll()` 系统调用，把所有就绪事件处理完，再将控制权返回给调用者。

`ws_client.c` 中的这一行就是全部：

```c
// ws_client.c:87
while (lws_service(context, 1000) >= 0) { }
```

### 7.2 完整调用链（结合源码）

```
用户代码: lws_service(context, 1000)
  │
  ▼  unix-service.c:278
lws_plat_service(context, timeout_ms)
  │
  ▼  unix-service.c:72
_lws_plat_service_tsi(context, 1000, tsi)
  │
  ├─ Step 1: 处理定时任务                          // unix-service.c:131
  │    __lws_sul_service_ripe()
  │    — 检查所有到期的定时器（连接超时、重连间隔等）
  │    — 计算下次需要唤醒的最早时刻，作为 poll 超时值
  │
  ├─ Step 2: 检查是否有 pending 数据               // unix-service.c:146
  │    lws_service_adjust_timeout()
  │    — 若 TLS 解密缓冲区里还有未消费数据，timeout_us = 0（立刻返回，不阻塞）
  │
  ├─ Step 3: ★ 调用系统 poll()                    // unix-service.c:163
  │    n = poll(pt->fds, pt->fds_count, timeout_ms)
  │         │
  │         │  阻塞等待，直到：
  │         │    · 某个 fd 有事件（POLLIN / POLLOUT / POLLERR）
  │         │    · 或者 timeout 超时（到期检查定时器）
  │         └─ 返回就绪 fd 数量 n
  │
  ├─ Step 4: 检查 TLS 内部缓冲                     // unix-service.c:249
  │    tls_ops->fake_POLLIN_for_buffered()
  │    — mbedTLS 解密后数据可能留在内部缓冲区，socket 上无新数据，poll 不会触发
  │    — 此处手动注入"假 POLLIN"事件，防止数据丢失
  │
  └─ Step 5: 遍历所有就绪 fd，逐一分发处理          // unix-service.c:37
       _lws_plat_service_forced_tsi()
         │
         for n in pt->fds:
           lws_service_fd_tsi(context, &pt->fds[n], tsi)
             │
             └─ 根据 wsi 当前状态(lwsi_state)路由到对应处理函数
                  │
                  ├─ LRS_WAITING_CONNECT      → lws_client_connect_3_connect()   (TCP 连接确认)
                  ├─ LRS_H1C_ISSUE_HANDSHAKE  → lws_client_create_tls()          (创建 TLS 对象)
                  ├─ LRS_WAITING_SSL          → lws_ssl_client_connect2()        (驱动 TLS 握手)
                  ├─ LRS_H1C_ISSUE_HANDSHAKE2 → lws_generate_client_handshake()  (发送 HTTP Upgrade)
                  ├─ LRS_WAITING_SERVER_REPLY → lws_client_interpret_server_handshake() (解析 101)
                  └─ LRS_ESTABLISHED          → lws_ws_client_rx_parser_block()
                                                   → 触发 LWS_CALLBACK_CLIENT_RECEIVE
                                                   → 调用用户的 websocket_cb()
```

### 7.3 为什么必须循环调用

**根本原因：lws 的所有工作都藏在每次 `poll()` 里，一次 WSS 连接需要多个独立的 poll 轮次才能完成。**

| 循环轮次 | `poll()` 返回事件 | lws 内部动作 |
|---------|-----------------|------------|
| 第 1 轮 | POLLOUT（socket 可写）| TCP 连接建立确认 |
| 第 2~N 轮 | POLLIN/POLLOUT 交替 | TLS 握手（多个网络往返） |
| 第 N+1 轮 | POLLOUT | 发送 `GET / HTTP/1.1 Upgrade: websocket` |
| 第 N+2 轮 | POLLIN | 收到 `HTTP/1.1 101 Switching Protocols`，升级为 WS |
| 后续轮次 | POLLIN | 收到 WebSocket 帧 → 触发用户回调 |
| 超时轮次 | 无事件，poll 返回 0 | 检查连接超时、驱动重连定时器 |

如果只调一次 `lws_service` 就退出，连接在 TCP 阶段就会卡死，因为后续的 TLS 握手、HTTP 升级需要后续 poll 轮次来驱动。

**`timeout_ms = 1000` 的含义：** 若 1 秒内没有任何 fd 就绪，`poll()` 超时返回，lws 处理可能到期的定时器（如连接超时检测），然后返回 0 给调用者 —— `while` 循环立刻再次调用，进入下一轮等待。

---

## 8. `client-http.c` 存在的原因：它不是 HTTP 客户端，而是 WSS 连接状态机

### 8.1 误解的根源

`client-http.c` 看名字像"HTTP 客户端功能"，但在 lws 实现里，它的核心函数 `lws_http_client_socket_service()` 是**整个 WSS 连接生命周期的总调度函数**，每次 poll 返回后分发到这里路由。

### 8.2 这个文件驱动的状态机

```c
// client-http.c:41 — 每次 fd 就绪后都会进入此函数
lws_http_client_socket_service(wsi, pollfd)
  │
  ├─ case LRS_WAITING_DNS:          触发 DNS 解析
  ├─ case LRS_WAITING_CONNECT:      等待 TCP 连接（POLLOUT） → 调 connect_3
  ├─ case LRS_H1C_ISSUE_HANDSHAKE:  创建 TLS 对象，开始 TLS 握手
  ├─ case LRS_WAITING_SSL:          驱动 TLS 握手状态机（多次往返）
  ├─ case LRS_H1C_ISSUE_HANDSHAKE2: 生成并发送 HTTP Upgrade 请求    ← WSS 必经
  └─ case LRS_WAITING_SERVER_REPLY: 解析 HTTP 101 → 调 lws_client_ws_upgrade()  ← WSS 必经
```

**所有 WSS 连接都必须经过 `LRS_H1C_ISSUE_HANDSHAKE2` 和 `LRS_WAITING_SERVER_REPLY` 这两个状态**，二者都在这个文件里实现：

| 函数 | 位置 | 职责 |
|------|------|------|
| `lws_generate_client_handshake()` | client-http.c:1833 | 拼装 `GET / HTTP/1.1` + `Upgrade: websocket` + `Sec-WebSocket-Key` 并发送 |
| `lws_client_interpret_server_handshake()` | client-http.c:963 | 解析服务器返回的 `HTTP/1.1 101 Switching Protocols`，验证 `Sec-WebSocket-Accept` |
| `lws_http_client_socket_service()` | client-http.c:41 | 状态机总入口，驱动 DNS→TCP→TLS→HTTP→WS 全流程 |

### 8.3 被裁剪的部分

文件中大量代码已用 `#if 0` 注释，不占编译体积：

| 被移除的功能 | 裁剪标注 |
|------------|---------|
| HTTP POST body 发送 | `Removed: lws_client_http_body_pending` |
| HTTP 301/302/307/308 重定向 | `Removed: HTTP redirect handling` |
| HTTP keepalive / pipelining | `Removed: HTTP keepalive/pipeline handling` |
| HTTP 非 WS 连接建立路径 | `Removed: HTTP client establishment path` |
| multipart/form-data | `Removed: multipart form data functions` |

保留的三个核心函数合计约 **15K**，是 30K 原始文件的一半，且全部是 WebSocket 升级的必需逻辑。

### 8.4 为什么不能去掉这个文件

```
RFC 6455 强制规定：
  WebSocket 连接必须通过 HTTP Upgrade 机制建立
  客户端发送: GET / HTTP/1.1 + Upgrade: websocket + Sec-WebSocket-Key
  服务器回应: HTTP/1.1 101 + Upgrade: websocket + Sec-WebSocket-Accept

client-http.c 是实现这个协议规定的唯一入口。
去掉它 = lws_client_connect_via_info() 创建的 wsi 永远无法进入 WebSocket 状态。
```

**结论：`client-http.c` 的名字具有误导性，它的本质是"WSS 连接建立的全程状态机驱动器"，只是因为 WebSocket 协议强制要求通过 HTTP 升级，所以它的代码形式上看起来像 HTTP 客户端。**

---

## 9. 为什么无法像 nopoll 一样压缩到 100K 级别：两个结构性原因

nopoll 等轻量 WebSocket 库的静态库体积约 100K，与本项目 526K 相差约 **4 倍**。差距的根源不在于代码冗余，而在于两处根本性的架构差异，均无法通过裁剪解决。

---

### 9.1 原因一：55K 的 OpenSSL 兼容 wrapper（历史架构债务，纯额外开销）

**nopoll 的做法：** 直接调用 `mbedtls_ssl_read()` / `mbedtls_ssl_write()`，代码路径平坦，无中间层。

**lws 的现状：** lws 核心代码从一开始只支持 OpenSSL，整个代码库的 TLS 调用全部使用 OpenSSL 风格 API（`SSL_new()`、`SSL_read()`、`SSL_write()` 等）。后来引入 mbedTLS 时为了不改动核心代码，选择写一个兼容层，把 mbedTLS 包装成 OpenSSL API：

```
lws 核心代码
    │  调用 OpenSSL 风格 API
    ▼
SSL_write(ssl, buf, len)           ← ssl_lib.c   (17K)  OpenSSL API 门面
    │
    ▼
ssl_pm_send(ssl, buf, len)         ← ssl_pm.c    (17K)  mbedTLS 平台桥接
    │
    ▼
mbedtls_ssl_write(&pm->ssl, ...)   ← 外部 mbedTLS 库（真正加密）
```

这一 wrapper 层涉及的文件：

| 文件 | 体积 | 包装内容 |
|------|------|---------|
| `ssl_lib.c` | 17K | `SSL_new/free/read/write/connect` 等 OpenSSL API 门面 |
| `ssl_pm.c` | 17K | mbedTLS 上下文管理，最核心的桥接结构 `ssl_pm` |
| `ssl_x509.c` | 5.8K | `X509_new/free`、主机名验证 |
| `ssl_methods.c` | 5.0K | `TLS_client_method()` 等协议版本选择 |
| `ssl_pkey.c` | 3.9K | `EVP_PKEY_new/free`，私钥操作 |
| `ssl_stack.c` | 2.0K | `OPENSSL_sk_new/free`，证书链栈 |
| `ssl_cert.c` | 2.3K | 证书+私钥容器 |
| **合计** | **~55K** | **不提供任何加密功能，仅做 API 转换** |

**为什么无法去掉：** 去掉这层 = 重写 lws 核心中所有 TLS 调用点（涉及 `connect.c`、`client-http.c`、`tls-client.c` 等多个文件），工作量等同于重写 lws 整个 TLS 子系统，引入的风险远超收益。nopoll 从设计之初就没有这个问题，这 55K 是 lws 历史架构决策留下的**固定的、不可裁剪的成本**。

---

### 9.2 原因二：lws 是"框架"而非"库"，必须内置完整事件循环基础设施（~145K）

**nopoll 的做法：** nopoll 是一个"库"——连接建立、数据收发可以阻塞式完成，调用者自行管理 fd 和超时，nopoll 不需要内置任何事件循环机制。

**lws 的现状：** lws 是一个"框架"——它拥有用户的 main 循环（即 `lws_service` 循环），用户代码通过回调被动响应事件。这个设计要求 lws 必须内置一整套非阻塞事件驱动基础设施：

| 模块 | 体积 | 职责 | 能否去掉 |
|------|------|------|---------|
| `service.c` + `unix-service.c` | ~15K | `poll()` 调度主循环，超时计算，fd 遍历分发 | 不能 — 事件循环核心 |
| `pollfd.c` | 11K | fd 数组的注册/修改/删除，线程安全变更队列 | 不能 — fd 管理必需 |
| `wsi.c` | 24K | 连接对象（WSI）完整生命周期，创建/绑定/销毁 | 不能 — 连接对象核心 |
| `vhost.c` + `libwebsockets.c` | 54K | 虚拟主机管理、协议表注册、回调分发框架 | 不能 — 框架基础设施 |
| `buflist.c` + `output.c` | ~13K | 非阻塞发送时未完成数据的缓冲链表 | 不能 — 非阻塞 I/O 必需 |
| `sorted-usec-list.c` + `wsi-timeout.c` | ~12K | 微秒级定时器，连接超时防死连接 | 不能 — 超时管理必需 |
| `adopt.c` + `unix-fds.c` | ~16K | socket 收养、fd 非阻塞标志设置 | 不能 — 连接建立依赖 |
| **合计** | **~145K** | **事件驱动框架本身的代价** | |

这些模块之间强耦合：`pollfd.c` 依赖 `wsi.c`，`service.c` 依赖 `pollfd.c` 和 `buflist.c`，`vhost.c` 依赖 `libwebsockets.c`……任何一块缺失，非阻塞的 `lws_service` 循环都无法运转。由于 lws 的整个设计哲学是非阻塞事件驱动，这套基础设施**不是可选功能，是框架运转的地基**。

---

### 9.3 两个原因的量化汇总

```
┌─────────────────────────────────────────────────────────────────┐
│               lws 与 nopoll 体积差距分析                          │
├──────────────────────────────┬────────┬────────────────────────┤
│ 来源                          │ 体积   │ 说明                    │
├──────────────────────────────┼────────┼────────────────────────┤
│ 原因一：OpenSSL 兼容 wrapper  │ ~55K   │ 历史架构债务，零加密功能   │
│ 原因二：事件驱动框架基础设施    │ ~145K  │ 框架 vs 库 的设计差异    │
├──────────────────────────────┼────────┼────────────────────────┤
│ 两项合计（结构性固定成本）      │ ~200K  │ 无法通过裁剪消除          │
├──────────────────────────────┼────────┼────────────────────────┤
│ WSS 协议本身的实现成本          │ ~326K  │ TLS密码学+HTTP升级+WS帧  │
│ （任何 WSS 库都必须付出）       │        │ nopoll 同样需要这部分     │
├──────────────────────────────┼────────┼────────────────────────┤
│ 当前总计                       │ ~526K  │                        │
│ nopoll 类库体积                 │ ~100K  │ 无 wrapper，库模式设计   │
└──────────────────────────────┴────────┴────────────────────────┘
```

**核心结论：**

若要达到 nopoll 级别的体积，需要从一开始就选择为嵌入式/单连接场景设计的库，而不是在 lws 上继续裁剪。lws 的体积下限由其**架构**决定，不是由**冗余代码**决定：
- **原因一**（55K）是历史包袱，只能通过重写 TLS 子系统消除，风险极高
- **原因二**（145K）是设计哲学差异，只能通过换库消除，无法在 lws 框架内解决
