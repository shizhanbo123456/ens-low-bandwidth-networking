#include "ens/buffer.hpp"

namespace ens {

BytesPool& BytesPool::Instance() {
    static BytesPool instance;
    return instance;
}

BytesPool::BytesPool() : sizes_{4, 8, 16, 32, 64, 128, 256, 512, 1024, 1400, 2048} {}

int BytesPool::ClassOf(int length) const {
    for (int s : sizes_)
        if (s >= length) return s;
    return -1;
}

Bytes BytesPool::Get(int length) {
    if (length <= 0) return Bytes();
    int cls = ClassOf(length);
    if (cls < 0) return Bytes(static_cast<size_t>(length), 0);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto& pool = pools_[cls];
        if (!pool.empty()) {
            Bytes buffer = std::move(pool.back());
            pool.pop_back();
            return buffer;
        }
    }
    return Bytes(static_cast<size_t>(cls), 0);
}

void BytesPool::Return(Bytes&& buffer) {
    if (buffer.empty()) return;
    int cls = ClassOf(static_cast<int>(buffer.size()));
    if (cls < 0 || static_cast<int>(buffer.size()) != cls) return;
    std::lock_guard<std::mutex> lock(mutex_);
    auto& pool = pools_[cls];
    if (pool.size() >= 64) return;  // 防止池无限增长
    pool.push_back(std::move(buffer));
}

}  // namespace ens
