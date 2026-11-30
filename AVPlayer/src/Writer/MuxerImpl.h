#pragma once

#include <list>
#include <mutex>

#include "Interface/Muxer.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
}

namespace AV {

class MuxerImpl : public Muxer {
public:
    MuxerImpl() = default;
    ~MuxerImpl();

    bool Configure(const std::string &outputFilePath, FileWriterParameter &parameters, int flags) override;
    void NotifyAudioPacket(std::shared_ptr<AVPacketData> packet) override;
    void NotifyVideoPacket(std::shared_ptr<AVPacketData> packet) override;
    void NotifyAudioFinished() override;
    void NotifyVideoFinished() override;

private:
    void WriteInterleavedPackets();

private:
    struct StreamInfo {
        AVStream *av_stream{nullptr};
        bool is_extra_data_written{false};
        bool is_finished{false};
        std::list<std::shared_ptr<AVPacketData>> packet_queue;
    };

    std::mutex muxer_mutex_;
    AVFormatContext *format_ctx_{nullptr};

    StreamInfo audio_stream_;
    StreamInfo video_stream_;
};

}; // namespace AV
