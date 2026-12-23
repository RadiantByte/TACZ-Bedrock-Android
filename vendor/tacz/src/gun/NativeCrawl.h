#pragma once

namespace tacz::gun {

// Read-only adapter, not permission to enter a pose. Swimming wins when native
// flags coexist; sneak/ground/can_crawl do not override forced low-ceiling crawl.
inline constexpr bool nativeCrawl(bool crawling, bool swimming) {
    return crawling && !swimming;
}

inline constexpr float crawlRecoilMultiplier(bool crawling, float configured = .5f) {
    return crawling ? configured : 1.f;
}

} // namespace tacz::gun
