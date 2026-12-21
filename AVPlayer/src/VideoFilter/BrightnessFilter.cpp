#include "BrightnessFilter.h"
#include "VideoFilterImpl.h"
#include "glad/glad.h"
#include <algorithm>
#include <atomic>

namespace AV {

BrightnessFilter::BrightnessFilter() {
    filter_description_.type = VideoFilterType::kBrightness;
    filter_description_.vertex_shader_source = R"(
            #version 330 core
            layout(location = 0) in vec2 a_position;
            layout(location = 1) in vec2 a_texCoord;
            out vec2 v_texCoord;
            void main() {
                gl_Position = vec4(a_position, 0.0, 1.0);
                v_texCoord = a_texCoord;
            }
        )";
    filter_description_.fragment_shader_source = R"(
            #version 330 core
            in vec2 v_texCoord;
            out vec4 FragColor;
            uniform sampler2D u_texture;
            uniform float u_brightness;
            void main() {
                vec4 color = texture(u_texture, v_texCoord);
                vec3 result = clamp(color.rgb + vec3(u_brightness), 0.0, 1.0);
                FragColor = vec4(result, color.a);
            }
        )";
}

void BrightnessFilter::SetFloat(const std::string &name, float value) {
    if (name == "Brightness") {
        brightness_.store(std::clamp(value, -1.0f, 1.0f), std::memory_order_relaxed);
    }
}

float BrightnessFilter::GetFloat(const std::string &name) {
    if (name == "Brightness") {
        return brightness_.load(std::memory_order_relaxed);
    }
    return 0.0f;
}

bool BrightnessFilter::MainRender(std::shared_ptr<VideoFrameData> frame, unsigned int outputTexture) {
    float bright = GetFloat("Brightness");
    GLint location = GetUniformLocation("u_brightness");
    glUniform1f(location, bright);
    return VideoFilterImpl::MainRender(frame, outputTexture);
}

}; // namespace AV