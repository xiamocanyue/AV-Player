#include "AudioPipelineImpl.h"

namespace AV {

AudioPipeline* AudioPipeline::Create(unsigned int channels, unsigned int sampleRate) {
    return new AudioPipelineImpl(channels, sampleRate);
}

AudioPipelineImpl::AudioPipelineImpl(unsigned int channels, unsigned int sampleRate)
    : channels_(channels), sample_rate_(sampleRate) {}

void AudioPipelineImpl::SetListener(Listener* listener) {
    std::lock_guard<std::mutex> lock(listener_mutex_);
    listener_ptr_ = listener;
}

void AudioPipelineImpl::NotifyAudioSamples(std::shared_ptr<AudioSampleData> audioSamples) {
    // 此处可以添加音频处理逻辑，比如音频增益、混音等
    std::lock_guard<std::mutex> lock(listener_mutex_);
    if (listener_ptr_) listener_ptr_->OnAudioPipelineNotifyAudioSamples(audioSamples);
}

void AudioPipelineImpl::NotifyAudioFinished() {
    std::lock_guard<std::mutex> lock(listener_mutex_);
    if (listener_ptr_) listener_ptr_->OnAudioPipelineNotifyFinished();
}

};