// UE 适配层（可选）：把日志与时钟接到引擎，核心库本身不依赖 UE
// 使用方式：UE 模块里定义 ENS_WITH_UE=1，并包含本头文件调用 ens::ue::Install()
#pragma once

#include "ens/config.hpp"

#if ENS_WITH_UE

#include "CoreMinimal.h"
#include "ens/log.hpp"
#include "ens/time.hpp"

namespace ens {
namespace ue {

inline void InstallLogSink() {
    SetLogSink([](LogLevel level, const std::string& message) {
        const FString text = UTF8_TO_TCHAR(message.c_str());
        switch (level) {
            case LogLevel::Error:
                UE_LOG(LogTemp, Error, TEXT("[ENS] %s"), *text);
                break;
            case LogLevel::Warning:
                UE_LOG(LogTemp, Warning, TEXT("[ENS] %s"), *text);
                break;
            case LogLevel::Info:
                UE_LOG(LogTemp, Log, TEXT("[ENS] %s"), *text);
                break;
        }
    });
}

// 核心时钟使用 std::chrono::steady_clock（单调），UE 侧无需替换；
// 若需与引擎帧时间对齐，请在 Tick 里调用 ens::time::Update() 后再调用 EnsEntry::Update()
inline void Install() { InstallLogSink(); }

}  // namespace ue
}  // namespace ens

#endif  // ENS_WITH_UE
