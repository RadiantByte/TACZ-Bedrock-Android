#include "GunAudio.hpp"

#include <algorithm>
#include <android/log.h>
#include <chrono>
#include <cmath>
#include <cstring>
#include <dlfcn.h>

#define STB_VORBIS_HEADER_ONLY
#include <stb_vorbis.c>

namespace tacz::android {
namespace {

constexpr const char* kTag = "TaCZ-Audio";
constexpr size_t kMaxCacheBytes = 24u * 1024u * 1024u;
constexpr size_t kMaxQueueSize = 32;
constexpr double kMinRetriggerSec = 0.018;

constexpr int32_t kAAudioOk = 0;
constexpr int32_t kAAudioDirectionOutput = 0;
constexpr int32_t kAAudioFormatPcmFloat = 2;
constexpr int32_t kAAudioSharingModeShared = 1;
constexpr int32_t kAAudioPerfLowLatency = 12;
constexpr int32_t kAAudioUsageGame = 14;
constexpr int32_t kAAudioContentSonification = 4;
constexpr int32_t kAAudioCallbackContinue = 0;

double nowMonotonicSec() {
    using clock = std::chrono::steady_clock;
    return std::chrono::duration<double>(clock::now().time_since_epoch()).count();
}

}

struct GunAudio::AAudioApi {
    void* lib = nullptr;
    using DataCb = int32_t (*)(void*, void*, void*, int32_t);
    using ErrorCb = void (*)(void*, void*, int32_t);

    int32_t (*createStreamBuilder)(void**) = nullptr;
    int32_t (*builderDelete)(void*) = nullptr;
    void (*builderSetDirection)(void*, int32_t) = nullptr;
    void (*builderSetFormat)(void*, int32_t) = nullptr;
    void (*builderSetChannelCount)(void*, int32_t) = nullptr;
    void (*builderSetSampleRate)(void*, int32_t) = nullptr;
    void (*builderSetSharingMode)(void*, int32_t) = nullptr;
    void (*builderSetPerformanceMode)(void*, int32_t) = nullptr;
    void (*builderSetUsage)(void*, int32_t) = nullptr;
    void (*builderSetContentType)(void*, int32_t) = nullptr;
    void (*builderSetDataCallback)(void*, DataCb, void*) = nullptr;
    void (*builderSetErrorCallback)(void*, ErrorCb, void*) = nullptr;
    int32_t (*builderOpenStream)(void*, void**) = nullptr;
    int32_t (*streamClose)(void*) = nullptr;
    int32_t (*streamRequestStart)(void*) = nullptr;
    int32_t (*streamRequestStop)(void*) = nullptr;
    int32_t (*streamGetSampleRate)(void*) = nullptr;

    bool load() {
        if (lib) return true;
        lib = dlopen("libaaudio.so", RTLD_NOW);
        if (!lib) {
            __android_log_print(ANDROID_LOG_WARN, kTag, "libaaudio.so unavailable: %s", dlerror());
            return false;
        }
        auto sym = [this](auto& fn, const char* name) {
            fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(dlsym(lib, name));
            return fn != nullptr;
        };
        const bool ok =
            sym(createStreamBuilder, "AAudio_createStreamBuilder") &&
            sym(builderDelete, "AAudioStreamBuilder_delete") &&
            sym(builderSetDirection, "AAudioStreamBuilder_setDirection") &&
            sym(builderSetFormat, "AAudioStreamBuilder_setFormat") &&
            sym(builderSetChannelCount, "AAudioStreamBuilder_setChannelCount") &&
            sym(builderSetSampleRate, "AAudioStreamBuilder_setSampleRate") &&
            sym(builderSetSharingMode, "AAudioStreamBuilder_setSharingMode") &&
            sym(builderSetPerformanceMode, "AAudioStreamBuilder_setPerformanceMode") &&
            sym(builderSetDataCallback, "AAudioStreamBuilder_setDataCallback") &&
            sym(builderSetErrorCallback, "AAudioStreamBuilder_setErrorCallback") &&
            sym(builderOpenStream, "AAudioStreamBuilder_openStream") &&
            sym(streamClose, "AAudioStream_close") &&
            sym(streamRequestStart, "AAudioStream_requestStart") &&
            sym(streamRequestStop, "AAudioStream_requestStop") &&
            sym(streamGetSampleRate, "AAudioStream_getSampleRate");

        sym(builderSetUsage, "AAudioStreamBuilder_setUsage");
        sym(builderSetContentType, "AAudioStreamBuilder_setContentType");
        if (!ok) {
            __android_log_print(ANDROID_LOG_WARN, kTag, "Missing required AAudio symbols");
            dlclose(lib);
            lib = nullptr;
            return false;
        }
        return true;
    }

