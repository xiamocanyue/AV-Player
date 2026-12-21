#pragma once

#include <string>
#include "HlsRequest.h"
#include "Define/AVPacketData.h"

struct AVStream;

namespace AV {

struct DeMuxer {
    //异步事件回调，观察者模式
    //DeMuxer将数据拆分后，通过Listener将数据推出去
    struct Listener {
        virtual void OnDeMuxStart() = 0;
        virtual void OnDeMuxStop() = 0;
        virtual void OnDeMuxEOF() = 0;
        virtual void OnDeMuxError(int code, const char* msg) = 0;

        virtual void OnNotifyAudioStream(struct AVStream* stream) = 0;
        virtual void OnNotifyVideoStream(struct AVStream* stream) = 0;

        virtual void OnNotifyAudioPacket(std::shared_ptr<AVPacketData> packet) = 0;
        virtual void OnNotifyVideoPacket(std::shared_ptr<AVPacketData> packet) = 0;

        virtual ~Listener() = default;
    };

    virtual void SetListener(Listener* listener) = 0;

    virtual bool Open(const std::string& url, std::shared_ptr<HlsRequest> hls = {}) = 0;
    virtual void Start() = 0;
    virtual void Pause() = 0;
    virtual void SeekTo(float position) = 0;
    virtual void Stop() = 0;

    virtual float GetDuration() = 0;

    virtual ~DeMuxer() = default;

    static DeMuxer* Create();  

};

};