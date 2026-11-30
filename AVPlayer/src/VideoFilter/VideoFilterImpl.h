#pragma once 

#include <string>
#include <unordered_map>

#include "Define/VideoFrameData.h"
#include "VideoFilter.h"


namespace AV {

class VideoFilterImpl : public VideoFilter {
public:
    VideoFilterImpl() = default;
    ~VideoFilterImpl();

    VideoFilterType GetType() const override { return filter_description_.type; }

    void SetFloat(const std::string& name, float value) override;
    float GetFloat(const std::string& name) override;

    void SetInt(const std::string& name, int value) override;
    int GetInt(const std::string& name) override;

    void SetString(const std::string& name, const std::string& value) override;
    std::string GetString(const std::string& name) override;

    bool Render(std::shared_ptr<VideoFrameData> frame, unsigned int outputTexture);

    static VideoFilterImpl* Create(VideoFilterType type);

protected:
    virtual void Initialize();
    virtual bool MainRender(std::shared_ptr<VideoFrameData> frame, unsigned int outputTexture);
    bool PreRender(std::shared_ptr<VideoFrameData> frame, unsigned int outputTexture);
    bool EndRender();
    int GetUniformLocation(const std::string& name);

protected:
    struct VideoFilterDescription {
        VideoFilterType type{VideoFilterType::kNone};
        const char* vertex_shader_source{nullptr};
        const char* fragment_shader_source{nullptr};
    };
    
protected:
    VideoFilterDescription filter_description_;
    bool is_initialize_{false};
    unsigned int shader_program_{0};
    unsigned int vao_{0};
    unsigned int vbo_{0};
    int utexture_location_;
    std::unordered_map<std::string, int> uniform_location_cache_;
    std::unordered_map<std::string, float> float_value_;
    std::unordered_map<std::string, int> int_value_;
    std::unordered_map<std::string, std::string> string_value_;
};
    
};