    ~AAudioApi() {
        if (lib) {
            dlclose(lib);
            lib = nullptr;
        }
    }
};

GunAudio::GunAudio() : mApi(std::make_unique<AAudioApi>()) {}

GunAudio::~GunAudio() {
    stop();
}

void GunAudio::start(ReadFileFn reader) {
    stop();
    {
        std::lock_guard lock(mQueueMutex);
        mReader = std::move(reader);
        mQueue.clear();
        mLastTriggerTime.clear();
    }
    mRunning.store(true, std::memory_order_release);
    mWorker = std::thread(&GunAudio::workerLoop, this);
}

void GunAudio::stop() {
    if (mRunning.exchange(false, std::memory_order_acq_rel)) {
        mQueueCv.notify_all();
        if (mWorker.joinable()) mWorker.join();
    }
    closeStream();
    {
        std::lock_guard lock(mVoiceMutex);
        for (auto& v : mVoices) v = Voice{};
    }
    {
        std::lock_guard lock(mQueueMutex);
        mQueue.clear();
        mReader = nullptr;
    }
}

void GunAudio::stopAll() {
    mStopGeneration.fetch_add(1, std::memory_order_acq_rel);
    {
        std::lock_guard lock(mQueueMutex);
        mQueue.clear();
        mLastTriggerTime.clear();
    }
    {
        std::lock_guard lock(mVoiceMutex);
        for (auto& v : mVoices) {
            v.active = false;
            v.clip.reset();
        }
    }
}

void GunAudio::clearCache() {
    std::lock_guard lock(mCacheMutex);
    mLru.clear();
    mCacheMap.clear();
    mMissingCache.clear();
    mCacheBytes = 0;
}

void GunAudio::setEnabled(bool enabled) {
    mEnabled.store(enabled, std::memory_order_relaxed);
    if (!enabled) {
        std::lock_guard lock(mVoiceMutex);
        for (auto& v : mVoices) v.active = false;
    }
}

void GunAudio::setMasterVolume(float volume) {
    mMasterVolume.store(std::clamp(volume, 0.0f, 2.0f), std::memory_order_relaxed);
}

void GunAudio::playAsset(const std::string& assetPath, float volume, float pitch) {
    if (!mEnabled.load(std::memory_order_relaxed) || !mRunning.load(std::memory_order_acquire)) return;
    if (assetPath.empty() || volume <= 0.001f) return;

    const double now = nowMonotonicSec();
    {
        std::lock_guard lock(mQueueMutex);
        auto it = mLastTriggerTime.find(assetPath);
        if (it != mLastTriggerTime.end() && (now - it->second) < kMinRetriggerSec) {
            return;
        }
        mLastTriggerTime[assetPath] = now;
        if (mLastTriggerTime.size() > 256) {
            mLastTriggerTime.clear();
            mLastTriggerTime[assetPath] = now;
        }
        if (mQueue.size() >= kMaxQueueSize) {
            mQueue.pop_front();
        }
        mQueue.push_back(PendingPlay{
            assetPath,
            std::clamp(volume, 0.0f, 2.5f),
            std::clamp(pitch, 0.35f, 2.5f),
            now,
            mStopGeneration.load(std::memory_order_acquire),
        });
    }
    mQueueCv.notify_one();
}

AudioStats GunAudio::stats() const {
    AudioStats s;
    s.enabled = mEnabled.load(std::memory_order_relaxed);
    s.streamReady = mStreamReady.load(std::memory_order_relaxed);
    s.sampleRate = mStreamRate.load(std::memory_order_relaxed);
    s.playedCount = mPlayedCount.load(std::memory_order_relaxed);
    s.decodeErrors = mDecodeErrors.load(std::memory_order_relaxed);
    {
        std::lock_guard lock(mCacheMutex);
        s.cachedClips = mLru.size();
        s.cachedBytes = mCacheBytes;
    }
    {
        std::lock_guard lock(mVoiceMutex);
        int active = 0;
        for (const auto& v : mVoices) {
            if (v.active) active++;
        }
        s.activeVoices = active;
    }
    return s;
}

bool GunAudio::ensureStreamOpen() {
    if (mStream && mStreamNeedsReopen.exchange(false, std::memory_order_acq_rel)) {
        closeStream();
    }
    if (mStream) return true;
    if (!mApi->load()) return false;

    void* builder = nullptr;
    if (mApi->createStreamBuilder(&builder) != kAAudioOk || !builder) {
        return false;
    }
    mApi->builderSetDirection(builder, kAAudioDirectionOutput);
    mApi->builderSetFormat(builder, kAAudioFormatPcmFloat);
    mApi->builderSetChannelCount(builder, 2);
    mApi->builderSetSampleRate(builder, 48000);
    mApi->builderSetSharingMode(builder, kAAudioSharingModeShared);
    mApi->builderSetPerformanceMode(builder, kAAudioPerfLowLatency);
    if (mApi->builderSetUsage) mApi->builderSetUsage(builder, kAAudioUsageGame);
    if (mApi->builderSetContentType) mApi->builderSetContentType(builder, kAAudioContentSonification);
    mApi->builderSetDataCallback(builder, &GunAudio::sDataCallback, this);
    mApi->builderSetErrorCallback(builder, &GunAudio::sErrorCallback, this);

    void* stream = nullptr;
    const int32_t openRc = mApi->builderOpenStream(builder, &stream);
    mApi->builderDelete(builder);
    if (openRc != kAAudioOk || !stream) {
        __android_log_print(ANDROID_LOG_WARN, kTag, "AAudio openStream failed rc=%d", openRc);
        return false;
    }

    const int32_t rate = mApi->streamGetSampleRate(stream);
    mStreamRate.store(rate > 8000 ? rate : 48000, std::memory_order_relaxed);
    const int32_t startRc = mApi->streamRequestStart(stream);
    if (startRc != kAAudioOk) {
        __android_log_print(ANDROID_LOG_WARN, kTag, "AAudio requestStart failed rc=%d", startRc);
        mApi->streamClose(stream);
        return false;
    }

    mStream = stream;
    mStreamReady.store(true, std::memory_order_relaxed);
    __android_log_print(ANDROID_LOG_INFO, kTag, "AAudio stream ready @ %d Hz stereo float32", mStreamRate.load());
    return true;
}

void GunAudio::closeStream() {
    mStreamReady.store(false, std::memory_order_relaxed);
    if (mStream && mApi && mApi->lib) {
        mApi->streamRequestStop(mStream);
        mApi->streamClose(mStream);
    }
    mStream = nullptr;
}

std::shared_ptr<const GunAudio::PcmClip> GunAudio::loadOrDecodeLocked(
    const std::string& assetPath,
    const ReadFileFn& reader
) {
    {
        std::lock_guard lock(mCacheMutex);
        auto it = mCacheMap.find(assetPath);
        if (it != mCacheMap.end()) {
            mLru.splice(mLru.begin(), mLru, it->second);
            return *it->second;
        }
        if (mMissingCache.find(assetPath) != mMissingCache.end()) {
            return nullptr;
        }
    }

    if (!reader) return nullptr;
    auto bytes = reader(assetPath);
    if (!bytes || bytes->empty()) {
        std::lock_guard lock(mCacheMutex);
        if (mMissingCache.size() < 512) mMissingCache.emplace(assetPath, true);
        return nullptr;
    }

    if (bytes->size() > 8u * 1024u * 1024u) {
        mDecodeErrors.fetch_add(1, std::memory_order_relaxed);
        return nullptr;
    }
    int error = 0;
    std::unique_ptr<stb_vorbis, decltype(&stb_vorbis_close)> decoder(
        stb_vorbis_open_memory(reinterpret_cast<const unsigned char*>(bytes->data()),
                               static_cast<int>(bytes->size()), &error, nullptr), &stb_vorbis_close);
    if (!decoder) { mDecodeErrors.fetch_add(1, std::memory_order_relaxed); return nullptr; }
    const auto info = stb_vorbis_get_info(decoder.get());
    const auto length = stb_vorbis_stream_length_in_samples(decoder.get());

    if (info.sample_rate < 8000 || info.sample_rate > 192000 || info.channels < 1 || info.channels > 8 ||
        length == 0 || length > info.sample_rate * 16u) {
        mDecodeErrors.fetch_add(1, std::memory_order_relaxed);
        __android_log_print(ANDROID_LOG_WARN, kTag, "Rejected oversized/invalid clip '%s'", assetPath.c_str());
        return nullptr;
    }
    auto clip = std::make_shared<PcmClip>();
    clip->key = assetPath;

    const unsigned factor = info.sample_rate % 48000u == 0 ? info.sample_rate / 48000u :
                            (info.sample_rate % 44100u == 0 ? info.sample_rate / 44100u : 1u);
    const unsigned divisor = std::max(1u, factor);
    clip->sampleRate = static_cast<int>(info.sample_rate / divisor);
    const size_t capacityFrames = (static_cast<size_t>(length) + divisor - 1) / divisor;
    clip->stereo.resize(capacityFrames * 2u);
    int16_t block[4096 * 2];
    size_t writtenFrames = 0;
    int32_t sumLeft = 0, sumRight = 0;
    unsigned count = 0;
    for (;;) {
        const int got = stb_vorbis_get_samples_short_interleaved(decoder.get(), 2, block, 4096 * 2);
        if (got <= 0) break;
        for (int i = 0; i < got; ++i) {
            sumLeft += block[i * 2]; sumRight += block[i * 2 + 1]; ++count;
            if (count == divisor) {
                if (writtenFrames >= capacityFrames) { mDecodeErrors.fetch_add(1); return nullptr; }
                clip->stereo[writtenFrames * 2] = static_cast<int16_t>(sumLeft / static_cast<int32_t>(divisor));
                clip->stereo[writtenFrames * 2 + 1] = static_cast<int16_t>(sumRight / static_cast<int32_t>(divisor));
                ++writtenFrames; sumLeft = sumRight = 0; count = 0;
            }
        }
    }
    if (writtenFrames == 0) { mDecodeErrors.fetch_add(1, std::memory_order_relaxed); return nullptr; }
    clip->stereo.resize(writtenFrames * 2u);

    const size_t clipBytes = clip->byteSize();
    {
        std::lock_guard lock(mCacheMutex);
        if (auto it = mCacheMap.find(assetPath); it != mCacheMap.end()) {
            return *it->second;
        }
        while (mCacheBytes + clipBytes > kMaxCacheBytes && !mLru.empty()) {
            auto& tail = mLru.back();
            mCacheBytes = (mCacheBytes >= tail->byteSize()) ? (mCacheBytes - tail->byteSize()) : 0;
            mCacheMap.erase(tail->key);
            mLru.pop_back();
        }
        mLru.push_front(clip);
        mCacheMap.emplace(assetPath, mLru.begin());
        mCacheBytes += clipBytes;
    }
    return clip;
}

void GunAudio::spawnVoice(std::shared_ptr<const PcmClip> clip, float volume, float pitch) {
    if (!clip || clip->frames() == 0) return;
    const double outRate = static_cast<double>(std::max(8000, mStreamRate.load(std::memory_order_relaxed)));
    const double step = (static_cast<double>(clip->sampleRate) / outRate) * static_cast<double>(pitch);

    std::lock_guard lock(mVoiceMutex);

    size_t bestIdx = 0;
    double bestProgress = -1.0;
    for (size_t i = 0; i < kMaxVoices; ++i) {
        if (!mVoices[i].active) {
            bestIdx = i;
            break;
        }
        const double prog = mVoices[i].framePos / std::max(1.0, static_cast<double>(mVoices[i].clip->frames()));
        if (prog > bestProgress) {
            bestProgress = prog;
            bestIdx = i;
        }
    }
    mVoices[bestIdx] = Voice{
        std::move(clip),
        0.0,
        std::clamp(step, 0.1, 8.0),
        volume,
        true,
    };
    mPlayedCount.fetch_add(1, std::memory_order_relaxed);
}

void GunAudio::workerLoop() {
    while (mRunning.load(std::memory_order_acquire)) {
        PendingPlay req;
        ReadFileFn readerCopy;
        {
            std::unique_lock lock(mQueueMutex);
            mQueueCv.wait(lock, [this] {
                return !mRunning.load(std::memory_order_acquire) || !mQueue.empty() ||
                       mStreamNeedsReopen.load(std::memory_order_relaxed);
            });
            if (!mRunning.load(std::memory_order_acquire)) break;
            if (mQueue.empty()) {
                if (mStreamNeedsReopen.load(std::memory_order_relaxed)) {
                    lock.unlock();
                    ensureStreamOpen();
                }
                continue;
            }
            req = std::move(mQueue.front());
            mQueue.pop_front();
            readerCopy = mReader;
        }

        if (!mEnabled.load(std::memory_order_relaxed)) continue;
        if (req.generation != mStopGeneration.load(std::memory_order_acquire)) continue;

        if (nowMonotonicSec() - req.queuedAt > 0.35) continue;

        std::shared_ptr<const PcmClip> clip;
        try { clip = loadOrDecodeLocked(req.assetPath, readerCopy); }
        catch (const std::exception& ex) {
            mDecodeErrors.fetch_add(1, std::memory_order_relaxed);
            __android_log_print(ANDROID_LOG_WARN, kTag, "Decode exception: %s", ex.what());
            continue;
        }
        if (!clip) continue;
        if (req.generation != mStopGeneration.load(std::memory_order_acquire)) continue;
        if (!ensureStreamOpen()) continue;
        spawnVoice(std::move(clip), req.volume, req.pitch);
    }
}

int32_t GunAudio::mixCallback(float* output, int32_t numFrames) {
    if (!output || numFrames <= 0) return kAAudioCallbackContinue;
    const size_t totalSamples = static_cast<size_t>(numFrames) * 2u;
    std::memset(output, 0, totalSamples * sizeof(float));

    if (!mEnabled.load(std::memory_order_relaxed)) return kAAudioCallbackContinue;
    const float master = mMasterVolume.load(std::memory_order_relaxed);
    if (master <= 0.0001f) return kAAudioCallbackContinue;

    std::unique_lock lock(mVoiceMutex, std::try_to_lock);
    if (!lock.owns_lock()) return kAAudioCallbackContinue;

    constexpr float kInv32768 = 1.0f / 32768.0f;
    for (auto& v : mVoices) {
        if (!v.active || !v.clip) continue;
        const size_t frames = v.clip->frames();
        const int16_t* pcm = v.clip->stereo.data();
        const float g = v.gain * master * kInv32768;
        double pos = v.framePos;
        const double step = v.step;

        for (int32_t f = 0; f < numFrames; ++f) {
            const size_t i0 = static_cast<size_t>(pos);
            if (i0 >= frames) {
                v.active = false;
                v.clip.reset();
                break;
            }
            const size_t i1 = (i0 + 1u < frames) ? (i0 + 1u) : i0;
            const float frac = static_cast<float>(pos - static_cast<double>(i0));
            const float l0 = static_cast<float>(pcm[i0 * 2u]);
            const float r0 = static_cast<float>(pcm[i0 * 2u + 1u]);
            const float l1 = static_cast<float>(pcm[i1 * 2u]);
            const float r1 = static_cast<float>(pcm[i1 * 2u + 1u]);
            output[static_cast<size_t>(f) * 2u] += (l0 + (l1 - l0) * frac) * g;
            output[static_cast<size_t>(f) * 2u + 1u] += (r0 + (r1 - r0) * frac) * g;
            pos += step;
        }
        if (v.active) v.framePos = pos;
    }

    for (size_t i = 0; i < totalSamples; ++i) {
        const float s = output[i];
        if (s > 0.85f || s < -0.85f) {
            output[i] = std::tanh(s);
        }
    }
    return kAAudioCallbackContinue;
}

int32_t GunAudio::sDataCallback(void*, void* userData, void* audioData, int32_t numFrames) {
    auto* self = static_cast<GunAudio*>(userData);
    return self ? self->mixCallback(static_cast<float*>(audioData), numFrames) : kAAudioCallbackContinue;
}

void GunAudio::sErrorCallback(void*, void* userData, int32_t error) {
    auto* self = static_cast<GunAudio*>(userData);
    if (!self) return;
    __android_log_print(ANDROID_LOG_WARN, kTag, "AAudio stream error=%d; scheduling reopen", error);
    self->mStreamReady.store(false, std::memory_order_relaxed);
    self->mStreamNeedsReopen.store(true, std::memory_order_relaxed);
    self->mQueueCv.notify_one();
}

}
