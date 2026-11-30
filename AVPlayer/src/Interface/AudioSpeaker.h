#pragma once

#include <memory>
#include <optional>

#include "Define/AudioSampleData.h"

namespace AV {

struct AudioSpeaker {
  virtual void Start() = 0;
  virtual void Pause() = 0;
  virtual void Resume() = 0;
  virtual void Flush() = 0;
  virtual void PlayAudioSamples(std::shared_ptr<AudioSampleData> samples) = 0;
  virtual void Stop() = 0;
  /// 线程安全获取以 QAudioSink::processedUSecs() 为基准的实际音频播放时间（秒）；未锚定时返回 nullopt
  virtual std::optional<double> GetClockSec() const = 0;
  virtual ~AudioSpeaker() = default;

  static AudioSpeaker *Create(unsigned int channels, unsigned int sampleRate);
};

}; // namespace AV
