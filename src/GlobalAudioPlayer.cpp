// Copyright (c) Robin E.R. Davies
//
// Permission is hereby granted, free of charge, to any person obtaining a copy of
// this software and associated documentation files (the "Software"), to deal in
// the Software without restriction, including without limitation the rights to
// use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of
// the Software, and to permit persons to whom the Software is furnished to do so,
// subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS
// FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
// COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
// IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
// CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

#include "GlobalAudioPlayer.hpp"
#include "Lv2Log.hpp"
#include "ss.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <mutex>
#include <poll.h>
#include <signal.h>
#include <sstream>
#include <sys/types.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace pipedal;
namespace fs = std::filesystem;

JSON_MAP_BEGIN(GlobalPlayerState)
JSON_MAP_REFERENCE(GlobalPlayerState, file)
JSON_MAP_REFERENCE(GlobalPlayerState, loaded)
JSON_MAP_REFERENCE(GlobalPlayerState, playing)
JSON_MAP_REFERENCE(GlobalPlayerState, loading)
JSON_MAP_REFERENCE(GlobalPlayerState, position)
JSON_MAP_REFERENCE(GlobalPlayerState, duration)
JSON_MAP_REFERENCE(GlobalPlayerState, volume_db)
JSON_MAP_REFERENCE(GlobalPlayerState, error)
JSON_MAP_END()

JSON_MAP_BEGIN(GlobalOutputVolumeState)
JSON_MAP_REFERENCE(GlobalOutputVolumeState, main_volume_db)
JSON_MAP_REFERENCE(GlobalOutputVolumeState, aux_volume_db)
JSON_MAP_END()

