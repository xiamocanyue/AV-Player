#pragma once 

#include <memory>

struct AVStream;

namespace AV {

struct AVPacketData;
struct VideoFrameData;

class VideoDecoder {
public:
    struct Listener {
        virtual void OnNotifyVideoFrame(std::shared_ptr<VideoFrameData>) = 0;
        virtual ~Listener() = default;
    };
    VideoDecoder();
    ~VideoDecoder();

    void SetListener(Listener* listener);
    void SetStream(AVStream* stream);
    void Decode(std::shared_ptr<AVPacketData> packet);
    void Start();
    void Pause();
    void Stop();

    int GetVideoWidth();
    int GetVideoHeight();

    void SetUseGpu(bool useGpu);
    bool IsUsingGpu();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_ptr_;
};

}