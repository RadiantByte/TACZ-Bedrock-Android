#pragma once
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>

namespace tacz::android {

class HeldInput {
public:
    struct State { bool down = false; unsigned taps = 0; };
    void set(bool down) {
        std::lock_guard lock(mutex_);
        if (down && !state_.down) state_.taps = std::min(4u, state_.taps + 1);
        state_.down = down;
    }
    State take() { std::lock_guard lock(mutex_); auto s=state_; state_.taps=0; return s; }
    void reset() { std::lock_guard lock(mutex_); state_={}; }
private:
    std::mutex mutex_;
    State state_;
};

enum class InputDomain { Gameplay, Refit, Workbench, Weapon, System };
class InputDispatch {
public:
    using Clock = std::chrono::steady_clock;
    struct Action {
        std::function<void()> run;
        InputDomain domain;
        uint64_t epoch;
        int key;
        Clock::time_point at;
    };
    struct Stats { size_t depth=0, peak=0; uint64_t dropped=0, stale=0, coalesced=0; };
    static constexpr size_t capacity = 32;
    bool push(std::function<void()> fn, InputDomain domain, int key=0, bool replace=false, uint64_t expectedEpoch=0) {
        std::lock_guard lock(mutex_);
        if(expectedEpoch && expectedEpoch!=epoch_) {++stats_.stale;return true;}
        const auto now=Clock::now();

        if (replace && !queue_.empty()) {
            auto& tail=queue_.back();
            if(tail.epoch==epoch_ && tail.domain==domain && tail.key==key) {
                tail.run=std::move(fn); tail.at=now; ++stats_.coalesced; return true;
            }
        }
        if(queue_.size()>=capacity) { ++stats_.dropped; return false; }
        queue_.push_back({std::move(fn),domain,epoch_,key,now});
        stats_.peak=std::max(stats_.peak,queue_.size()); return true;
    }
    std::optional<Action> pop(InputDomain current, bool allowed) {
        std::lock_guard lock(mutex_);
        while(!queue_.empty()) {
            Action a=std::move(queue_.front()); queue_.pop_front();
            const bool system=a.domain==InputDomain::System;
            const bool fits=a.domain==current || (a.domain==InputDomain::Weapon &&
                (current==InputDomain::Gameplay || current==InputDomain::Refit));
            const auto age=std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-a.at).count();
            const int ttl=system?10000:(a.domain==InputDomain::Gameplay?350:1000);
            if(age>ttl || (!system && (a.epoch!=epoch_ || !allowed || !fits))) {++stats_.stale;continue;}
            return a;
        }
        return {};
    }

    void invalidate() {
        std::lock_guard lock(mutex_); ++epoch_;
        for(auto it=queue_.begin();it!=queue_.end();) {
            if(it->domain!=InputDomain::System) {it=queue_.erase(it);++stats_.stale;} else ++it;
        }
    }
    uint64_t epoch() const {std::lock_guard lock(mutex_);return epoch_;}
    void clear() {std::lock_guard lock(mutex_);queue_.clear();++epoch_;}
    Stats stats() const {std::lock_guard lock(mutex_);auto s=stats_;s.depth=queue_.size();return s;}
private:
    mutable std::mutex mutex_;
    std::deque<Action> queue_;
    uint64_t epoch_=1;
    Stats stats_;
};
}
