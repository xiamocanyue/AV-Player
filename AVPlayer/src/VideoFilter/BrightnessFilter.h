#pragma once

#include <atomic>

#include "VideoFilterImpl.h"

namespace AV {

class BrightnessFilter : public VideoFilterImpl {

public:
    BrightnessFilter();

    void SetFloat(const std::string &name, float value) override;

    float GetFloat(const std::string &name) override;

protected:
    bool MainRender(std::shared_ptr<VideoFrameData> frame, unsigned int outputTexture) override;

private:
    std::atomic<float> brightness_{0.0f};
};

} // namespace AV