namespace {

constexpr int64_t MAX_DECODE_FRAMES_SECONDS = 20 * 60;

struct PcmBuffer {
    std::vector<int16_t> samples;
    int64_t frames = 0;
};

std::string TrimText(const std::string &text)
{
    size_t start = 0;
    while (start < text.size() && std::isspace(static_cast<unsigned char>(text[start]))) ++start;
    size_t end = text.size();
    while (end > start && std::isspace(static_cast<unsigned char>(text[end - 1]))) --end;
    return text.substr(start, end - start);
}

void AppendPcmBytes(std::vector<int16_t> &samples, std::vector<uint8_t> &carry, const uint8_t *data, size_t count)
{
    if (count == 0) return;
    if (carry.size() == 1) {
        uint16_t value = static_cast<uint16_t>(carry[0]) | (static_cast<uint16_t>(data[0]) << 8);
        samples.push_back(static_cast<int16_t>(value));
        carry.clear();
        ++data;
        --count;
        if (count == 0) return;
    }
    size_t sampleCount = count / 2;
    if (sampleCount > 0) {
        size_t oldSize = samples.size();
        samples.resize(oldSize + sampleCount);
        std::memcpy(samples.data() + oldSize, data, sampleCount * 2);
        data += sampleCount * 2;
        count -= sampleCount * 2;
    }
    if (count == 1) carry.push_back(data[0]);
}

std::unique_ptr<PcmBuffer> DecodeFile(const std::string &path, uint32_t sampleRate, const std::atomic<bool> *cancel, std::string &errorMessage)
{
    std::string ffmpeg = fs::exists("/usr/bin/ffmpeg") ? "/usr/bin/ffmpeg" : "ffmpeg";
    int stdoutPipe[2] = {-1, -1};
    int stderrPipe[2] = {-1, -1};
    if (pipe(stdoutPipe) != 0 || pipe(stderrPipe) != 0) {
        if (stdoutPipe[0] != -1) { close(stdoutPipe[0]); close(stdoutPipe[1]); }
        if (stderrPipe[0] != -1) { close(stderrPipe[0]); close(stderrPipe[1]); }
        errorMessage = "Unable to create decoder pipe.";
        return nullptr;
    }
    pid_t pid = fork();
    if (pid < 0) {
        close(stdoutPipe[0]); close(stdoutPipe[1]);
        close(stderrPipe[0]); close(stderrPipe[1]);
        errorMessage = "Unable to start decoder process.";
        return nullptr;
    }
    if (pid == 0) {
        close(stdoutPipe[0]);
        close(stderrPipe[0]);
        dup2(stdoutPipe[1], STDOUT_FILENO);
        dup2(stderrPipe[1], STDERR_FILENO);
        close(stdoutPipe[1]);
        close(stderrPipe[1]);
        std::vector<std::string> arguments = {
            ffmpeg, "-v", "error", "-nostdin", "-i", path,
            "-f", "s16le", "-ac", "2", "-ar", std::to_string(sampleRate), "-"
        };
        std::vector<char *> argv;
        argv.reserve(arguments.size() + 1);
        for (auto &argument : arguments) argv.push_back(const_cast<char *>(argument.c_str()));
        argv.push_back(nullptr);
        execvp(argv[0], argv.data());
        dprintf(STDERR_FILENO, "Unable to execute %s", ffmpeg.c_str());
        _exit(127);
    }

    close(stdoutPipe[1]);
    close(stderrPipe[1]);
    fcntl(stdoutPipe[0], F_SETFL, fcntl(stdoutPipe[0], F_GETFL, 0) | O_NONBLOCK);
    fcntl(stderrPipe[0], F_SETFL, fcntl(stderrPipe[0], F_GETFL, 0) | O_NONBLOCK);

    std::vector<int16_t> samples;
    std::vector<uint8_t> carry;
    std::string stderrText;
    bool outOpen = true;
    bool errOpen = true;
    bool exited = false;
    bool aborted = false;
    int status = 0;
    const int64_t maxFrames = static_cast<int64_t>(sampleRate) * MAX_DECODE_FRAMES_SECONDS;
    const size_t maxBytes = static_cast<size_t>(maxFrames) * 4;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(240);
    uint8_t buffer[16384];

    while (outOpen || errOpen || !exited) {
        if (cancel != nullptr && cancel->load(std::memory_order_acquire)) {
            kill(pid, SIGKILL);
            aborted = true;
            errorMessage = "Decoding cancelled.";
            break;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            kill(pid, SIGKILL);
            aborted = true;
            errorMessage = "Decoding timed out.";
            break;
        }
        struct pollfd fds[2];
        fds[0].fd = outOpen ? stdoutPipe[0] : -1;
        fds[0].events = POLLIN;
        fds[0].revents = 0;
        fds[1].fd = errOpen ? stderrPipe[0] : -1;
        fds[1].events = POLLIN;
        fds[1].revents = 0;
        int pollResult = poll(fds, 2, 200);
        if (pollResult < 0 && errno != EINTR) {
            kill(pid, SIGKILL);
            aborted = true;
            errorMessage = SS("Decoder polling failed: " << strerror(errno));
            break;
        }
        if (fds[0].revents & (POLLIN | POLLHUP | POLLERR)) {
            while (outOpen) {
                ssize_t count = read(stdoutPipe[0], buffer, sizeof(buffer));
                if (count > 0) {
                    if (samples.size() * 2 + carry.size() + static_cast<size_t>(count) > maxBytes) {
                        kill(pid, SIGKILL);
                        aborted = true;
                        errorMessage = "Audio file is longer than 20 minutes.";
                        break;
                    }
                    AppendPcmBytes(samples, carry, buffer, static_cast<size_t>(count));
                } else if (count == 0) {
                    outOpen = false;
                } else if (errno == EINTR) {
                    continue;
                } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    break;
                } else {
                    outOpen = false;
                }
            }
        }
        if (aborted) break;
        if (fds[1].revents & (POLLIN | POLLHUP | POLLERR)) {
            while (errOpen) {
                ssize_t count = read(stderrPipe[0], buffer, sizeof(buffer));
                if (count > 0) {
                    if (stderrText.size() < 8192) stderrText.append(reinterpret_cast<char *>(buffer), static_cast<size_t>(count));
                } else if (count == 0) {
                    errOpen = false;
                } else if (errno == EINTR) {
                    continue;
                } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    break;
                } else {
                    errOpen = false;
                }
            }
        }
        if (!exited) {
            pid_t waited = waitpid(pid, &status, WNOHANG);
            if (waited == pid) {
                exited = true;
            } else if (waited < 0 && errno != EINTR) {
                exited = true;
            }
        }
    }
    close(stdoutPipe[0]);
    close(stderrPipe[0]);
    if (!exited) {
        if (!aborted) kill(pid, SIGKILL);
        waitpid(pid, &status, 0);
    }
    if (aborted) return nullptr;
    int exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : (WIFSIGNALED(status) ? 128 + WTERMSIG(status) : -1);
    if (exitCode != 0 || samples.empty()) {
        std::string detail = TrimText(stderrText);
        if (detail.empty()) detail = SS("decoder exit code " << exitCode);
        if (detail.size() > 800) detail.resize(800);
        errorMessage = detail;
        return nullptr;
    }
    auto result = std::make_unique<PcmBuffer>();
    result->samples = std::move(samples);
    result->frames = static_cast<int64_t>(result->samples.size() / 2);
    return result;
}

