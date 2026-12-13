# low-bandwidth-networking (C++)

低带宽占用的网络框架。核心库**零引擎依赖**，可在 UE 内使用，也可作为独立进程编译（headless 后端）。

运行模式覆盖 **Server / Client / Host**（Host 为进程内回环，不经过网络）。

---

## 特性

| 项 | 说明 |
|---|---|
| 传输 | TCP / UDP，Winsock 与 POSIX 抽象隔离 |
| 序列化 | 模板 `Wire<T>`，编译期选实现，无代码生成器、无反射 |
| RPC | `Invoke(id, args...)` / `AddListener(id, lambda)`，调用点即普通函数 |
| 房间 | 房间创建/加入/退出、成员事件、管理器事件 |
| 可靠性 | `Delivery::Reliable` 的消息重传（`KeyLibrary`） |
| 局域网发现 | UDP 广播，9900 端口 |
| 依赖 | 无第三方库；Windows 需 `ws2_32`、`iphlpapi` |
| 标准 | C++17 |

---

## 目录结构

```
include/ens/
  config.hpp        线格式常量、编译期开关
  log.hpp           日志出口（可替换 sink）
  time.hpp          单调时钟
  buffer.hpp        ByteWriter / ByteReader
  math.hpp          Vector2/3/4、Vector2Int/3Int、Quaternion
  wire.hpp          Wire<T> 主模板 + 18 个类型特化（= C# 的 XxxSerializer）
  delivery.hpp      传输语义与 deliveryId 编码
  proto.hpp         MsgC/D/E/F/H/M/N/R 消息体
  frame.hpp         发送缓冲、帧编码、分帧（ExtractData）
  frame_diag.hpp    开发期诊断：帧内 3 连 0xFE 检测
  transport.hpp     socket 封装（TCP/UDP，客户端/监听）
  key_library.hpp   可靠消息重传表
  instance.hpp      EnsInstance（全局单例）
  node.hpp          EnsConnection / EnsClient / EnsServer
  room.hpp          房间与房间管理器
  entry.hpp         EnsEntry、消息分发、事件中心
  broadcast.hpp     局域网广播发现
src/                上述模块的实现
ue/ens_ue_adapter.hpp  UE 适配层（ENS_WITH_UE=1 时启用，仅日志出口）
```

---

## 构建

### 前置

- Visual Studio 2022/2026（MSVC 14.4x）+ Windows SDK 10
- CMake ≥ 3.16

> 注意：CMake 3.31 只识别到 `Visual Studio 17 2022` 生成器，装的是 VS 18 时**不能**用 `-G "Visual Studio 18 ..."`。用下面的 NMake 方式。

### 方式 A：开发者命令提示符（推荐）

打开 **x64 Native Tools Command Prompt for VS**，然后：

```bat
cd /d D:\Files\Resources\ENS-Netcode-cpp
cmake -S . -B build -G "NMake Makefiles"
cmake --build build
```

产物：`build\ens_netcode.lib`

### 方式 B：普通 cmd 里自动初始化环境

```bat
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
cd /d D:\Files\Resources\ENS-Netcode-cpp
cmake -S . -B build -G "NMake Makefiles"
cmake --build build
```

### 方式 C：不用 CMake，直接编译（最省事，语法检查用）

同样先 `call vcvars64.bat`，然后：

```bat
cl /nologo /std:c++17 /EHsc /W3 /utf-8 /D_WIN32_WINNT=0x0601 /I include /c src\*.cpp /Fo:build\
```

无 vcvars 时（例如 CI 里只装了 MSVC 工具链），手动指定环境变量：

```bat
set MSVC=C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.51.36231
set SDK=C:\Program Files (x86)\Windows Kits\10
set SDKV=%SDK%\Include\10.0.26100.0
set INCLUDE=%MSVC%\include;%SDKV%\ucrt;%SDKV%\um;%SDKV%\shared;%SDKV%\winrt
set LIB=%MSVC%\lib\x64;%SDK%\Lib\10.0.26100.0\ucrt\x64;%SDK%\Lib\10.0.26100.0\um\x64
set PATH=%MSVC%\bin\Hostx64\x64;%PATH%
cl /nologo /std:c++17 /EHsc /W3 /utf-8 /D_WIN32_WINNT=0x0601 /I include /c src\*.cpp /Fo:build\
```

> `/utf-8` 必须有：源码含中文注释与字符串，缺了 MSVC 会按 GBK 解析并报 C4819。

### 严格帧检查（CI 用）

```bat
cmake -S . -B build -G "NMake Makefiles" -DENS_STRICT_FRAME_CHECK=ON
```

---

## 快速开始

### 服务端

