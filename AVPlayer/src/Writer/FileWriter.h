
#pragma once 
#include <memory>
#include <string>

namespace AV {

class GLContext;
struct FileWriterParameter;
struct AudioSampleData;
struct VideoFrameData;

class FileWriter {
public:
    explicit FileWriter(std::shared_ptr<GLContext> glContext);
    ~FileWriter();

    bool StartWriter(const std::string& outputFilePath, FileWriterParameter& parameters, int flags);
    void StopWriter();

    void NotifyAudioSamples(std::shared_ptr<AudioSampleData> audioSamples);
    void NotifyVideoFrame(std::shared_ptr<VideoFrameData> videoFrame);

    void NotifyAudioFinished();
    void NotifyVideoFinished();

    void SetUseGpu(bool useGpu);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_ptr_;
};

};