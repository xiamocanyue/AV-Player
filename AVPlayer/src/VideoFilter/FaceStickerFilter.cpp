#include "FaceStickerFilter.h"

#include <mutex>
#include <vector>

#include "Log.h"
#include "Utils/GLUtils.h"

namespace AV {

static const char* kStickerFilterTag = "StickerFilter";

StickerFilter::StickerFilter() {
    filter_description_.type = VideoFilterType::kSticker;
    filter_description_.vertex_shader_source = R"(
        #version 330 core
        layout(location = 0) in vec2 a_position;
        layout(location = 1) in vec2 a_texCoord;

        out vec2 v_texCoord;
        uniform mat4 u_model;
        uniform bool u_isSticker;
        uniform bool u_isKeyPoint;

        void main() {
            if (u_isKeyPoint) {
                // 如果是关键点渲染，则只考虑位置，不需要纹理坐标
                gl_Position = u_model * vec4(a_position, 0.0, 1.0);
            } else {
                // 普通纹理渲染
                if (u_isSticker) {
                    gl_Position = u_model * vec4(a_position, 0.0, 1.0);
                    v_texCoord = vec2(a_texCoord.x, 1.0 - a_texCoord.y);
                } else {
                    gl_Position = vec4(a_position, 0.0, 1.0);
                    v_texCoord = a_texCoord;
                }
            }
        }
    )";

    filter_description_.fragment_shader_source = R"(
        #version 330 core
        in vec2 v_texCoord;
        out vec4 FragColor;

        uniform sampler2D u_texture;
        uniform sampler2D u_sticker;
        uniform bool u_isSticker;
        uniform bool u_isKeyPoint;
        uniform vec4 u_color;  // 用于控制关键点的颜色

        void main() {
            if (u_isKeyPoint) {
                // 如果是关键点渲染，直接输出 u_color，默认为绿色
                FragColor = u_color;
            } else {
                // 普通的纹理渲染
                vec4 color = u_isSticker ? texture(u_sticker, v_texCoord) : texture(u_texture, v_texCoord);
                if (u_isSticker && color.a < 0.05)
                    discard;
                FragColor = color;
            }
        }
    )";
}

StickerFilter::~StickerFilter() {
    if (sticker_texture_) {
        glDeleteTextures(1, &sticker_texture_);
        sticker_texture_ = 0;
    }

    if (session_) {
        HFReleaseInspireFaceSession(session_);
        session_ = nullptr;
    }
}

void StickerFilter::SetString(const std::string& name, const std::string& value) {
    VideoFilterImpl::SetString(name, value);
    std::lock_guard<std::mutex> lock(config_mutex_);
    if (name == "StickerPath") sticker_path_ = value;
    if (name == "ModelPath") model_path_ = value;
}

void StickerFilter::Initialize() {
    if (is_initialize_) return;

    std::string stickerPath;
    std::string modelPath;
    {
        std::lock_guard<std::mutex> lock(config_mutex_);
        stickerPath = sticker_path_;
        modelPath = model_path_;
    }

    // 等待调用方通过 SetString 传入贴纸与模型路径后再编译 shader，避免重复创建 GL 对象
    if (stickerPath.empty() || modelPath.empty()) {
        return;
    }

    VideoFilterImpl::Initialize();
    if (!is_initialize_) return;

    HFSetLogLevel(HF_LOG_NONE);
    if (!LoadFaceDetectionModel(modelPath)) {
        LOGE(kStickerFilterTag, "Failed to load InspireFace model: %s", modelPath.c_str());
        is_initialize_ = false;
        return;
    }

    sticker_texture_ = GLUtils::LoadImageFileToTexture(stickerPath, sticker_texture_width_, sticker_texture_height_);
    if (sticker_texture_ == 0) {
        LOGE(kStickerFilterTag, "Failed to load sticker texture: %s", stickerPath.c_str());
    }
    sticker_texture_location_ = glGetUniformLocation(shader_program_, "u_sticker");
    model_location_ = glGetUniformLocation(shader_program_, "u_model");
    is_sticker_location_ = glGetUniformLocation(shader_program_, "u_isSticker");
    is_keypoint_location_ = glGetUniformLocation(shader_program_, "u_isKeyPoint");
    LOGI(kStickerFilterTag, "StickerFilter initialized successfully (model=%s, sticker=%s)",
         modelPath.c_str(), stickerPath.c_str());
}

