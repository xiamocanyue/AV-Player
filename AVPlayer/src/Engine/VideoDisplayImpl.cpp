#ifdef _WIN32
#include <glad/glad.h>
#endif

#include "VideoDisplayImpl.h"

#include <utility>

#include "Core/TaskPool.h"
#include "Log.h"
#include "Utils/GLTexturePool.h"
#include "Utils/GLUtils.h"

namespace AV {

static const char* kVideoDisplayTag = "VideoDisplayImpl";

static const char* kVertexShaderSource = R"(
    #version 330 core
    layout(location = 0) in vec2 a_position;
    layout(location = 1) in vec2 a_texCoord;
    out vec2 v_texCoord;
    uniform vec2 u_scale;
    void main() {
        gl_Position = vec4(a_position * u_scale, 0.0, 1.0);
        v_texCoord = a_texCoord;
    }
)";

static const char* kFragmentShaderSource = R"(
    #version 330 core
    in vec2 v_texCoord;
    out vec4 FragColor;
    uniform sampler2D u_texture;
    void main() {
        FragColor = texture(u_texture, v_texCoord);
    }
)";

VideoDisplay* VideoDisplay::Create() { return new VideoDisplayImpl(); }

VideoDisplayImpl::~VideoDisplayImpl() {
    if (shader_program_) glDeleteProgram(shader_program_);
    if (vao_) glDeleteVertexArrays(1, &vao_);
    if (vbo_) glDeleteBuffers(1, &vbo_);
    if (ebo_) glDeleteBuffers(1, &ebo_);
}

void VideoDisplayImpl::SetTaskPool(std::shared_ptr<TaskPool> taskPool) { task_pool_ = std::move(taskPool); }

void VideoDisplayImpl::InitializeGL() {
#ifdef _WIN32
    if (!gladLoadGL()) {
        LOGE(kVideoDisplayTag, "Failed to initialize GLAD");
        return;
    }
#endif

    shader_program_ = GLUtils::CompileAndLinkProgram(kVertexShaderSource, kFragmentShaderSource);
    if (!shader_program_) {
        LOGE(kVideoDisplayTag, "Failed to compile/link VideoDisplay shader");
        return;
    }

    float vertices[] = {
        // positions    // texCoords
        1.0f,  1.0f,  1.0f, 1.0f,  // top right
        1.0f,  -1.0f, 1.0f, 0.0f,  // bottom right
        -1.0f, -1.0f, 0.0f, 0.0f,  // bottom left
        -1.0f, 1.0f,  0.0f, 1.0f   // top left
    };
    unsigned int indices[] = {
        0, 1, 3,
        1, 2, 3
    };

    glGenVertexArrays(1, &vao_);
    glGenBuffers(1, &vbo_);
    glGenBuffers(1, &ebo_);

    glBindVertexArray(vao_);

    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);

    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo_);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices, GL_STATIC_DRAW);

    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void*)0);
    glEnableVertexAttribArray(0);

    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void*)(2 * sizeof(float)));
    glEnableVertexAttribArray(1);

    glBindVertexArray(0);
}

void VideoDisplayImpl::SetDisplaySize(int width, int height) { glViewport(0, 0, width, height); }

void VideoDisplayImpl::Render(std::shared_ptr<VideoFrameData> videoFrame, EContentMode mode) {
    std::lock_guard<std::mutex> lock(video_frame_mutex_);
    video_frame_ = std::move(videoFrame);
    mode_ = mode;
}

void VideoDisplayImpl::Render(int width, int height, float red, float green, float blue) {
    glViewport(0, 0, width, height);
    glClearColor(red, green, blue, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    if (!shader_program_ || !vao_ || width <= 0 || height <= 0) return;

    std::shared_ptr<VideoFrameData> frame;
    EContentMode mode = EContentMode::kScaleAspectFit;
    {
        std::lock_guard<std::mutex> lock(video_frame_mutex_);
        frame = video_frame_;
        mode = mode_;
    }

    if (!frame || frame->width == 0 || frame->height == 0) return;

    if (frame->texture_id == 0) {
        if (!frame->data_ptr) return;
        glGenTextures(1, &frame->texture_id);
        glBindTexture(GL_TEXTURE_2D, frame->texture_id);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, static_cast<int>(frame->width), static_cast<int>(frame->height), 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, frame->data_ptr.get());
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    }

    float scaleX = 1.0f;
    float scaleY = 1.0f;
    if (mode != EContentMode::kScaleToFill) {
        float viewAspect = static_cast<float>(width) / static_cast<float>(height);
        float videoAspect = static_cast<float>(frame->width) / static_cast<float>(frame->height);
        if (mode == EContentMode::kScaleAspectFit) {
            if (videoAspect > viewAspect) {
                scaleY = viewAspect / videoAspect;
            } else {
                scaleX = videoAspect / viewAspect;
            }
        } else if (mode == EContentMode::kScaleAspectFill) {
            if (videoAspect > viewAspect) {
                scaleX = videoAspect / viewAspect;
            } else {
                scaleY = viewAspect / videoAspect;
            }
        }
    }

    // GPU 侧等待 VideoPipeline 完成对该共享纹理的写入，避免采样未完成内容且不阻塞 GUI 线程
    if (frame->texture_slot) {
        frame->texture_slot->WaitWriteFence();
    }

    glUseProgram(shader_program_);
    glUniform2f(glGetUniformLocation(shader_program_, "u_scale"), scaleX, scaleY);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, frame->texture_id);
    glUniform1i(glGetUniformLocation(shader_program_, "u_texture"), 0);

    glBindVertexArray(vao_);
    glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_INT, 0);
    glBindVertexArray(0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glUseProgram(0);

    // 标记 Display 侧读取完成 Fence，供纹理池复用前在 GPU 侧等待，防止 Write-After-Read 撕裂
    if (frame->texture_slot) {
        frame->texture_slot->MarkReadComplete(GLTextureConsumer::kDisplay);
    }
}

void VideoDisplayImpl::Clear() {
    std::lock_guard<std::mutex> lock(video_frame_mutex_);
    video_frame_.reset();
}

}  // namespace AV
