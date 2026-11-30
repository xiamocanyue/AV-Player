#pragma once 
#include <memory>

namespace AV {

struct FileWriterParameter;
struct AudioSampleData;
struct AVPacketData;

class AudioEncoder {
public:
    struct Listener {
        virtual void OnAudioEncoderNotifyPacket(std::shared_ptr<AVPacketData>) = 0;
        virtual void OnAudioEncoderNotifyFinished() = 0;
        virtual ~Listener() = default;
    };

    AudioEncoder();
    ~AudioEncoder();

    void SetListener(Listener* listener);
    bool Configure(FileWriterParameter& parameters, int flags);
    void NotifyAudioSamples(std::shared_ptr<AudioSampleData> audioSamples);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_ptr_;
};

} ;
