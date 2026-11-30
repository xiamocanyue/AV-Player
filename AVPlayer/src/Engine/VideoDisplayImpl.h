#pragma once 
#include <mutex>

#include "Interface/VideoDisplay.h"

namespace AV {

class VideoDisplayImpl : public VideoDisplay {
public:
    VideoDisplayImpl() = default;
    ~VideoDisplayImpl();

    void SetTaskPool(std::shared_ptr<TaskPool> taskPool) override;
    void InitializeGL() override;
    void SetDisplaySize(int width, int height) override;
    void Render(std::shared_ptr<VideoFrameData> videoFrame, EContentMode mode) override;
    void Render(int width, int height, float red, float green, float blue) override;
    void Clear() override;

private:
    std::shared_ptr<TaskPool> task_pool_;

    std::shared_ptr<VideoFrameData> video_frame_;
    std::mutex video_frame_mutex_;
    EContentMode mode_;

    unsigned int shader_program_{0};
    unsigned int vao_{0};
    unsigned int vbo_{0};
    unsigned int ebo_{0};
};

} ;
