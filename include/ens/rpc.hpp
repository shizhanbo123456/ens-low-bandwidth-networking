// RPC 层：模板化 Invoke / AddListener
//
// 调用点与普通函数一致，无需标记、无需代码生成：
//   ClientRpc::Invoke(roomId, RPC_Hit, dmg, dir, point);
//   ClientRpc::AddListener(RPC_Hit, [=](int32_t dmg, Vector3 pos) { ... });
//
// 与 C# 端的约束保持一致（互通要求）：
//   参数个数 <= 6（C# 生成 Action<T1..T6>）
//   参数区 <= 255 字节（C# F 消息 1 字节长度头）
//   Delivery 作为模板参数而非末位默认实参（可变参数包无法容纳默认尾参）
#pragma once

#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>

#include "ens/buffer.hpp"
#include "ens/config.hpp"
#include "ens/delivery.hpp"
#include "ens/frame_diag.hpp"
#include "ens/wire.hpp"

namespace ens {

class RpcWire {
public:
    using ClientHandler = std::function<void(const uint8_t* data, const Segment& param)>;
    using ServerHandler =
        std::function<void(int16_t clientId, int32_t roomId, const uint8_t* data, const Segment& param)>;

    static void AddClient(uint8_t id, ClientHandler handler);
    static void AddServer(uint8_t id, ServerHandler handler);
    static void RemoveClient(uint8_t id);
    static void RemoveServer(uint8_t id);

    static void DispatchClient(uint8_t id, const uint8_t* data, const Segment& param);
    static void DispatchServer(int16_t clientId, int32_t roomId, uint8_t id, const uint8_t* data,
                               const Segment& param);

    static void CallClientDirect(int32_t roomId, uint8_t id, Delivery delivery, const uint8_t* param, int length);
    static void CallServerDirect(uint8_t id, Delivery delivery, const uint8_t* param, int length);
};

namespace detail {

// 从 lambda / 函数对象的 operator() 签名取出参数包
template <class F, class Sig = decltype(&F::operator())>
struct ClientListenerAdder;

template <class F, class C, class... A>
struct ClientListenerAdder<F, void (C::*)(A...) const> {
    static void Add(uint8_t id, F fn) {
        static_assert(sizeof...(A) <= kMaxRpcParams, "RPC 参数个数上限 6，与 C# 生成的 Action<T1..T6> 对齐");
        RpcWire::AddClient(id, [fn](const uint8_t* data, const Segment& s) {
            ByteReader r(data, s.start + s.length, s.start, s.start + s.length);
            std::tuple<std::decay_t<A>...> args{Wire<std::decay_t<A>>::Read(r)...};
            std::apply(fn, args);
        });
    }
};

template <class F, class C, class... A>
struct ClientListenerAdder<F, void (C::*)(A...)> {
    static void Add(uint8_t id, F fn) {
        static_assert(sizeof...(A) <= kMaxRpcParams, "RPC 参数个数上限 6");
        RpcWire::AddClient(id, [fn](const uint8_t* data, const Segment& s) {
            ByteReader r(data, s.start + s.length, s.start, s.start + s.length);
            std::tuple<std::decay_t<A>...> args{Wire<std::decay_t<A>>::Read(r)...};
            std::apply(fn, args);
        });
    }
};

// 服务器监听器首两参固定为 clientId、roomId（对齐 C# 约定）
template <class F, class Sig = decltype(&F::operator())>
struct ServerListenerAdder;

template <class F, class C, class... A>
struct ServerListenerAdder<F, void (C::*)(int16_t, int32_t, A...) const> {
    static void Add(uint8_t id, F fn) {
        static_assert(sizeof...(A) <= kMaxRpcParams, "RPC 参数个数上限 6");
        RpcWire::AddServer(id, [fn](int16_t clientId, int32_t roomId, const uint8_t* data, const Segment& s) {
            ByteReader r(data, s.start + s.length, s.start, s.start + s.length);
            std::tuple<std::decay_t<A>...> args{Wire<std::decay_t<A>>::Read(r)...};
            std::apply([&](auto&&... v) { fn(clientId, roomId, v...); }, args);
        });
    }
};

template <class... A>
void AddClientFreeFn(uint8_t id, void (*fn)(A...)) {
    static_assert(sizeof...(A) <= kMaxRpcParams, "RPC 参数个数上限 6");
    RpcWire::AddClient(id, [fn](const uint8_t* data, const Segment& s) {
        ByteReader r(data, s.start + s.length, s.start, s.start + s.length);
        std::tuple<std::decay_t<A>...> args{Wire<std::decay_t<A>>::Read(r)...};
        std::apply(fn, args);
    });
}

template <class... A>
void AddServerFreeFn(uint8_t id, void (*fn)(int16_t, int32_t, A...)) {
    static_assert(sizeof...(A) <= kMaxRpcParams, "RPC 参数个数上限 6");
    RpcWire::AddServer(id, [fn](int16_t clientId, int32_t roomId, const uint8_t* data, const Segment& s) {
        ByteReader r(data, s.start + s.length, s.start, s.start + s.length);
        std::tuple<std::decay_t<A>...> args{Wire<std::decay_t<A>>::Read(r)...};
        std::apply([&](auto&&... v) { fn(clientId, roomId, v...); }, args);
    });
}

// 参数集编译期校验：只校验个数；长度由帧层统一校验（帧长 ≤253）
template <class... A>
constexpr void CheckParamPack() {
    static_assert(sizeof...(A) <= kMaxRpcParams, "RPC 参数个数上限 6，与 C# 生成的 Action<T1..T6> 对齐");
}

#if ENS_DEBUG_FRAME_CHECK

// 仅用于日志：从编译器函数签名里截出类型可读名
template <class T>
constexpr const char* RawSignature() {
#if defined(_MSC_VER)
    return __FUNCSIG__;
#else
    return __PRETTY_FUNCTION__;
#endif
}

template <class T>
std::string TypeName() {
    std::string s = RawSignature<T>();
    const char* key = "RawSignature<";
    const std::size_t keyLen = std::strlen(key);
    auto l = s.find(key);
    if (l == std::string::npos) return s;
    l += keyLen;
    auto r = s.rfind('>');
    if (r == std::string::npos || r <= l) return s;
    std::string n = s.substr(l, r - l);
    for (const char* prefix : {"struct ", "class ", "enum "}) {
        std::size_t pl = std::strlen(prefix);
        if (n.compare(0, pl, prefix) == 0) {
            n.erase(0, pl);
            break;
        }
    }
    const std::string ns = "ens::";
    if (n.compare(0, ns.size(), ns) == 0) n.erase(0, ns.size());
    return n;
}

template <class T>
void CheckOneParam(uint8_t id, const char* who, const uint8_t* buf, int start, int len, int index) {
    if (len <= 0) return;
    int hit = FindTripleSeparator(buf + start, len);
    if (hit < 0) return;
    LogError(std::string(who) + " id=" + std::to_string(id) + " 参数 #" + std::to_string(index + 1) +
             " (" + TypeName<T>() + ") 含 3 连 0xFE，接收端会误切丢帧；请改该参数取值或拆分数据");
    LogError("  参数内偏移 " + std::to_string(hit) + "，内容 " + HexWindow(buf + start, len, hit));
}

template <class Tuple, std::size_t... I>
void CheckParamSeparatorsImpl(uint8_t id, const char* who, const uint8_t* buf, const int* marks,
                              const Tuple&, std::index_sequence<I...>) {
    (CheckOneParam<std::decay_t<std::tuple_element_t<I, Tuple>>>(id, who, buf, marks[I],
                                                                marks[I + 1] - marks[I],
                                                                static_cast<int>(I)),
     ...);
}

// 逐参数定位：把「哪个 RPC 的第几个参数」直接打进日志，避免开发者自己查偏移
template <class Tuple>
void CheckParamSeparators(uint8_t id, const char* who, const uint8_t* buf, const int* marks,
                          const Tuple& t) {
    CheckParamSeparatorsImpl(id, who, buf, marks, t,
                             std::make_index_sequence<std::tuple_size<Tuple>::value>{});
}

#endif  // ENS_DEBUG_FRAME_CHECK

}  // namespace detail

// ClientRpc：服务器 → 客户端
class ClientRpc {
public:
    template <Delivery D = Delivery::Reliable, class... A>
    static void Invoke(int32_t roomId, uint8_t id, const A&... args) {
        detail::CheckParamPack<A...>();
        uint8_t buffer[kRpcParamBufferSize];
        ByteWriter w(buffer, kRpcParamBufferSize);
#if ENS_DEBUG_FRAME_CHECK
        // 逐参数记录写入区间，便于把 3 连 0xFE 定位到具体参数
        int marks[sizeof...(A) + 1];
        int mk = 0;
        ((marks[mk++] = w.index(), Wire<std::decay_t<A>>::Write(args, w)), ...);
        marks[mk] = w.index();
        detail::CheckParamSeparators(id, "ClientRpc", buffer, marks, std::forward_as_tuple(args...));
#else
        (Wire<std::decay_t<A>>::Write(args, w), ...);
#endif
        // 参数区不再单独校验长度：整帧长度由帧层（SendFrame）统一校验并回滚
        RpcWire::CallClientDirect(roomId, id, D, buffer, w.index());
    }

