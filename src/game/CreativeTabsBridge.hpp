#pragma once

#include <atomic>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace tacz::android {

struct CreativeTabCatalog {

    std::vector<std::pair<std::string, std::string>> guns;

    std::vector<std::string> ammos;

    std::vector<std::string> attachments;

    std::vector<std::string> other;
};

class CreativeTabsBridge {
public:

    void setEnabled(bool enabled);
    void setCatalog(CreativeTabCatalog catalog);

    bool trySync();

    void shutdown();

    [[nodiscard]] bool isPublished() const { return mPublished.load(std::memory_order_acquire); }
    [[nodiscard]] int publishedTabCount() const { return mTabCount.load(std::memory_order_relaxed); }

private:
    std::mutex mMutex;
    CreativeTabCatalog mCatalog;
    bool mHasCatalog = false;
    bool mDirty = false;
    bool mEnabled = true;
    const void* mApi = nullptr;
    uint64_t mProvider = 0;
    std::atomic<bool> mPublished{false};
    std::atomic<int> mTabCount{0};
};

}