inline float ClampSample(float value)
{
    if (value > 1.0f) return 1.0f;
    if (value < -1.0f) return -1.0f;
    return value;
}

} // namespace

struct GlobalAudioPlayer::Impl {
    std::mutex loadApiMutex;
    std::mutex mutex;
    std::thread loadThread;
    std::atomic<uint32_t> sampleRate{48000};
    std::atomic<const PcmBuffer *> activeBuffer{nullptr};
    std::unique_ptr<PcmBuffer> activeBufferOwner;
    std::vector<std::pair<std::unique_ptr<PcmBuffer>, std::chrono::steady_clock::time_point>> retiredBuffers;
    std::atomic<bool> playing{false};
    std::atomic<int64_t> positionFrames{0};
    std::atomic<int64_t> durationFrames{0};
    std::atomic<int64_t> seekRequest{-1};
    std::atomic<float> gainLinear{1.0f};
    std::atomic<bool> loading{false};
    bool loaded = false;
    std::string filePath;
    std::string error;
    double volumeDb = 0.0;
    int64_t audioFrame = 0;
    std::atomic<bool> shuttingDown{false};

    void CleanupRetiredLocked()
    {
        auto now = std::chrono::steady_clock::now();
        auto it = retiredBuffers.begin();
        while (it != retiredBuffers.end()) {
            if (now - it->second > std::chrono::seconds(2)) {
                it = retiredBuffers.erase(it);
            } else {
                ++it;
            }
        }
    }

    void RetireActiveLocked()
    {
        const PcmBuffer *old = activeBuffer.exchange(nullptr);
        if (old == nullptr) return;
        if (activeBufferOwner && activeBufferOwner.get() == old) {
            retiredBuffers.emplace_back(std::move(activeBufferOwner), std::chrono::steady_clock::now());
        }
        activeBufferOwner.reset();
    }
};

GlobalAudioPlayer::GlobalAudioPlayer()
    : impl_(std::make_unique<Impl>())
{
}

GlobalAudioPlayer::~GlobalAudioPlayer()
{
    {
        std::lock_guard lock(impl_->mutex);
        impl_->shuttingDown.store(true, std::memory_order_release);
        impl_->playing.store(false);
    }
    if (impl_->loadThread.joinable()) {
        impl_->loadThread.join();
    }
    std::lock_guard lock(impl_->mutex);
    impl_->RetireActiveLocked();
    impl_->retiredBuffers.clear();
}

void GlobalAudioPlayer::SetSampleRate(uint32_t sampleRate)
{
    if (sampleRate == 0) sampleRate = 48000;
    impl_->sampleRate.store(sampleRate, std::memory_order_release);
}

