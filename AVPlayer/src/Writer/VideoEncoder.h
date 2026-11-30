#pragma once 
#include <memory>

namespace AV {

class GLContext;
struct FileWriterParameter;
struct AVPacketData;
struct VideoFrameData;

class VideoEncoder {
public:
    struct Listener {
        virtual void OnVideoEncoderNotifyPacket(std::shared_ptr<AVPacketData>) = 0;
        virtual void OnVideoEncoderNotifyFinished() = 0;
        virtual ~Listener() = default;
    };

    explicit VideoEncoder(std::shared_ptr<GLContext> glContext);
    ~VideoEncoder();
    void SetListener(Listener* listener);
    bool Configure(FileWriterParameter& parameters, int flags);
    void NotifyVideoFrame(std::shared_ptr<VideoFrameData> videoFrame);
    void SetUseGpu(bool useGpu);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_ptr_;
};

} ;