bool StickerFilter::MainRender(std::shared_ptr<VideoFrameData> frame, unsigned int outputTexture) {
    (void)outputTexture;
    DetectFaces(frame);

    // 1. 始终先渲染原始视频帧，保证未检测到人脸时画面正常输出且 EndRender 正常恢复状态
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, frame->texture_id);
    glUniform1i(utexture_location_, 0);

    glUniform1i(is_sticker_location_, GL_FALSE);
    glUniform1i(is_keypoint_location_, GL_FALSE);
    glBindVertexArray(vao_);
    glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
    glBindVertexArray(0);

    // 2. 叠加渲染每个检测到的人脸贴纸
    if (sticker_texture_ != 0 && !detected_faces_queue_.empty()) {
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, sticker_texture_);
        glUniform1i(sticker_texture_location_, 1);

        for (const auto& face : detected_faces_queue_) {
            glm::mat4 model = CalculateStickerModelMatrix(face.left_eye, face.right_eye, face.roll, face.yaw, face.pitch);
            glUniformMatrix4fv(model_location_, 1, GL_FALSE, glm::value_ptr(model));

            glUniform1i(is_sticker_location_, GL_TRUE);
            glUniform1i(is_keypoint_location_, GL_FALSE);
            glBindVertexArray(vao_);
            glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
            glBindVertexArray(0);
        }

        glBindTexture(GL_TEXTURE_2D, 0);
        glActiveTexture(GL_TEXTURE0);
        glDisable(GL_BLEND);
    }

    return true;
}

glm::mat4 StickerFilter::CalculateStickerModelMatrix(const glm::vec2& leftEye, const glm::vec2& rightEye, float roll,
                                                     float yaw, float pitch) {
    // 1. 计算左右眼之间的中心点作为脸部中心
    glm::vec2 faceCenter2D = (leftEye + rightEye) * 0.5f;

    // 2. 估计眼睛中心到额头的相对位置
    float eyeDistance = glm::distance(leftEye, rightEye);
    glm::vec3 relativeForeheadPos(0.0f, eyeDistance * 2.5f, 0.0f);

    // 3. 应用三维旋转矩阵
    glm::mat4 rotationMatrix = glm::mat4(1.0f);
    rotationMatrix = glm::rotate(rotationMatrix, glm::radians(yaw), glm::vec3(0.0f, 1.0f, 0.0f));
    rotationMatrix = glm::rotate(rotationMatrix, glm::radians(pitch), glm::vec3(1.0f, 0.0f, 0.0f));
    rotationMatrix = glm::rotate(rotationMatrix, glm::radians(-roll), glm::vec3(0.0f, 0.0f, 1.0f));

    // 4. 计算额头的绝对位置
    glm::vec3 foreheadPos3D = glm::vec3(rotationMatrix * glm::vec4(relativeForeheadPos, 1.0f));
    glm::vec3 faceCenter3D = glm::vec3(faceCenter2D, 0.0f);
    glm::vec3 finalForeheadPos = faceCenter3D + foreheadPos3D;

    // 5. 构造模型矩阵：平移 -> 旋转 -> 缩放
    glm::mat4 modelMatrix = glm::mat4(1.0f);
    modelMatrix = glm::translate(modelMatrix, finalForeheadPos);
    modelMatrix *= rotationMatrix;

    float scaleFactor = eyeDistance * 2.5f;
    modelMatrix = glm::scale(modelMatrix, glm::vec3(scaleFactor, scaleFactor, scaleFactor));

    return modelMatrix;
}

