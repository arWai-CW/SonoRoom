// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// SonoRoom native OBS Studio audio source plugin.

#include "obs-abi.h"

#include <RoomObsTransport.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("sonoroom-obs-source", "en-US")

namespace
{
using namespace roomstream::obs;

constexpr uint32_t kBlockFrames = 480u;       // 10 ms at 48 kHz
constexpr uint32_t kMaxLatencyFrames = 4800u; // 100 ms at 48 kHz
constexpr auto kTickInterval = std::chrono::milliseconds(10);
constexpr auto kReopenInterval = std::chrono::milliseconds(500);

inline constexpr const char* kSourceId = "sonoroom_audio_source";
inline constexpr const char* kSourceNameKey = "SonoRoomAudioSource";
inline constexpr const char* kSourceDescriptionKey = "SonoRoomAudioSourceDescription";

class SharedReceiver
{
public:
    static SharedReceiver& instance()
    {
        static SharedReceiver receiver;
        return receiver;
    }

    void addSource(obs_source_t* source)
    {
        std::lock_guard<std::mutex> joinLock(joinMutex_);
        bool needJoin = false;
        {
            std::lock_guard<std::mutex> lock(sourcesMutex_);
            if (std::find(sources_.begin(), sources_.end(), source) == sources_.end())
                sources_.push_back(source);
            needJoin = !running_.load(std::memory_order_acquire) && worker_.joinable();
        }

        if (needJoin) {
            if (worker_.get_id() != std::this_thread::get_id()) {
                worker_.join();
            } else {
                std::lock_guard<std::mutex> lock(sourcesMutex_);
                if (!sources_.empty())
                    running_.store(true, std::memory_order_release);
                return;
            }
        }

        std::lock_guard<std::mutex> lock(sourcesMutex_);
        if (!sources_.empty() && !running_.load(std::memory_order_acquire)) {
            running_.store(true, std::memory_order_release);
            worker_ = std::thread(&SharedReceiver::workerLoop, this);
        }
    }

    void removeSource(obs_source_t* source)
    {
        std::lock_guard<std::mutex> joinLock(joinMutex_);
        bool shouldJoinWorker = false;

        {
            std::unique_lock<std::mutex> lock(sourcesMutex_);
            const auto firstRemoved = std::remove(sources_.begin(), sources_.end(), source);
            sources_.erase(firstRemoved, sources_.end());

            const bool onWorkerThread = dispatching_ && dispatchThreadId_ == std::this_thread::get_id();
            if (dispatching_ && !onWorkerThread)
                dispatchCv_.wait(lock, [this] { return !dispatching_; });

            if (sources_.empty() && running_.load(std::memory_order_acquire)) {
                running_.store(false, std::memory_order_release);
                shouldJoinWorker = !onWorkerThread;
            }
        }

        if (shouldJoinWorker) {
            {
                std::lock_guard<std::mutex> waitLock(waitMutex_);
            }
            waitCv_.notify_all();
            if (worker_.joinable() && worker_.get_id() != std::this_thread::get_id())
                worker_.join();
        }
    }

private:
    SharedReceiver() = default;

    ~SharedReceiver()
    {
        std::lock_guard<std::mutex> joinLock(joinMutex_);
        {
            std::lock_guard<std::mutex> lock(sourcesMutex_);
            sources_.clear();
            running_.store(false, std::memory_order_release);
        }
        {
            std::lock_guard<std::mutex> waitLock(waitMutex_);
        }
        waitCv_.notify_all();
        if (worker_.joinable() && worker_.get_id() != std::this_thread::get_id())
            worker_.join();
    }

    SharedReceiver(const SharedReceiver&) = delete;
    SharedReceiver& operator=(const SharedReceiver&) = delete;

    void ensureOpen()
    {
        if (ring_)
            return;

        const size_t bytes = requiredSharedMemoryBytes(kCapacityFrames, kChannels);
        const std::string shmName = defaultSharedMemoryName();
        SharedMemory opened = SharedMemory::openOrCreate(shmName.c_str(), bytes);
        if (!opened.isOpen())
            return;

        auto shm = std::make_unique<SharedMemory>(std::move(opened));

        if (!RingBuffer::ensureInitialized(shm->data(), shm->size(), kCapacityFrames, kChannels, kSampleRate))
            return;

        auto ring = std::make_unique<RingBuffer>(shm->data(), shm->size());
        if (!ring->isCompatible())
            return;

        ring->discardAll();
        shm_ = std::move(shm);
        ring_ = std::move(ring);
    }

    void closeShared()
    {
        ring_.reset();
        if (shm_) {
            shm_->close();
            shm_.reset();
        }
    }

