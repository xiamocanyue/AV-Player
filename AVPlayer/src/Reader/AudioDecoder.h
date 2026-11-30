#pragma once 

#include <memory>

struct AVStream;

namespace AV {

struct AudioSampleData;
struct AVPacketData;

class AudioDecoder {
public:
    struct Listener {
        virtual void OnNotifyAudioSamples(std::shared_ptr<AudioSampleData>) = 0;
        virtual ~Listener() = default;
    };

    AudioDecoder(unsigned int channels, unsigned int sampleRate);
    ~AudioDecoder();

    void SetListener(Listener* listener);
    void SetStream(AVStream* stream);
    void Decode(std::shared_ptr<AVPacketData> packet);
    void Start();
    void Pause();
    void Stop();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_ptr_;
};

} ;