bool StickerFilter::LoadFaceDetectionModel(const std::string& modelPath) {
    if (modelPath.empty()) return false;

    static std::mutex launch_mutex;
    static bool s_launched = false;
    {
        std::lock_guard<std::mutex> lock(launch_mutex);
        if (!s_launched) {
            HResult ret = HFLaunchInspireFace(modelPath.c_str());
            if (ret != HSUCCEED) {
                LOGE(kStickerFilterTag, "HFLaunchInspireFace error: %ld (path=%s)", ret, modelPath.c_str());
                return false;
            }
            s_launched = true;
        }
    }

    HOption option = HF_ENABLE_QUALITY | HF_ENABLE_MASK_DETECT | HF_ENABLE_INTERACTION;
    HFDetectMode detMode = HF_DETECT_MODE_TRACK_BY_DETECTION;
    HInt32 maxDetectNum = 2;
    HInt32 detectPixelLevel = 320;
    HInt32 trackByDetectFps = 20;
    HResult sessionRet = HFCreateInspireFaceSessionOptional(option, detMode, maxDetectNum, detectPixelLevel,
                                                            trackByDetectFps, &session_);
    if (sessionRet != HSUCCEED) {
        LOGE(kStickerFilterTag, "Create FaceContext error: %ld", sessionRet);
        return false;
    }

    HFSessionSetTrackPreviewSize(session_, detectPixelLevel);
    HFSessionSetFilterMinimumFacePixelSize(session_, 0);

    return true;
}

bool StickerFilter::DetectFaces(std::shared_ptr<VideoFrameData> frame) {
    detected_faces_queue_.clear();
    if (!session_ || !frame || !frame->data_ptr || frame->width == 0 || frame->height == 0) {
        return false;
    }

    HFImageData imageParam = {0};
    imageParam.data = frame->data_ptr.get();
    imageParam.width = static_cast<HInt32>(frame->width);
    imageParam.height = static_cast<HInt32>(frame->height);
    imageParam.rotation = HF_CAMERA_ROTATION_0;
    imageParam.format = HF_STREAM_RGBA;

    HFImageStream imageHandle = {0};
    if (HFCreateImageStream(&imageParam, &imageHandle) != HSUCCEED) {
        LOGE(kStickerFilterTag, "Create ImageStream error");
        return false;
    }

    HFMultipleFaceData multipleFaceData = {0};
    if (HFExecuteFaceTrack(session_, imageHandle, &multipleFaceData) != HSUCCEED) {
        LOGE(kStickerFilterTag, "Execute HFExecuteFaceTrack error");
        HFReleaseImageStream(imageHandle);
        return false;
    }

    HInt32 numOfLmk = 0;
    HFGetNumOfFaceDenseLandmark(&numOfLmk);
    std::vector<HPoint2f> denseLandmarkPoints(numOfLmk > 0 ? static_cast<size_t>(numOfLmk) : 0);

    for (int index = 0; index < multipleFaceData.detectedNum; ++index) {
        if (numOfLmk <= 105) continue;
        if (HFGetFaceDenseLandmarkFromFaceToken(multipleFaceData.tokens[index], denseLandmarkPoints.data(), numOfLmk) !=
            HSUCCEED) {
            LOGE(kStickerFilterTag, "HFGetFaceDenseLandmarkFromFaceToken error!!");
            continue;
        }

        std::vector<glm::vec2> points;
        points.reserve(static_cast<size_t>(numOfLmk));
        for (int i = 0; i < numOfLmk; ++i) {
            // 坐标转换，映射到 [-1.0, 1.0] 的 OpenGL 坐标系
            points.emplace_back((denseLandmarkPoints[i].x / frame->width) * 2.0f - 1.0f,
                                1.0f - (denseLandmarkPoints[i].y / frame->height) * 2.0f);
        }

        // 转换左眼和右眼坐标
        glm::vec2 leftEye((denseLandmarkPoints[105].x / frame->width) * 2.0f - 1.0f,
                          1.0f - (denseLandmarkPoints[105].y / frame->height) * 2.0f);
        glm::vec2 rightEye((denseLandmarkPoints[55].x / frame->width) * 2.0f - 1.0f,
                           1.0f - (denseLandmarkPoints[55].y / frame->height) * 2.0f);

        detected_faces_queue_.push_back(DetectedFaceInfo(leftEye, rightEye, multipleFaceData.angles.roll[index],
                                                         multipleFaceData.angles.yaw[index],
                                                         multipleFaceData.angles.pitch[index], points));
    }

    if (HFReleaseImageStream(imageHandle) != HSUCCEED) {
        LOGE(kStickerFilterTag, "Release ImageStream error");
    }
    return !detected_faces_queue_.empty();
}

};
