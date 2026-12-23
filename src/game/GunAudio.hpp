#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace tacz::android {

struct AudioStats {
    bool enabled = true;
    bool streamReady = false;
    int sampleRate = 48000;
    size_t cachedClips = 0;
    size_t cachedBytes = 0;
    uint64_t playedCount = 0;
    uint64_t decodeErrors = 0;
    int activeVoices = 0;
};

class GunAudio {
public:
    using ReadFileFn = std::function<std::optional<std::string>(const std::string& assetPath)>;

    GunAudio();
    ~GunAudio();

    GunAudio(const GunAudio&) = delete;
    GunAudio& operator=(const GunAudio&) = delete;

    void start(ReadFileFn reader);
    void stop();

    void clearCache();
    void stopAll();
    void setEnabled(bool enabled);
    void setMasterVolume(float volume);

    void playAsset(const std::string& assetPath, float volume = 1.0f, float pitch = 1.0f);

    [[nodiscard]] AudioStats stats() const;

private:
    struct PcmClip {
        std::string key;
        int sampleRate = 48000;
        std::vector<int16_t> stereo;
        [[nodiscard]] size_t frames() const { return stereo.size() / 2; }
        [[nodiscard]] size_t byteSize() const { return stereo.size() * sizeof(int16_t); }
    };

    struct PendingPlay {
        std::string assetPath;
        float volume = 1.0f;
        float pitch = 1.0f;
        double queuedAt = 0.0;
        uint64_t generation = 0;
    };

    struct Voice {
        std::shared_ptr<const PcmClip> clip;
        double framePos = 0.0;
        double step = 1.0;
        float gain = 1.0f;
        bool active = false;
    };

    struct AAudioApi;

    void workerLoop();
    std::shared_ptr<const PcmClip> loadOrDecodeLocked(const std::string& assetPath, const ReadFileFn& reader);
    void spawnVoice(std::shared_ptr<const PcmClip> clip, float volume, float pitch);
    bool ensureStreamOpen();
    void closeStream();
    int32_t mixCallback(float* output, int32_t numFrames);

    static int32_t sDataCallback(void* stream, void* userData, void* audioData, int32_t numFrames);
    static void sErrorCallback(void* stream, void* userData, int32_t error);

    std::unique_ptr<AAudioApi> mApi;
    void* mStream = nullptr;
    std::atomic<int> mStreamRate{48000};
    std::atomic<bool> mStreamReady{false};
    std::atomic<bool> mStreamNeedsReopen{false};

    std::atomic<bool> mEnabled{true};
    std::atomic<float> mMasterVolume{0.9f};
    std::atomic<bool> mRunning{false};
    std::atomic<uint64_t> mPlayedCount{0};
    std::atomic<uint64_t> mDecodeErrors{0};
    std::atomic<uint64_t> mStopGeneration{0};

    mutable std::mutex mQueueMutex;
    std::condition_variable mQueueCv;
    ReadFileFn mReader;
    std::deque<PendingPlay> mQueue;
    std::unordered_map<std::string, double> mLastTriggerTime;
    std::thread mWorker;

    mutable std::mutex mCacheMutex;
    std::list<std::shared_ptr<PcmClip>> mLru;
    std::unordered_map<std::string, std::list<std::shared_ptr<PcmClip>>::iterator> mCacheMap;
    std::unordered_map<std::string, bool> mMissingCache;
    size_t mCacheBytes = 0;

    static constexpr size_t kMaxVoices = 16;
    mutable std::mutex mVoiceMutex;
    Voice mVoices[kMaxVoices];
};

}
