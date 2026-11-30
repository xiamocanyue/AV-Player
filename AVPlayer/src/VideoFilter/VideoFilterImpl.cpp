#ifdef _WIN32
#include <glad/glad.h>
#endif

#include "VideoFilterImpl.h"

#ifndef _WIN32
#include <QOpenGLFunctions>
#endif

#include "FaceStickerFilter.h"
#include "FlipVerticalFilter.h"
#include "GrayFilter.h"
#include "InvertFilter.h"
#include "Log.h"
#include "Utils/GLUtils.h"

namespace AV {

static const char* kVideoFilterImplTag = "VideoFilterImplImpl";

VideoFilterImpl::~VideoFilterImpl() {
    if (shader_program_) {
        glDeleteProgram(shader_program_);
        shader_program_ = 0;
    }
    if (vao_) {
        glDeleteVertexArrays(1, &vao_);
        vao_ = 0;
    }
    if (vbo_) {
        glDeleteBuffers(1, &vbo_);
        vbo_ = 0;
    }
}

void VideoFilterImpl::SetFloat(const std::string& name, float value) { float_value_[name] = value; }

float VideoFilterImpl::GetFloat(const std::string& name) { return float_value_[name]; }

void VideoFilterImpl::SetInt(const std::string& name, int value) { int_value_[name] = value; }

int VideoFilterImpl::GetInt(const std::string& name) { return int_value_[name]; }

void VideoFilterImpl::SetString(const std::string& name, const std::string& value) { string_value_[name] = value; }

std::string VideoFilterImpl::GetString(const std::string& name) { return string_value_[name]; }    

bool VideoFilterImpl::Render(std::shared_ptr<VideoFrameData> frame, unsigned int outputTexture) {
    if (!PreRender(frame, outputTexture)) return false;
    if (!MainRender(frame, outputTexture)) return false;
    return EndRender();
}

void VideoFilterImpl::Initialize() {
    if (is_initialize_) return;
    is_initialize_ = true;
    // Compile and link shaders
    shader_program_ =
        GLUtils::CompileAndLinkProgram(filter_description_.vertex_shader_source, filter_description_.fragment_shader_source);
    if (!shader_program_) {
        LOGE(kVideoFilterImplTag, "Shader program failed to compile/link");
        is_initialize_ = false;
        return;
    }

    // Define a quad for rendering
    float vertices[] = {
        // Positions    // Texture Coords
        -1.0f, 1.0f,  0.0f, 1.0f,  // Top-left
        -1.0f, -1.0f, 0.0f, 0.0f,  // Bottom-left
        1.0f,  -1.0f, 1.0f, 0.0f,  // Bottom-right
        1.0f,  1.0f,  1.0f, 1.0f   // Top-right
    };

    // Setup VAO and VBO
    glGenVertexArrays(1, &vao_);
    glGenBuffers(1, &vbo_);

    glBindVertexArray(vao_);

    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);

    // Position attribute
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void*)0);
    glEnableVertexAttribArray(0);

    // Texture coord attribute
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), reinterpret_cast<void*>(2 * sizeof(float)));
    glEnableVertexAttribArray(1);

    glBindVertexArray(0);

    utexture_location_ = glGetUniformLocation(shader_program_, "u_texture");
}

bool VideoFilterImpl::PreRender(std::shared_ptr<VideoFrameData> frame, unsigned int outputTexture) {
    Initialize();
    if (!is_initialize_) return false;

    if (outputTexture == 0) {
        LOGE(kVideoFilterImplTag, "ERROR::FRAMEBUFFER::outputTexture is 0, cannot attach.");
        return false;
    }

    // Bind FBO and attach output texture
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, outputTexture, 0);

    // Check if FBO is complete
    GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        LOGE(kVideoFilterImplTag, "ERROR::FRAMEBUFFER::Framebuffer not complete, status=0x%x", static_cast<unsigned>(status));
        return false;
    }
    glViewport(0, 0, frame->width, frame->height);
    glClearColor(0.0, 0.0, 0.0, 0.0);
    glClear(GL_COLOR_BUFFER_BIT);
    glUseProgram(shader_program_);
    return true;
}

bool VideoFilterImpl::MainRender(std::shared_ptr<VideoFrameData> frame, unsigned int outputTexture) {
    // Bind input texture (glUseProgram already called in PreRender)
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, frame->texture_id);
    int loc = utexture_location_;
    if (loc == -1) {
        loc = glGetUniformLocation(shader_program_, "u_texture");
        if (loc != -1) utexture_location_ = loc;
    }
    if (loc == -1) {
        LOGE(kVideoFilterImplTag, "ERROR: uniform 'u_texture' not found or inactive!");
    } else {
        glUniform1i(loc, 0);
    }
    // Render quad
    glBindVertexArray(vao_);
    glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
    glBindVertexArray(0);
    return true;
}

bool VideoFilterImpl::EndRender() {
    glBindTexture(GL_TEXTURE_2D, 0);
    glUseProgram(0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
    return true;
}


int VideoFilterImpl::GetUniformLocation(const std::string& name) {
    auto [it, inserted] = uniform_location_cache_.try_emplace(name, glGetUniformLocation(shader_program_, name.c_str()));
    if (it->second == -1) LOGW(kVideoFilterImplTag, "Warning: uniform '%s' doesn't exist!", name.c_str());
    return it->second;
}

VideoFilterImpl* VideoFilterImpl::Create(VideoFilterType type) {
    switch (type) {
        case VideoFilterType::kFlipVertical:
            return new FlipVerticalFilter();
        case VideoFilterType::kGray:
            return new GrayFilter();
        case VideoFilterType::kInvert:
            return new InvertFilter();
        case VideoFilterType::kSticker:
            return new StickerFilter();
        default:
            break;
    }

    return nullptr;
}


};