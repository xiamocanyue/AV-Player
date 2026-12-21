#pragma once 

#include <memory>
#include <string>

namespace AV {

struct HlsRequest;
struct AudioSampleData;
struct VideoFrameData;

class FileReader {
public:
    struct Listener {
        virtual void OnFileReaderNotifyAudioSamples(std::shared_ptr<AudioSampleData>) = 0;
        virtual void OnFileReaderNotifyVideoFrame(std::shared_ptr<VideoFrameData>) = 0;

        virtual void OnFileReaderNotifyAudioFinished() = 0;
        virtual void OnFileReaderNotifyVideoFinished() = 0;
        virtual ~Listener() = default;
    };

    FileReader();
    ~FileReader();

    void SetListener(Listener* listener);

    bool Open(std::string& filePath, std::shared_ptr<HlsRequest> hls = {});
    void Start();
    void Pause();
    void SeekTo(float progress);
    void Stop();

    float GetDuration();
    int GetVideoWidth();
    int GetVideoHeight();
    void SetUseGpu(bool useGpu);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_ptr_;
};

};


