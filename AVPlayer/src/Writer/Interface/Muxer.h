#pragma once
#include <memory>
#include <string>

#include "Define/FileWriterParameter.h"
#include "Define/AVPacketData.h"

namespace AV {

struct Muxer {
    virtual bool Configure(const std::string& outputFilePath, FileWriterParameter& parameters, int flags) = 0;
    virtual void NotifyAudioPacket(std::shared_ptr<AVPacketData> packet) = 0;
    virtual void NotifyVideoPacket(std::shared_ptr<AVPacketData> packet) = 0;
    virtual void NotifyAudioFinished() = 0;
    virtual void NotifyVideoFinished() = 0;

    virtual ~Muxer() = default;

    static Muxer* Create();
};

};