void GlobalAudioPlayer::LoadFile(const std::string &path)
{
    std::lock_guard loadLock(impl_->loadApiMutex);
    {
        std::lock_guard lock(impl_->mutex);
        if (impl_->loading.load()) {
            Lv2Log::warning("GlobalAudioPlayer: load ignored (%s) while already loading.", path.c_str());
            return;
        }
    }
    if (impl_->loadThread.joinable()) {
        impl_->loadThread.join();
    }
    {
        std::lock_guard lock(impl_->mutex);
        if (impl_->loading.load()) return;
        impl_->CleanupRetiredLocked();
        impl_->RetireActiveLocked();
        impl_->playing.store(false, std::memory_order_release);
        impl_->seekRequest.store(-1, std::memory_order_release);
        impl_->positionFrames.store(0, std::memory_order_release);
        impl_->durationFrames.store(0, std::memory_order_release);
        impl_->loaded = false;
        impl_->error.clear();
        impl_->filePath = path;
        impl_->loading.store(true, std::memory_order_release);
    }
    uint32_t rate = impl_->sampleRate.load(std::memory_order_acquire);
    Lv2Log::info("GlobalAudioPlayer: loading '%s' (%u Hz).", path.c_str(), rate);
    impl_->loadThread = std::thread([this, path, rate]() {
        std::string errorMessage;
        std::unique_ptr<PcmBuffer> buffer = DecodeFile(path, rate, &impl_->shuttingDown, errorMessage);
        std::lock_guard lock(impl_->mutex);
        if (impl_->shuttingDown.load(std::memory_order_acquire)) {
            impl_->loading.store(false, std::memory_order_release);
            return;
        }
        if (!buffer) {
            impl_->loading.store(false, std::memory_order_release);
            impl_->loaded = false;
            impl_->error = errorMessage;
            impl_->filePath = path;
            impl_->playing.store(false, std::memory_order_release);
            Lv2Log::error("GlobalAudioPlayer: failed to load '%s': %s", path.c_str(), errorMessage.c_str());
            return;
        }
        impl_->activeBufferOwner = std::move(buffer);
        impl_->durationFrames.store(impl_->activeBufferOwner->frames, std::memory_order_release);
        impl_->positionFrames.store(0, std::memory_order_release);
        impl_->seekRequest.store(0, std::memory_order_release);
        impl_->activeBuffer.store(impl_->activeBufferOwner.get(), std::memory_order_release);
        impl_->loaded = true;
        impl_->error.clear();
        impl_->playing.store(true, std::memory_order_release);
        impl_->loading.store(false, std::memory_order_release);
        double duration = static_cast<double>(impl_->activeBufferOwner->frames) / static_cast<double>(rate);
        Lv2Log::info("GlobalAudioPlayer: ready '%s' (%.1fs).", path.c_str(), duration);
    });
}

void GlobalAudioPlayer::Play()
{
    std::lock_guard lock(impl_->mutex);
    if (!impl_->loaded || impl_->activeBuffer.load(std::memory_order_acquire) == nullptr) {
        if (impl_->loading.load()) return;
        Lv2Log::warning("GlobalAudioPlayer: play ignored; no audio loaded.");
        return;
    }
    int64_t duration = impl_->durationFrames.load(std::memory_order_acquire);
    if (duration > 0 && impl_->positionFrames.load(std::memory_order_acquire) >= duration) {
        impl_->positionFrames.store(0, std::memory_order_release);
        impl_->seekRequest.store(0, std::memory_order_release);
    }
    impl_->playing.store(true, std::memory_order_release);
}

void GlobalAudioPlayer::Pause()
{
    impl_->playing.store(false, std::memory_order_release);
}

void GlobalAudioPlayer::Stop()
{
    impl_->playing.store(false, std::memory_order_release);
    impl_->positionFrames.store(0, std::memory_order_release);
    impl_->seekRequest.store(0, std::memory_order_release);
}

void GlobalAudioPlayer::Seek(double seconds)
{
    std::lock_guard lock(impl_->mutex);
    if (!impl_->loaded || impl_->activeBuffer.load(std::memory_order_acquire) == nullptr) return;
    uint32_t rate = impl_->sampleRate.load(std::memory_order_acquire);
    if (rate == 0) rate = 48000;
    int64_t duration = impl_->durationFrames.load(std::memory_order_acquire);
    int64_t frame = static_cast<int64_t>(std::llround(std::max(0.0, seconds) * rate));
    frame = std::clamp<int64_t>(frame, 0, duration);
    impl_->positionFrames.store(frame, std::memory_order_release);
    impl_->seekRequest.store(frame, std::memory_order_release);
}

