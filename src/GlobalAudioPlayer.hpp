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

#pragma once
#include "json.hpp"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace pipedal {

class GlobalPlayerState {
public:
    std::string file_;
    bool loaded_ = false;
    bool playing_ = false;
    bool loading_ = false;
    bool streaming_ = false;
    double position_ = 0;
    double duration_ = 0;
    double volume_db_ = 0;
    std::string error_;
    DECLARE_JSON_MAP(GlobalPlayerState);
};

class GlobalOutputVolumeState {
public:
    double main_volume_db_ = 0;
    double aux_volume_db_ = 0;
    DECLARE_JSON_MAP(GlobalOutputVolumeState);
};

class GlobalAudioPlayer {
public:
    GlobalAudioPlayer();
    ~GlobalAudioPlayer();
    GlobalAudioPlayer(const GlobalAudioPlayer &) = delete;
    GlobalAudioPlayer &operator=(const GlobalAudioPlayer &) = delete;

    void SetSampleRate(uint32_t sampleRate);
    void LoadFile(const std::string &path);
    void LoadYouTubeMusic(const std::string &videoId, const std::string &title, double durationSeconds);
    void Play();
    void Pause();
    void Stop();
    void Seek(double seconds);
    void SetVolumeDb(double db);
    GlobalPlayerState GetState();

    // Called from the realtime audio thread. Mixes into main output buffers.
    void Process(float **outputs, size_t outputCount, size_t nframes);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    void CancelDecodeThread();
};

} // namespace pipedal