```cpp
#include "ens/entry.hpp"
#include "ens/rpc.hpp"

constexpr uint8_t RPC_Hit = 1;

int main() {
    ens::EnsEntry::IP = "0.0.0.0";
    ens::EnsEntry::Port = 7777;
    ens::EnsEntry::Init();
    ens::EnsEntry::StartServer();
    ens::EnsEntry::CreateRoom();

    // 客户端 → 服务器：首两参固定为 clientId、roomId
    ens::ServerRpc::AddListener(RPC_Hit,
        [](int16_t clientId, int32_t roomId, int32_t dmg) {
            // 广播给房间内所有客户端
            ens::ClientRpc::Invoke(roomId, RPC_Hit, dmg);
        });

    while (true) {
        ens::EnsEntry::Update();                 // 主线程驱动：收包分发 + 重传
        ens::EnsEntry::FlushSendBufferNow();     // 按帧率控制发送时机
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}
```

### 客户端

```cpp
#include "ens/entry.hpp"
#include "ens/rpc.hpp"

constexpr uint8_t RPC_Hit = 1;

int main() {
    ens::EnsEntry::IP = "127.0.0.1";
    ens::EnsEntry::Port = 7777;
    ens::EnsEntry::Init();
    ens::EnsEntry::StartClient();

    ens::ClientRpc::AddListener(RPC_Hit, [](int32_t dmg) {
        // ...
    });

    ens::ServerRpc::Invoke(RPC_Hit, 100);
}
```

### 单机调试（Host）

```cpp
ens::EnsEntry::StartHost();   // 进程内回环，不需要网络
```

---

## 线格式

```
帧 = [0xFE ×5][header:1][delivery:2 BE][body ...][len:1][0xFE ×3]
```

| 字段 | 说明 |
|---|---|
| `0xFE ×5` | 帧起始分隔符 |
| `header` | 消息类型：`C`(67) 分配 clientId、`D`(68) 断开、`E`(69) 成员事件、`F`(70) RPC、`H`(72) 心跳、`M`(77) 管理器事件、`N`(78) 房间事件、`R`(82) 房间增删 |
| `delivery` | 2 字节大端，编码区间：`0` Unreliable / `1..20000` Strive / `20001..30000` Reliable / `30001..40000` Reliable 应答 |
| `body` | 消息体，长度随类型 |
| `len` | **1 字节**，= `header + delivery + body` 的字节数，取值 0~253 |
| `0xFE ×3` | 帧尾分隔符 |

**为什么 len 上限是 253**：254 就是 `0xFE`，长度字节取 254 会与帧尾 3 个分隔符连成 4 个，被分帧器当作边界吞掉。一帧线上最多 `5 + 253 + 1 + 3 = 262` 字节。

**所有多字节整数为大端序**（网络序）。这是 `Wire<T>` 不能用 `memcpy` 的原因 —— x86 内存是小端，直接拷贝会字节反序。

**一次 `send()` 可包含多帧**：各帧自带首尾分隔符，共享中间边界。`SendBuffer` 容量 1400 字节，满了自动 flush。

---

## 序列化：Wire\<T\>

主模板故意让未特化类型**编译失败**，不提供 `memcpy` 兜底：

```cpp
template <class T>
struct Wire {
    static_assert(always_false<T>,
                  "该类型没有线格式定义：请为它特化 ens::Wire<T>（大端序，禁止直接内存拷贝）");
};
```

已支持 18 个类型：

| 类别 | 类型 |
|---|---|
| 布尔 | `bool` |
| 有符号整数 | `int8_t` `int16_t` `int32_t` `int64_t` |
| 无符号整数 | `uint8_t` `uint16_t` `uint32_t` `uint64_t` |
| 浮点 | `float` `double` |
| 变长 | `std::string`（UTF-8，1 字节长度头，上限 255） |
| 数学 | `Vector2` `Vector3` `Vector4` `Vector2Int` `Vector3Int` `Quaternion` |

新增类型时写一个特化：

```cpp
template <>
struct Wire<MyType> {
    static constexpr int kFixedSize = -1;   // 定长填字节数，变长填 -1
    static void Write(const MyType& v, ByteWriter& w) { /* 大端写 */ }
    static MyType Read(ByteReader& r) { /* 对应读 */ }
};
```

特化必须在调用点之前可见，否则实例化时用的是主模板（直接编译报错）。

**跨语言注意**：C++ 的 `char` 是 1 字节，C# 的 `char` 是 2 字节 UTF-16，对应关系统一用 `uint16_t`；`long` 在 Windows 上是 32 位，禁用，用 `int32_t`/`int64_t`。

### 位级压缩：写序列化器时的首选手段

带宽是本框架的首要约束。**为自定义类型写 `Wire<T>` 特化时，不要先把字段按定长大端字节铺开**——先问一句：这个值是否落在已知区间内、是否有固定量化步长？若是，它只需要「区间所需的那几位」，不需要占满 1、2、4 字节。