void GlobalAudioPlayer::SetVolumeDb(double db)
{
    db = std::clamp(db, -60.0, 12.0);
    std::lock_guard lock(impl_->mutex);
    impl_->volumeDb = db;
    impl_->gainLinear.store(static_cast<float>(std::pow(10.0, db / 20.0)), std::memory_order_release);
}

GlobalPlayerState GlobalAudioPlayer::GetState()
{
    std::lock_guard lock(impl_->mutex);
    impl_->CleanupRetiredLocked();
    GlobalPlayerState state;
    state.file_ = impl_->filePath;
    state.loaded_ = impl_->loaded;
    state.playing_ = impl_->playing.load(std::memory_order_acquire);
    state.loading_ = impl_->loading.load(std::memory_order_acquire);
    state.volume_db_ = impl_->volumeDb;
    state.error_ = impl_->error;
    uint32_t rate = impl_->sampleRate.load(std::memory_order_acquire);
    if (rate == 0) rate = 48000;
    state.position_ = static_cast<double>(impl_->positionFrames.load(std::memory_order_acquire)) / static_cast<double>(rate);
    state.duration_ = static_cast<double>(impl_->durationFrames.load(std::memory_order_acquire)) / static_cast<double>(rate);
    return state;
}

void GlobalAudioPlayer::Process(float **outputs, size_t outputCount, size_t nframes)
{
    if (outputCount == 0 || outputs == nullptr || outputs[0] == nullptr) return;
    const PcmBuffer *buffer = impl_->activeBuffer.load(std::memory_order_acquire);
    if (buffer == nullptr) {
        impl_->seekRequest.store(-1, std::memory_order_relaxed);
        return;
    }
    int64_t seek = impl_->seekRequest.exchange(-1, std::memory_order_acq_rel);
    if (seek >= 0) {
        impl_->audioFrame = std::clamp<int64_t>(seek, 0, buffer->frames);
        impl_->positionFrames.store(impl_->audioFrame, std::memory_order_release);
    }
    if (!impl_->playing.load(std::memory_order_acquire)) {
        impl_->positionFrames.store(impl_->audioFrame, std::memory_order_release);
        return;
    }
    if (impl_->audioFrame >= buffer->frames) {
        impl_->playing.store(false, std::memory_order_release);
        impl_->positionFrames.store(buffer->frames, std::memory_order_release);
        return;
    }
    size_t count = static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(nframes), buffer->frames - impl_->audioFrame));
    float gain = impl_->gainLinear.load(std::memory_order_acquire);
    const int16_t *samples = buffer->samples.data() + impl_->audioFrame * 2;
    float *out0 = outputs[0];
    float *out1 = outputCount > 1 ? outputs[1] : nullptr;
    const float scale = 1.0f / 32768.0f;
    if (out1 != nullptr) {
        for (size_t i = 0; i < count; ++i) {
            float left = static_cast<float>(samples[2 * i]) * scale * gain;
            float right = static_cast<float>(samples[2 * i + 1]) * scale * gain;
            out0[i] = ClampSample(out0[i] + left);
            out1[i] = ClampSample(out1[i] + right);
        }
    } else {
        for (size_t i = 0; i < count; ++i) {
            float left = static_cast<float>(samples[2 * i]) * scale * gain;
            float right = static_cast<float>(samples[2 * i + 1]) * scale * gain;
            out0[i] = ClampSample(out0[i] + (left + right) * 0.5f);
        }
    }
    impl_->audioFrame += static_cast<int64_t>(count);
    impl_->positionFrames.store(impl_->audioFrame, std::memory_order_release);
    if (impl_->audioFrame >= buffer->frames) {
        impl_->playing.store(false, std::memory_order_release);
    }
}
