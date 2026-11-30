#include "FileWriter.h"

#include <utility>

#include "AudioEncoder.h"
#include "Define/AudioSampleData.h"
#include "Define/AVPacketData.h"
#include "Define/FileWriterParameter.h"
#include "Define/VideoFrameData.h"
#include "Log.h"
#include "MuxerImpl.h"
#include "VideoEncoder.h"

namespace AV {

static const char* kFileWriterTag = "FileWriter";

struct FileWriter::Impl : AudioEncoder::Listener, VideoEncoder::Listener {
    explicit Impl(std::shared_ptr<GLContext> glContext);
    ~Impl() override;

    bool StartWriter(const std::string& outputFilePath, FileWriterParameter& parameters, int flags);
    void StopWriter();

    void NotifyAudioSamples(std::shared_ptr<AudioSampleData> audioSamples);
    void NotifyVideoFrame(std::shared_ptr<VideoFrameData> videoFrame);

    void NotifyAudioFinished();
    void NotifyVideoFinished();

    void SetUseGpu(bool useGpu);

private:
    // 继承自 AudioEncoder::Listener
    void OnAudioEncoderNotifyPacket(std::shared_ptr<AVPacketData>) override;
    void OnAudioEncoderNotifyFinished() override;

    // 继承自 VideoEncoder::Listener
    void OnVideoEncoderNotifyPacket(std::shared_ptr<AVPacketData>) override;
    void OnVideoEncoderNotifyFinished() override;

    std::unique_ptr<AudioEncoder> audio_encoder_ptr_;
    std::unique_ptr<VideoEncoder> video_encoder_ptr_;
    std::unique_ptr<Muxer> muxer_ptr_;
};

FileWriter::Impl::Impl(std::shared_ptr<GLContext> glContext)
    : audio_encoder_ptr_(std::make_unique<AudioEncoder>()),
      video_encoder_ptr_(std::make_unique<VideoEncoder>(std::move(glContext))),
      muxer_ptr_(Muxer::Create()) {

    audio_encoder_ptr_->SetListener(this);
    video_encoder_ptr_->SetListener(this);
}

FileWriter::Impl::~Impl() {
    StopWriter();
    audio_encoder_ptr_ = nullptr;
    video_encoder_ptr_ = nullptr;
    muxer_ptr_ = nullptr;
}

bool FileWriter::Impl::StartWriter(const std::string& outputFilePath, FileWriterParameter& parameters, int flags) {
    auto succ1 = audio_encoder_ptr_->Configure(parameters, flags);
    auto succ2 = video_encoder_ptr_->Configure(parameters, flags);
    auto succ3 = muxer_ptr_->Configure(outputFilePath, parameters, flags);
    LOGI(kFileWriterTag, "StartWriter: %d %d %d", succ1 ? 1 : 0, succ2 ? 1 : 0, succ3 ? 1 : 0);
    return succ1 && succ2 && succ3;
}

void FileWriter::Impl::StopWriter() {
    NotifyAudioFinished();
    NotifyVideoFinished();
}

void FileWriter::Impl::NotifyAudioSamples(std::shared_ptr<AudioSampleData> audioSamples) {
    if (audio_encoder_ptr_) audio_encoder_ptr_->NotifyAudioSamples(audioSamples);
}

void FileWriter::Impl::NotifyVideoFrame(std::shared_ptr<VideoFrameData> videoFrame) {
    if (video_encoder_ptr_) video_encoder_ptr_->NotifyVideoFrame(videoFrame);
}

void FileWriter::Impl::NotifyAudioFinished() {
    auto audioSamples = std::make_shared<AudioSampleData>();
    audioSamples->flags |= AVFrameFlag::kEOS;
    NotifyAudioSamples(audioSamples);
}

void FileWriter::Impl::NotifyVideoFinished() {
    auto videoFrame = std::make_shared<VideoFrameData>();
    videoFrame->flags |= AVFrameFlag::kEOS;
    NotifyVideoFrame(videoFrame);
}

void FileWriter::Impl::SetUseGpu(bool useGpu) {
    if (video_encoder_ptr_) video_encoder_ptr_->SetUseGpu(useGpu);
}

// 继承自 AudioEncoder::Listener
void FileWriter::Impl::OnAudioEncoderNotifyPacket(std::shared_ptr<AVPacketData> packet) {
    if (muxer_ptr_) muxer_ptr_->NotifyAudioPacket(packet);
}

void FileWriter::Impl::OnAudioEncoderNotifyFinished() {
    if (muxer_ptr_) muxer_ptr_->NotifyAudioFinished();
}

// 继承自 VideoEncoder::Listener
void FileWriter::Impl::OnVideoEncoderNotifyPacket(std::shared_ptr<AVPacketData> packet) {
    if (muxer_ptr_) muxer_ptr_->NotifyVideoPacket(packet);
}

void FileWriter::Impl::OnVideoEncoderNotifyFinished() {
    if (muxer_ptr_) muxer_ptr_->NotifyVideoFinished();
}

FileWriter::FileWriter(std::shared_ptr<GLContext> glContext) : impl_ptr_(std::make_unique<Impl>(std::move(glContext))) {}

FileWriter::~FileWriter() = default;

bool FileWriter::StartWriter(const std::string& outputFilePath, FileWriterParameter& parameters, int flags) {
    return impl_ptr_->StartWriter(outputFilePath, parameters, flags);
}

void FileWriter::StopWriter() { impl_ptr_->StopWriter(); }

void FileWriter::NotifyAudioSamples(std::shared_ptr<AudioSampleData> audioSamples) {
    impl_ptr_->NotifyAudioSamples(std::move(audioSamples));
}

void FileWriter::NotifyVideoFrame(std::shared_ptr<VideoFrameData> videoFrame) {
    impl_ptr_->NotifyVideoFrame(std::move(videoFrame));
}

void FileWriter::NotifyAudioFinished() { impl_ptr_->NotifyAudioFinished(); }

void FileWriter::NotifyVideoFinished() { impl_ptr_->NotifyVideoFinished(); }

void FileWriter::SetUseGpu(bool useGpu) { impl_ptr_->SetUseGpu(useGpu); }

}  // namespace AV
