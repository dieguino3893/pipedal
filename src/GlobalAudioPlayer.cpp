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
JSON_MAP_REFERENCE(GlobalPlayerState, streaming)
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
    int64_t frames = 0; // total frames for a fully decoded file, or capacity for a stream
    std::atomic<int64_t> decodedFrames{0};
    std::atomic<bool> ended{false};
    bool streaming = false;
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
    result->decodedFrames.store(result->frames, std::memory_order_release);
    result->ended.store(true, std::memory_order_release);
    return result;
}

inline float ClampSample(float value)
{
    if (value > 1.0f) return 1.0f;
    if (value < -1.0f) return -1.0f;
    return value;
}

void MixPcmFrames(const int16_t *samples, size_t count, float gain, float **outputs, size_t outputCount)
{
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
}

std::string FirstLine(const std::string &text)
{
    std::string trimmed = TrimText(text);
    size_t pos = trimmed.find_first_of("\r\n");
    return pos == std::string::npos ? trimmed : trimmed.substr(0, pos);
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
    std::atomic<bool> streaming{false};
    std::atomic<bool> decodeCancel{false};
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

void GlobalAudioPlayer::CancelDecodeThread()
{
    {
        std::lock_guard lock(impl_->mutex);
        impl_->decodeCancel.store(true, std::memory_order_release);
        impl_->playing.store(false, std::memory_order_release);
    }
    if (impl_->loadThread.joinable()) {
        impl_->loadThread.join();
    }
    impl_->decodeCancel.store(false, std::memory_order_release);
}

GlobalAudioPlayer::GlobalAudioPlayer()
    : impl_(std::make_unique<Impl>())
{
}

GlobalAudioPlayer::~GlobalAudioPlayer()
{
    {
        std::lock_guard lock(impl_->mutex);
        impl_->shuttingDown.store(true, std::memory_order_release);
        impl_->decodeCancel.store(true, std::memory_order_release);
        impl_->playing.store(false, std::memory_order_release);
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
    CancelDecodeThread();
    {
        std::lock_guard lock(impl_->mutex);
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
        impl_->streaming.store(false, std::memory_order_release);
    }
    uint32_t rate = impl_->sampleRate.load(std::memory_order_acquire);
    Lv2Log::info("GlobalAudioPlayer: loading '%s' (%u Hz).", path.c_str(), rate);
    impl_->loadThread = std::thread([this, path, rate]() {
        std::string errorMessage;
        std::unique_ptr<PcmBuffer> buffer = DecodeFile(path, rate, &impl_->decodeCancel, errorMessage);
        if (impl_->decodeCancel.load(std::memory_order_acquire) || impl_->shuttingDown.load(std::memory_order_acquire)) {
            return;
        }
        std::lock_guard lock(impl_->mutex);
        if (impl_->decodeCancel.load(std::memory_order_acquire) || impl_->shuttingDown.load(std::memory_order_acquire)) {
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

void GlobalAudioPlayer::LoadYouTubeMusic(const std::string &videoId, const std::string &title, double durationSeconds)
{
    if (videoId.size() != 11 ||
        !std::all_of(videoId.begin(), videoId.end(), [](unsigned char c) { return std::isalnum(c) || c == '_' || c == '-'; })) {
        std::lock_guard lock(impl_->mutex);
        impl_->error = "Invalid YouTube Music video id.";
        impl_->loading.store(false, std::memory_order_release);
        impl_->loaded = false;
        impl_->playing.store(false, std::memory_order_release);
        Lv2Log::error("GlobalAudioPlayer: invalid YouTube Music video id.");
        return;
    }
    std::lock_guard loadLock(impl_->loadApiMutex);
    CancelDecodeThread();

    uint32_t rate = impl_->sampleRate.load(std::memory_order_acquire);
    if (rate == 0) rate = 48000;
    int64_t expectedFrames = durationSeconds > 0 ? static_cast<int64_t>(std::llround(durationSeconds * rate)) : 0;
    int64_t capacityFrames = expectedFrames + static_cast<int64_t>(rate) * 15;
    capacityFrames = std::max(capacityFrames, static_cast<int64_t>(rate) * 60);
    capacityFrames = std::min(capacityFrames, static_cast<int64_t>(rate) * MAX_DECODE_FRAMES_SECONDS);

    auto buffer = std::make_unique<PcmBuffer>();
    buffer->frames = capacityFrames;
    buffer->samples.resize(static_cast<size_t>(capacityFrames) * 2);
    buffer->streaming = true;
    PcmBuffer *bufferPtr = buffer.get();

    {
        std::lock_guard lock(impl_->mutex);
        impl_->CleanupRetiredLocked();
        impl_->RetireActiveLocked();
        impl_->playing.store(false, std::memory_order_release);
        impl_->seekRequest.store(-1, std::memory_order_release);
        impl_->positionFrames.store(0, std::memory_order_release);
        impl_->durationFrames.store(expectedFrames, std::memory_order_release);
        impl_->loaded = false;
        impl_->error.clear();
        impl_->filePath = title;
        impl_->loading.store(true, std::memory_order_release);
        impl_->streaming.store(true, std::memory_order_release);
        impl_->activeBufferOwner = std::move(buffer);
        impl_->activeBuffer.store(bufferPtr, std::memory_order_release);
    }
    Lv2Log::info("GlobalAudioPlayer: streaming YouTube Music '%s' (%.1fs).", title.c_str(), durationSeconds);

    impl_->loadThread = std::thread([this, videoId, rate, bufferPtr, title]() {
        std::string streamError;
        std::string ffmpeg = fs::exists("/usr/bin/ffmpeg") ? "/usr/bin/ffmpeg" : "ffmpeg";
        std::string ytDlp = fs::exists("/usr/bin/yt-dlp") ? "/usr/bin/yt-dlp" : "yt-dlp";
        std::string pageUrl = "https://music.youtube.com/watch?v=" + videoId;
        int ytOut[2] = {-1, -1};
        int ytErr[2] = {-1, -1};
        int ffOut[2] = {-1, -1};
        int ffErr[2] = {-1, -1};
        pid_t ytPid = -1;
        pid_t ffPid = -1;
        auto fail = [&](const std::string &message) {
            streamError = message;
        };
        if (pipe(ytOut) != 0 || pipe(ytErr) != 0 || pipe(ffOut) != 0 || pipe(ffErr) != 0) {
            for (int *fd : {&ytOut[0], &ytOut[1], &ytErr[0], &ytErr[1], &ffOut[0], &ffOut[1], &ffErr[0], &ffErr[1]}) {
                if (*fd != -1) { close(*fd); *fd = -1; }
            }
            fail("Unable to create decoder pipes.");
        }
        if (streamError.empty()) {
            ytPid = fork();
            if (ytPid < 0) {
                fail("Unable to start yt-dlp process.");
            } else if (ytPid == 0) {
                close(ytOut[0]);
                close(ytErr[0]);
                close(ffOut[0]); close(ffOut[1]);
                close(ffErr[0]); close(ffErr[1]);
                dup2(ytOut[1], STDOUT_FILENO);
                dup2(ytErr[1], STDERR_FILENO);
                close(ytOut[1]);
                close(ytErr[1]);
                int devNull = open("/dev/null", O_RDONLY);
                if (devNull >= 0) { dup2(devNull, STDIN_FILENO); if (devNull > 2) close(devNull); }
                std::vector<std::string> arguments = {
                    ytDlp, "--quiet", "--no-warnings", "--no-playlist",
                    "-f", "bestaudio[ext=webm]/bestaudio", "-o", "-", pageUrl
                };
                std::vector<char *> argv;
                argv.reserve(arguments.size() + 1);
                for (auto &argument : arguments) argv.push_back(const_cast<char *>(argument.c_str()));
                argv.push_back(nullptr);
                execvp(argv[0], argv.data());
                dprintf(STDERR_FILENO, "Unable to execute %s", ytDlp.c_str());
                _exit(127);
            }
        }
        if (streamError.empty()) {
            ffPid = fork();
            if (ffPid < 0) {
                kill(ytPid, SIGKILL);
                waitpid(ytPid, nullptr, 0);
                fail("Unable to start decoder process.");
            } else if (ffPid == 0) {
                close(ytOut[1]);
                close(ytErr[0]); close(ytErr[1]);
                close(ffOut[0]);
                close(ffErr[0]);
                dup2(ytOut[0], STDIN_FILENO);
                dup2(ffOut[1], STDOUT_FILENO);
                dup2(ffErr[1], STDERR_FILENO);
                close(ytOut[0]);
                close(ffOut[1]);
                close(ffErr[1]);
                std::vector<std::string> arguments = {
                    ffmpeg, "-v", "error", "-nostdin", "-i", "pipe:0",
                    "-f", "s16le", "-ac", "2", "-ar", std::to_string(rate), "-"
                };
                std::vector<char *> argv;
                argv.reserve(arguments.size() + 1);
                for (auto &argument : arguments) argv.push_back(const_cast<char *>(argument.c_str()));
                argv.push_back(nullptr);
                execvp(argv[0], argv.data());
                dprintf(STDERR_FILENO, "Unable to execute %s", ffmpeg.c_str());
                _exit(127);
            }
        }
        if (!streamError.empty()) {
            for (int *fd : {&ytOut[0], &ytOut[1], &ytErr[0], &ytErr[1], &ffOut[0], &ffOut[1], &ffErr[0], &ffErr[1]}) {
                if (*fd != -1) { close(*fd); *fd = -1; }
            }
            std::lock_guard lock(impl_->mutex);
            if (!impl_->decodeCancel.load(std::memory_order_acquire) && !impl_->shuttingDown.load(std::memory_order_acquire)) {
                bufferPtr->ended.store(true, std::memory_order_release);
                impl_->loading.store(false, std::memory_order_release);
                impl_->loaded = false;
                impl_->playing.store(false, std::memory_order_release);
                impl_->error = streamError;
                Lv2Log::error("GlobalAudioPlayer: stream '%s' failed: %s", title.c_str(), streamError.c_str());
            }
            return;
        }

        close(ytOut[0]); close(ytOut[1]);
        close(ytErr[1]);
        close(ffOut[1]);
        close(ffErr[1]);
        fcntl(ytErr[0], F_SETFL, fcntl(ytErr[0], F_GETFL, 0) | O_NONBLOCK);
        fcntl(ffOut[0], F_SETFL, fcntl(ffOut[0], F_GETFL, 0) | O_NONBLOCK);
        fcntl(ffErr[0], F_SETFL, fcntl(ffErr[0], F_GETFL, 0) | O_NONBLOCK);

        std::vector<uint8_t> byteCarry;
        std::vector<int16_t> pendingSamples;
        size_t pendingOffset = 0;
        std::string ffErrorText;
        std::string ytErrorText;
        bool outOpen = true;
        bool ffErrOpen = true;
        bool ytErrOpen = true;
        bool ffExited = false;
        bool ytExited = false;
        bool aborted = false;
        bool started = false;
        int ffStatus = 0;
        int ytStatus = 0;
        int64_t writeFrames = 0;
        const int64_t maxFrames = bufferPtr->frames;
        const int64_t startThreshold = std::max<int64_t>(2048, rate / 5);
        auto lastData = std::chrono::steady_clock::now();
        uint8_t readBuf[16384];

        auto drainFd = [&](int fd, bool &open, std::string &target, bool audio) {
            while (open) {
                ssize_t count = read(fd, readBuf, sizeof(readBuf));
                if (count > 0) {
                    if (audio) {
                        lastData = std::chrono::steady_clock::now();
                        AppendPcmBytes(pendingSamples, byteCarry, readBuf, static_cast<size_t>(count));
                        size_t availableSamples = pendingSamples.size() - pendingOffset;
                        size_t framesAvailable = availableSamples / 2;
                        if (framesAvailable > 0) {
                            int64_t room = maxFrames - writeFrames;
                            if (room <= 0) {
                                aborted = true;
                                fail("Stream is longer than the supported maximum duration.");
                                break;
                            }
                            size_t take = static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(framesAvailable), room));
                            std::memcpy(bufferPtr->samples.data() + writeFrames * 2, pendingSamples.data() + pendingOffset, take * 2 * sizeof(int16_t));
                            writeFrames += static_cast<int64_t>(take);
                            pendingOffset += take * 2;
                            bufferPtr->decodedFrames.store(writeFrames, std::memory_order_release);
                            if (pendingOffset >= 8192) {
                                pendingSamples.erase(pendingSamples.begin(), pendingSamples.begin() + static_cast<std::ptrdiff_t>(pendingOffset));
                                pendingOffset = 0;
                            }
                            if (!started && writeFrames >= startThreshold) {
                                started = true;
                                std::lock_guard lock(impl_->mutex);
                                if (!impl_->decodeCancel.load(std::memory_order_acquire) && !impl_->shuttingDown.load(std::memory_order_acquire)) {
                                    impl_->loading.store(false, std::memory_order_release);
                                    impl_->loaded = true;
                                    impl_->error.clear();
                                    impl_->playing.store(true, std::memory_order_release);
                                }
                            }
                            if (static_cast<int64_t>(take) < static_cast<int64_t>(framesAvailable)) {
                                aborted = true;
                                fail("Stream is longer than the supported maximum duration.");
                                break;
                            }
                        }
                    } else if (target.size() < 8192) {
                        target.append(reinterpret_cast<char *>(readBuf), static_cast<size_t>(count));
                    }
                } else if (count == 0) {
                    open = false;
                } else if (errno == EINTR) {
                    continue;
                } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    break;
                } else {
                    open = false;
                }
            }
        };

        while (outOpen || ffErrOpen || ytErrOpen || !ffExited || !ytExited) {
            if (impl_->decodeCancel.load(std::memory_order_acquire) || impl_->shuttingDown.load(std::memory_order_acquire)) {
                aborted = true;
                break;
            }
            if (!ffExited && std::chrono::steady_clock::now() - lastData > std::chrono::seconds(45)) {
                aborted = true;
                fail("Stream timed out.");
                break;
            }
            struct pollfd fds[3];
            fds[0].fd = outOpen ? ffOut[0] : -1;
            fds[0].events = POLLIN; fds[0].revents = 0;
            fds[1].fd = ffErrOpen ? ffErr[0] : -1;
            fds[1].events = POLLIN; fds[1].revents = 0;
            fds[2].fd = ytErrOpen ? ytErr[0] : -1;
            fds[2].events = POLLIN; fds[2].revents = 0;
            int pollResult = poll(fds, 3, 200);
            if (pollResult < 0 && errno != EINTR) {
                aborted = true;
                fail(SS("Stream polling failed: " << strerror(errno)));
                break;
            }
            if (fds[0].revents & (POLLIN | POLLHUP | POLLERR)) {
                drainFd(ffOut[0], outOpen, ffErrorText, true);
            }
            if (aborted) break;
            if (fds[1].revents & (POLLIN | POLLHUP | POLLERR)) {
                drainFd(ffErr[0], ffErrOpen, ffErrorText, false);
            }
            if (fds[2].revents & (POLLIN | POLLHUP | POLLERR)) {
                drainFd(ytErr[0], ytErrOpen, ytErrorText, false);
            }
            if (!ffExited) {
                pid_t waited = waitpid(ffPid, &ffStatus, WNOHANG);
                if (waited == ffPid || (waited < 0 && errno != EINTR)) ffExited = true;
            }
            if (!ytExited) {
                pid_t waited = waitpid(ytPid, &ytStatus, WNOHANG);
                if (waited == ytPid || (waited < 0 && errno != EINTR)) ytExited = true;
            }
        }
        close(ffOut[0]);
        close(ffErr[0]);
        close(ytErr[0]);
        if (aborted) {
            kill(ytPid, SIGKILL);
            kill(ffPid, SIGKILL);
        }
        if (!ffExited) { waitpid(ffPid, &ffStatus, 0); ffExited = true; }
        if (!ytExited) { waitpid(ytPid, &ytStatus, 0); ytExited = true; }
        if (impl_->decodeCancel.load(std::memory_order_acquire) || impl_->shuttingDown.load(std::memory_order_acquire)) {
            return;
        }
        int ffExitCode = WIFEXITED(ffStatus) ? WEXITSTATUS(ffStatus) : (WIFSIGNALED(ffStatus) ? 128 + WTERMSIG(ffStatus) : -1);
        int ytExitCode = WIFEXITED(ytStatus) ? WEXITSTATUS(ytStatus) : (WIFSIGNALED(ytStatus) ? 128 + WTERMSIG(ytStatus) : -1);
        std::string detail = TrimText(ffErrorText);
        if (detail.empty()) detail = TrimText(ytErrorText);
        if (detail.size() > 800) detail.resize(800);
        if (streamError.empty() && (ffExitCode != 0 || ytExitCode != 0)) {
            streamError = detail.empty() ? SS("stream failed (decoder " << ffExitCode << ", yt-dlp " << ytExitCode << ")") : detail;
        }

        std::lock_guard lock(impl_->mutex);
        if (impl_->decodeCancel.load(std::memory_order_acquire) || impl_->shuttingDown.load(std::memory_order_acquire)) {
            return;
        }
        bufferPtr->ended.store(true, std::memory_order_release);
        if (writeFrames > 0) {
            if (!started) {
                impl_->loading.store(false, std::memory_order_release);
                impl_->loaded = true;
                impl_->error.clear();
                impl_->playing.store(true, std::memory_order_release);
            }
            if (impl_->durationFrames.load(std::memory_order_acquire) == 0) {
                impl_->durationFrames.store(writeFrames, std::memory_order_release);
            }
            if (!streamError.empty()) {
                impl_->error = streamError;
                Lv2Log::warning("GlobalAudioPlayer: stream '%s' ended with error: %s", title.c_str(), streamError.c_str());
            } else {
                impl_->error.clear();
                Lv2Log::info("GlobalAudioPlayer: stream complete '%s' (%.1fs).", title.c_str(), static_cast<double>(writeFrames) / rate);
            }
        } else {
            impl_->loading.store(false, std::memory_order_release);
            impl_->loaded = false;
            impl_->playing.store(false, std::memory_order_release);
            impl_->error = streamError.empty() ? "Stream failed." : streamError;
            Lv2Log::error("GlobalAudioPlayer: stream '%s' failed: %s", title.c_str(), impl_->error.c_str());
        }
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
    const PcmBuffer *buffer = impl_->activeBuffer.load(std::memory_order_acquire);
    if (!impl_->loaded || buffer == nullptr) return;
    uint32_t rate = impl_->sampleRate.load(std::memory_order_acquire);
    if (rate == 0) rate = 48000;
    int64_t duration = impl_->durationFrames.load(std::memory_order_acquire);
    if (duration <= 0) duration = buffer->frames;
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
    state.streaming_ = impl_->streaming.load(std::memory_order_acquire);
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
    float gain = impl_->gainLinear.load(std::memory_order_acquire);
    if (buffer->streaming) {
        int64_t available = buffer->decodedFrames.load(std::memory_order_acquire);
        if (available > buffer->frames) available = buffer->frames;
        if (impl_->audioFrame >= available) {
            if (buffer->ended.load(std::memory_order_acquire)) {
                impl_->audioFrame = available;
                impl_->playing.store(false, std::memory_order_release);
                impl_->positionFrames.store(available, std::memory_order_release);
                if (impl_->durationFrames.load(std::memory_order_acquire) == 0) {
                    impl_->durationFrames.store(available, std::memory_order_release);
                }
            } else {
                impl_->positionFrames.store(impl_->audioFrame, std::memory_order_release);
            }
            return;
        }
        size_t count = static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(nframes), available - impl_->audioFrame));
        MixPcmFrames(buffer->samples.data() + impl_->audioFrame * 2, count, gain, outputs, outputCount);
        impl_->audioFrame += static_cast<int64_t>(count);
        impl_->positionFrames.store(impl_->audioFrame, std::memory_order_release);
        if (impl_->audioFrame >= available && buffer->ended.load(std::memory_order_acquire)) {
            impl_->playing.store(false, std::memory_order_release);
        }
        return;
    }
    if (impl_->audioFrame >= buffer->frames) {
        impl_->playing.store(false, std::memory_order_release);
        impl_->positionFrames.store(buffer->frames, std::memory_order_release);
        return;
    }
    size_t count = static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(nframes), buffer->frames - impl_->audioFrame));
    MixPcmFrames(buffer->samples.data() + impl_->audioFrame * 2, count, gain, outputs, outputCount);
    impl_->audioFrame += static_cast<int64_t>(count);
    impl_->positionFrames.store(impl_->audioFrame, std::memory_order_release);
    if (impl_->audioFrame >= buffer->frames) {
        impl_->playing.store(false, std::memory_order_release);
    }
}
