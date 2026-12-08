#include "ens/time.hpp"

#include <chrono>

namespace ens {
namespace time {

namespace {
std::chrono::steady_clock::time_point g_start;
bool g_inited = false;
int64_t g_deltaMs = 0;
std::chrono::steady_clock::time_point g_last;
}  // namespace

void Init() {
    if (g_inited) return;  // 重复初始化会重置起点，使已建连接瞬间超时
    g_inited = true;
    g_start = std::chrono::steady_clock::now();
    g_last = g_start;
    g_deltaMs = 0;
}

int64_t NowMs() {
    if (!g_inited) Init();
    auto now = std::chrono::steady_clock::now();
    return std::chrono::duration_cast<std::chrono::milliseconds>(now - g_start).count();
}

void Update() {
    auto now = std::chrono::steady_clock::now();
    g_deltaMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - g_last).count();
    g_last = now;
}

int64_t DeltaMs() { return g_deltaMs; }

}  // namespace time
}  // namespace ens
