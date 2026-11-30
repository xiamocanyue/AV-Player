#pragma once 

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <mutex>


#include "VideoFilterImpl.h"
#if __has_include("inspireface.h")
#include "inspireface.h"
#elif __has_include("../../../3rdparty/InspireFace-x86_64/include/inspireface.h")
#include "../../../3rdparty/InspireFace-x86_64/include/inspireface.h"
#elif __has_include("../../../3rdparty/InspireFace-arm64/include/inspireface.h")
#include "../../../3rdparty/InspireFace-arm64/include/inspireface.h"
#else
#error "Cannot find inspireface.h. Check include paths for InspireFace SDK."
#endif


namespace AV {

class StickerFilter : public VideoFilterImpl {
public:
    StickerFilter();
    ~StickerFilter() override;
    void SetString(const std::string& name, const std::string& value) override;
    bool MainRender(std::shared_ptr<VideoFrameData> frame, unsigned int outputTexture) override;
    void Initialize() override;

private:
    bool LoadFaceDetectionModel(const std::string& modelPath);
    bool DetectFaces(std::shared_ptr<VideoFrameData> frame);
    glm::mat4 CalculateStickerModelMatrix(const glm::vec2& leftEye, const glm::vec2& rightEye, float roll, float yaw,
                                          float pitch);

private:
    struct DetectedFaceInfo {
        const glm::vec2 left_eye;
        const glm::vec2 right_eye;
        float roll;
        float yaw;
        float pitch;

        std::vector<glm::vec2> key_points;

        DetectedFaceInfo(const glm::vec2& leftEye, const glm::vec2& rightEye, float roll, float yaw, float pitch,
                         const std::vector<glm::vec2>& points)
            : left_eye(leftEye), right_eye(rightEye), roll(roll), yaw(yaw), pitch(pitch), key_points(points) {}
    };

    std::mutex config_mutex_;
    std::string sticker_path_;
    std::string model_path_;
    unsigned sticker_texture_{0};
    int sticker_texture_width_{0};
    int sticker_texture_height_{0};
    int sticker_texture_location_{0};
    int model_location_{0};
    int is_sticker_location_{0};
    int is_keypoint_location_{0};

    // 人脸检测相关
    HFSession session_{0};
    std::vector<DetectedFaceInfo> detected_faces_queue_;
};

} ;


