#pragma once 

#include "Interface/AudioPipeline.h"
#include <mutex>

namespace AV {

class AudioPipelineImpl : public AudioPipeline {
public:
    AudioPipelineImpl(unsigned int channels, unsigned int sampleRate);
    ~AudioPipelineImpl() override = default;

    void SetListener(Listener* listener) override;
    void NotifyAudioSamples(std::shared_ptr<AudioSampleData> audioSamples) override;
    void NotifyAudioFinished() override;

private:
    unsigned int channels_{2};
    unsigned int sample_rate_{44100};

    AudioPipeline::Listener* listener_ptr_{nullptr};
    std::mutex listener_mutex_;
};

};