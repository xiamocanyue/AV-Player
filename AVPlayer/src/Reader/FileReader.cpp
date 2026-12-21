#include "FileReader.h"

#include <mutex>
#include <utility>

#include "AudioDecoder.h"
#include "Interface/DeMuxer.h"
#include "Log.h"
#include "VideoDecoder.h"


static const char* kFileReaderTag = "FileReader";

namespace AV {

struct FileReader::Impl : DeMuxer::Listener, AudioDecoder::Listener, VideoDecoder::Listener {

    Impl();
    ~Impl() override;

    void SetListener(FileReader::Listener* listener);

    bool Open(std::string& filePath, std::shared_ptr<HlsRequest> hls);
    void Start();
    void Pause();
    void SeekTo(float progress);
    void Stop();

    float GetDuration();
    int GetVideoWidth();
    int GetVideoHeight();
    void SetUseGpu(bool useGpu);

private:
    // 继承自DeMuxer::Listener
    void OnDeMuxStart() override;
    void OnDeMuxStop() override;
    void OnDeMuxEOF() override;
    void OnDeMuxError(int code, const char* msg) override;
    void OnNotifyAudioStream(struct AVStream* stream) override;
    void OnNotifyVideoStream(struct AVStream* stream) override;
    void OnNotifyAudioPacket(std::shared_ptr<AVPacketData> packet) override;
    void OnNotifyVideoPacket(std::shared_ptr<AVPacketData> packet) override;

    // 继承自AudioDecoder::Listener
    void OnNotifyAudioSamples(std::shared_ptr<AudioSampleData>) override;

    // 继承自VideoDecoder::Listener
    void OnNotifyVideoFrame(std::shared_ptr<VideoFrameData>) override;

    // 数据回调
    FileReader::Listener* listener_ptr_{nullptr};
    std::mutex listener_mutex_;

    // 解封装器
    std::unique_ptr<DeMuxer> demuxer_ptr_;

