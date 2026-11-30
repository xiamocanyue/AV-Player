#pragma once 

#include "Define/AudioSampleData.h"
#include "GLContext.h"

namespace AV {

struct AudioPipeline {
    struct Listener {
        virtual void OnAudioPipelineNotifyAudioSamples(std::shared_ptr<AudioSampleData>) = 0;
        virtual void OnAudioPipelineNotifyFinished() = 0;
        virtual ~Listener() = default;
    };

    virtual void SetListener(Listener* listener) = 0;
    virtual void NotifyAudioSamples(std::shared_ptr<AudioSampleData> audioSamples) = 0;
    virtual void NotifyAudioFinished() = 0;

    virtual ~AudioPipeline() = default;

    static AudioPipeline* Create(unsigned int channels, unsigned int sampleRate);
};

};