    template <class F>
    static void AddListener(uint8_t id, F fn) {
        detail::ClientListenerAdder<std::decay_t<F>>::Add(id, std::move(fn));
    }

    static void AddListener(uint8_t id, void (*fn)()) { detail::AddClientFreeFn(id, fn); }

    template <class... A>
    static void AddListener(uint8_t id, void (*fn)(A...)) {
        detail::AddClientFreeFn(id, fn);
    }

    static void RemoveListener(uint8_t id) { RpcWire::RemoveClient(id); }
};

// ServerRpc：客户端 → 服务器
class ServerRpc {
public:
    template <Delivery D = Delivery::Reliable, class... A>
    static void Invoke(uint8_t id, const A&... args) {
        detail::CheckParamPack<A...>();
        uint8_t buffer[kRpcParamBufferSize];
        ByteWriter w(buffer, kRpcParamBufferSize);
#if ENS_DEBUG_FRAME_CHECK
        int marks[sizeof...(A) + 1];
        int mk = 0;
        ((marks[mk++] = w.index(), Wire<std::decay_t<A>>::Write(args, w)), ...);
        marks[mk] = w.index();
        detail::CheckParamSeparators(id, "ServerRpc", buffer, marks, std::forward_as_tuple(args...));
#else
        (Wire<std::decay_t<A>>::Write(args, w), ...);
#endif
        // 参数区不再单独校验长度：整帧长度由帧层（SendFrame）统一校验并回滚
        RpcWire::CallServerDirect(id, D, buffer, w.index());
    }

    template <class F>
    static void AddListener(uint8_t id, F fn) {
        detail::ServerListenerAdder<std::decay_t<F>>::Add(id, std::move(fn));
    }

    template <class... A>
    static void AddListener(uint8_t id, void (*fn)(int16_t, int32_t, A...)) {
        detail::AddServerFreeFn(id, fn);
    }

    static void RemoveListener(uint8_t id) { RpcWire::RemoveServer(id); }
};

}  // namespace ens