    // 解码器
    std::unique_ptr<AudioDecoder> audio_decoder_ptr_;
    std::unique_ptr<VideoDecoder> video_decoder_ptr_;
};

FileReader::Impl::Impl()
    : demuxer_ptr_(DeMuxer::Create()),
      audio_decoder_ptr_(std::make_unique<AudioDecoder>(2, 44100)),
      video_decoder_ptr_(std::make_unique<VideoDecoder>()) {

    // 串联各个模块
    demuxer_ptr_->SetListener(this);
    audio_decoder_ptr_->SetListener(this);
    video_decoder_ptr_->SetListener(this);
}

FileReader::Impl::~Impl() {
    // 先停止解封装和解码线程，再销毁它们使用的回调对象。
    Stop();
    audio_decoder_ptr_ = nullptr;
    video_decoder_ptr_ = nullptr;
    demuxer_ptr_ = nullptr;
}

void FileReader::Impl::SetListener(FileReader::Listener* listener) {
    std::lock_guard<std::mutex> lock(listener_mutex_);
    listener_ptr_ = listener;
}

bool FileReader::Impl::Open(std::string& filePath, std::shared_ptr<HlsRequest> hls) {
    if (!demuxer_ptr_) return false;
    if (!hls) LOGI(kFileReaderTag, "Open filePath: %s", filePath.c_str());
    return demuxer_ptr_->Open(filePath, std::move(hls));
}

void FileReader::Impl::Start() {
    if (demuxer_ptr_) demuxer_ptr_->Start();
    if (audio_decoder_ptr_) audio_decoder_ptr_->Start();
    if (video_decoder_ptr_) video_decoder_ptr_->Start();
}

void FileReader::Impl::Pause() {
    if (demuxer_ptr_) demuxer_ptr_->Pause();
    if (audio_decoder_ptr_) audio_decoder_ptr_->Pause();
    if (video_decoder_ptr_) video_decoder_ptr_->Pause();
}

void FileReader::Impl::SeekTo(float position) {
    if (demuxer_ptr_) demuxer_ptr_->SeekTo(position);
}

void FileReader::Impl::Stop() {
    if (demuxer_ptr_) demuxer_ptr_->Stop();
    if (audio_decoder_ptr_) audio_decoder_ptr_->Stop();
    if (video_decoder_ptr_) video_decoder_ptr_->Stop();
}

float FileReader::Impl::GetDuration() { return demuxer_ptr_ ? demuxer_ptr_->GetDuration() : 0; }

int FileReader::Impl::GetVideoWidth() { return video_decoder_ptr_ ? video_decoder_ptr_->GetVideoWidth() : 0; }

int FileReader::Impl::GetVideoHeight() { return video_decoder_ptr_ ? video_decoder_ptr_->GetVideoHeight() : 0; }

void FileReader::Impl::SetUseGpu(bool useGpu) {
    if (video_decoder_ptr_) video_decoder_ptr_->SetUseGpu(useGpu);
}

// 继承自DeMuxer::Listener
void FileReader::Impl::OnDeMuxStart() { LOGI(kFileReaderTag, "OnDeMuxStart"); }

void FileReader::Impl::OnDeMuxStop() { LOGI(kFileReaderTag, "OnDeMuxStop"); }

void FileReader::Impl::OnDeMuxEOF() {
    LOGI(kFileReaderTag, "OnDeMuxEOF");
    std::lock_guard<std::mutex> lock(listener_mutex_);
    if (listener_ptr_) {
        listener_ptr_->OnFileReaderNotifyAudioFinished();
        listener_ptr_->OnFileReaderNotifyVideoFinished();
    }
}

void FileReader::Impl::OnDeMuxError(int code, const char* msg) { LOGI(kFileReaderTag, "OnDeMuxError"); }


void FileReader::Impl::OnNotifyAudioStream(struct AVStream* stream) {
    if (audio_decoder_ptr_) audio_decoder_ptr_->SetStream(stream);
}

void FileReader::Impl::OnNotifyVideoStream(struct AVStream* stream) {
    if (video_decoder_ptr_) video_decoder_ptr_->SetStream(stream);
}

void FileReader::Impl::OnNotifyAudioPacket(std::shared_ptr<AVPacketData> packet) {
    if (audio_decoder_ptr_) audio_decoder_ptr_->Decode(packet);
}

void FileReader::Impl::OnNotifyVideoPacket(std::shared_ptr<AVPacketData> packet) {
    if (video_decoder_ptr_) video_decoder_ptr_->Decode(packet);
}

// 继承自AudioDecoder::Listener
void FileReader::Impl::OnNotifyAudioSamples(std::shared_ptr<AudioSampleData> audioSamples) {
    std::lock_guard<std::mutex> lock(listener_mutex_);
    if (listener_ptr_) listener_ptr_->OnFileReaderNotifyAudioSamples(audioSamples);
}

// 继承自VideoDecoder::Listener
void FileReader::Impl::OnNotifyVideoFrame(std::shared_ptr<VideoFrameData> videoFrame) {
    std::lock_guard<std::mutex> lock(listener_mutex_);
    if (listener_ptr_) listener_ptr_->OnFileReaderNotifyVideoFrame(videoFrame);
}



FileReader::FileReader() : impl_ptr_(std::make_unique<Impl>()) {}

FileReader::~FileReader() = default;

void FileReader::SetListener(Listener* listener) { impl_ptr_->SetListener(listener); }

bool FileReader::Open(std::string& filePath, std::shared_ptr<HlsRequest> hls) { return impl_ptr_->Open(filePath, std::move(hls)); }

void FileReader::Start() { impl_ptr_->Start(); }

void FileReader::Pause() { impl_ptr_->Pause(); }

void FileReader::SeekTo(float progress) { impl_ptr_->SeekTo(progress); }

void FileReader::Stop() { impl_ptr_->Stop(); }

float FileReader::GetDuration() { return impl_ptr_->GetDuration(); }

int FileReader::GetVideoWidth() { return impl_ptr_->GetVideoWidth(); }

int FileReader::GetVideoHeight() { return impl_ptr_->GetVideoHeight(); }

void FileReader::SetUseGpu(bool useGpu) { impl_ptr_->SetUseGpu(useGpu); }

};