    void processBlock()
    {
        if (!ring_)
            return;

        const uint32_t available = ring_->availableToRead();
        if (available > kMaxLatencyFrames) {
            ring_->discardAll();
            ring_->touchConsumer();
            return;
        }

        ring_->touchConsumer();

        if (available < kBlockFrames)
            return;

        constexpr uint32_t kMaxBlocksPerTick = 4u;
        uint32_t blocksProcessed = 0u;
        while (blocksProcessed < kMaxBlocksPerTick && ring_->availableToRead() >= kBlockFrames) {
            float interleaved[kBlockFrames * kChannels] = {};
            const uint32_t frames = ring_->read(interleaved, kBlockFrames);
            if (frames == 0u)
                break;

            alignas(32) float left[kBlockFrames];
            alignas(32) float right[kBlockFrames];

            for (uint32_t i = 0; i < frames; ++i) {
                left[i] = interleaved[i * kChannels];
                right[i] = interleaved[i * kChannels + 1u];
            }

            obs_source_audio audio = {};
            audio.data[0] = reinterpret_cast<const uint8_t*>(left);
            audio.data[1] = reinterpret_cast<const uint8_t*>(right);
            audio.frames = frames;
            audio.speakers = SPEAKERS_STEREO;
            audio.format = AUDIO_FORMAT_FLOAT_PLANAR;
            audio.samples_per_sec = kSampleRate;
            audio.timestamp = os_gettime_ns();

            dispatchSources_.clear();
            {
                std::lock_guard<std::mutex> lock(sourcesMutex_);
                if (!sources_.empty()) {
                    dispatchSources_ = sources_;
                    dispatching_ = true;
                    dispatchThreadId_ = std::this_thread::get_id();
                }
            }

            if (!dispatchSources_.empty()) {
                struct DispatchGuard {
                    SharedReceiver& self;
                    ~DispatchGuard()
                    {
                        {
                            std::lock_guard<std::mutex> lock(self.sourcesMutex_);
                            self.dispatching_ = false;
                            self.dispatchThreadId_ = {};
                        }
                        self.dispatchCv_.notify_all();
                    }
                } guard{*this};

                for (obs_source_t* source : dispatchSources_) {
                    bool stillActive = false;
                    {
                        std::lock_guard<std::mutex> lock(sourcesMutex_);
                        stillActive = std::find(sources_.begin(), sources_.end(), source) != sources_.end();
                    }
                    if (stillActive)
                        obs_source_output_audio(source, &audio);
                }
            }
            ++blocksProcessed;
        }
    }

    void workerLoop()
    {
        using clock = std::chrono::steady_clock;

        ensureOpen();
        auto nextTick = clock::now();
        auto lastOpenAttempt = clock::now();

        while (running_.load(std::memory_order_acquire)) {
            nextTick += kTickInterval;
            {
                std::unique_lock<std::mutex> waitLock(waitMutex_);
                if (waitCv_.wait_until(waitLock, nextTick,
                                       [this] { return !running_.load(std::memory_order_acquire); }))
                    break;
            }

            const auto now = clock::now();
            if (nextTick + std::chrono::milliseconds(100) < now)
                nextTick = now;

            if (!ring_) {
                if (now - lastOpenAttempt >= kReopenInterval) {
                    lastOpenAttempt = now;
                    ensureOpen();
                }
                continue;
            }

            processBlock();
        }

        closeShared();
    }

    // Serializes source list changes and worker start/stop.
    std::mutex joinMutex_;
    std::mutex sourcesMutex_;
    std::mutex waitMutex_;
    std::condition_variable waitCv_;
    std::condition_variable dispatchCv_;
    std::vector<obs_source_t*> sources_;
    std::vector<obs_source_t*> dispatchSources_;
    std::thread::id dispatchThreadId_;
    bool dispatching_ = false;
    std::thread worker_;
    std::atomic<bool> running_{false};

    // Owned and accessed only by the worker thread.
    std::unique_ptr<SharedMemory> shm_;
    std::unique_ptr<RingBuffer> ring_;
};

const char* sourceGetName(void*)
{
    return obs_module_text(kSourceNameKey);
}

void* sourceCreate(obs_data_t*, obs_source_t* source)
{
    if (source != nullptr)
        SharedReceiver::instance().addSource(source);
    return source;
}

void sourceDestroy(void* data)
{
    auto* source = static_cast<obs_source_t*>(data);
    if (source != nullptr)
        SharedReceiver::instance().removeSource(source);
}

obs_properties_t* sourceGetProperties(void*)
{
    obs_properties_t* props = obs_properties_create();
    obs_properties_add_text(props, "sonoroom_info", obs_module_text(kSourceDescriptionKey), OBS_TEXT_INFO);
    return props;
}
} // namespace

MODULE_EXPORT bool obs_module_load(void)
{
    static obs_source_info info = {};
    info.id = kSourceId;
    info.type = OBS_SOURCE_TYPE_INPUT;
    info.output_flags = OBS_SOURCE_AUDIO | OBS_SOURCE_DO_NOT_DUPLICATE | OBS_SOURCE_CAP_DONT_SHOW_PROPERTIES;
    info.get_name = sourceGetName;
    info.create = sourceCreate;
    info.destroy = sourceDestroy;
    info.get_properties = sourceGetProperties;
    info.icon_type = OBS_ICON_TYPE_AUDIO_INPUT;
    info.version = 1u;

    obs_register_source(&info);
    return true;
}