`ens::BitField` 就是干这件事的：按 `min/max` 区间写有符号/无符号整数、布尔，以及按步长量化的浮点，写进去的是**位**而不是字节，一帧内多个字段可以紧挨着填满，没有对齐空洞。

它是 `Wire<T>` 的补充手段，不是替代：字符串、变长数组等自描述数据照旧走 `ByteWriter`，只有可量化、有确定区间的字段才交给位流。

代价要清楚：

- 位流是**进程级单例**，一段序列化流程结束后即解绑，不可重入；同一时刻只允许一个序列化流程使用
- 位流**不自描述**：读写两端必须用完全相同的区间与步长，否则解出来的是另一个值，且不会报错
- 区间写错（`min > max`、`step <= 0`）属于调用方写法错误，直接抛异常；数值越界则夹取并告警，不中断发包

---

## RPC

```cpp
// 服务器 → 客户端
ens::ClientRpc::Invoke(roomId, id, args...);
ens::ClientRpc::AddListener(id, [](auto... args) { ... });

// 客户端 → 服务器（监听器首两参固定 clientId、roomId）
ens::ServerRpc::Invoke(id, args...);
ens::ServerRpc::AddListener(id, [](int16_t clientId, int32_t roomId, auto... args) { ... });
```

参数类型由编译器从实参推断，`Wire<T>` 特化在编译期选定，运行期零分派、零装箱。

**约束**（与 C# 互通要求）：

| 项 | 上限 |
|---|---|
| 参数个数 | 6 |
| 单帧长度 | 253 字节（含 header + delivery，即参数区约 250） |
| `std::string` 参数 | 255 字节 UTF-8 |

RPC 参数区超限时整帧被拒绝发送并回滚，不会发出半截数据。

**`Delivery` 是模板参数**，不是函数参数 —— 可变参数包无法容纳末尾默认实参：

```cpp
ens::ClientRpc::Invoke(roomId, id, a, b);                              // 默认 Reliable
ens::ClientRpc::Invoke<ens::Delivery::Unreliable>(roomId, id, a, b);   // 指定
```

---

## 调试

### 日志出口

默认输出到 stderr，可替换：

```cpp
ens::SetLogSink([](ens::LogLevel lv, const std::string& msg) {
    // UE_LOG / spdlog / 自己的日志系统
});
```

### 帧内 3 连 0xFE 检测

分帧器把「连续 ≥3 个 `0xFE`」当作边界。若 body 内出现 3 连（`int32 = -16843010` 的大端字节、float 的 NaN 位模式、压缩/加密块），接收端会把一帧切成两段后丢弃。

| 宏 | 默认 | 作用 |
|---|---|---|
| `ENS_DEBUG_FRAME_CHECK` | Debug 开、Release 关 | 发送前检查并告警 |
| `ENS_STRICT_FRAME_CHECK` | 关 | 命中则拒绝发送（CI 用） |

命中时日志会指出到具体位置：

```
[ERROR] ServerRpc id=8 参数 #2 (int) 含 3 连 0xFE，接收端会误切丢帧；请改该参数取值或拆分数据
[ERROR]   参数内偏移 0，内容 FE FE FE FE
[ERROR] 帧内含 3 连 0xFE（rpcId=11）（帧内偏移 5，帧长 8），接收端会误切并丢弃该帧
```

单个 `0xFE` 完全合法；`std::string` 走 UTF-8，编码上不可能产生 `0xFE`，天然免疫。

---

## 已知限制

| 项 | 说明 |
|---|---|
| 帧长上限 253 | 参数区实际可用约 250 字节，长字符串/大结构需拆分 |
| 3 连 0xFE 丢帧 | 尚未彻底解决；开发期有告警，彻底免疫需把长度字段移到帧头 |
| 无握手校验 | 双端各自编译，Invoke 与 Listener 签名不匹配时无法在握手阶段发现 |
| 不使用 `memcpy` 兜底 | 大端序使然；每个标量类型都有显式特化 |

---

## 未移植

以下模块在 C# 版存在，C++ 版有意剔除：

| 模块 | 原因 |
|---|---|
| `Editor/`（`RpcCodeGenerator`、`DeserializeDetectWindow`） | C++ 用模板代替代码生成，无生成步骤 |
| `Interface/Unity/`（Profiler 计数） | 引擎专属 |
| `Client/Protocol/ext/wx/` | 依赖 WeChatWASM SDK，无 C++ 对应物 |

---

## 沿革

本项目源自 ENS Netcode（C# 版）的 C++ 移植。线格式保持不变，与 C# 原版逐字节一致：同一份字节流，C# 端与 C++ 端可互连。

代码侧沿用原项目的 `ens::` 命名空间、`Ens*` 类名与 `ENS_*` 宏，未随仓库名改动，阅读示例与源码时以代码中的名字为准。
