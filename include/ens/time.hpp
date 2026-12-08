// 单调时钟：语义对齐 C# Utils.Time（基于 Stopwatch 的进程单调毫秒）
#pragma once

#include <cstdint>

namespace ens {
namespace time {

// 只允许生效一次；重复调用会重置起点，使已建连接瞬间判定超时
void Init();
void Update();

// 进程启动后的单调毫秒
int64_t NowMs();

// 等价 NowMs，命名对齐 C# Time.timeMs
inline int64_t timeMs() { return NowMs(); }

// 本帧间隔（毫秒）
int64_t DeltaMs();

}  // namespace time

// 对应 C# Utils.ReachTime
class ReachTime {
public:
    enum class Init { ReachAt, ReachAfter };

    ReachTime() = default;
    ReachTime(int64_t t, Init flag) {
        if (flag == Init::ReachAt) ReachAt(t);
        else ReachAfter(t);
    }

    bool Reached() const { return time::timeMs() >= target_; }
    void ReachAt(int64_t t) { target_ = t; }
    void ReachAfter(int64_t delta) { target_ = time::timeMs() + delta; }

private:
    int64_t target_ = 0;
};

}  // namespace ens
