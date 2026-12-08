// 日志：默认输出到 stderr；UE 适配层可替换 sink
#pragma once

#include <functional>
#include <string>

namespace ens {

enum class LogLevel { Info, Warning, Error };

using LogSink = std::function<void(LogLevel, const std::string&)>;

// 安装自定义日志出口（UE 侧调用 UE_LOG，标准库侧保持默认）
void SetLogSink(LogSink sink);

void Log(LogLevel level, const std::string& message);
void LogInfo(const std::string& message);
void LogWarning(const std::string& message);
void LogError(const std::string& message);

// 捕获异常并记录（对应 C# Utils.Debug.ErrorCaught）
void LogCaught(const std::exception& e);

}  // namespace ens
