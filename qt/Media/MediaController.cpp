#include "MediaController.h"

#include <QImage>
#include <QOpenGLWidget>
#include <QPainter>
#include <QPdfDocument>

#include "Log.h"
#include "OpenGLView.h"

static const char *kMediaTag = "MediaController";

namespace AV {

/// 监听播放器 EOF，用于视频播放结束后自动切换到下一条。
class MediaController::EofListener : public AV::PlaybackListener {
public:
    explicit EofListener(MediaController *owner) : generation_(owner->generation_), owner_(owner) {}
    void NotifyPlaybackStarted() override {}
    void NotifyPlaybackTimeChanged(float timeStamp, float duration) override {
        QMetaObject::invokeMethod(owner_, [owner = owner_, id = generation_, timeStamp, duration]() {
            if (owner->generation_ == id && owner->isPlaying()) {
                if (owner->hls_request_ && duration > 0) owner->hls_progress_ = timeStamp / duration;
                emit owner->progressChanged(timeStamp, duration);
            }
        }, Qt::QueuedConnection);
    }
    void NotifyPlaybackPaused() override {}
    void NotifyPlaybackEOF() override {
        QMetaObject::invokeMethod(owner_, [owner = owner_, id = generation_]() {
            if (owner->generation_ == id && owner->isPlaying() && !owner->isBusy())
                owner->playNext();
        }, Qt::QueuedConnection);
    }

private:
    quint64 generation_;
    MediaController *owner_;
};

MediaController::MediaController(std::shared_ptr<AV::Player> player, std::shared_ptr<AV::VideoDisplay> display,
                                 AV::OpenGLView *glView, QObject *parent)
    : QObject(parent), player_ptr_(std::move(player)), display_ptr_(std::move(display)), open_gl_view_(glView) {
    slide_timer_ = new QTimer(this);
    slide_timer_->setInterval(100);
    connect(slide_timer_, &QTimer::timeout, this, &MediaController::onSlideTick);
}

MediaController::~MediaController() {
    stop();
    if (player_ptr_) player_ptr_->SetPlaybackListener(nullptr);
}

void MediaController::setPlaylist(std::shared_ptr<MediaPlaylist> playlist) { play_list_ = std::move(playlist); }

void MediaController::play(int index) {
    playItem(index);
}

void MediaController::playItem(int index) {
    if (!play_list_ || index < 0 || index >= play_list_->count()) {
        is_playing_ = false;
        emit playlistFinished();
        return;
    }
    stop();
    current_index_ = index;
    is_playing_ = true;
    is_pause_ = false;
    emit currentItemChanged(index);

    const MediaItem &item = play_list_->at(index);
    LOGI(kMediaTag, "playItem index=%d type=%d path=%s", index, static_cast<int>(item.type),
         item.is_hls ? "HLS" : item.path.toUtf8().constData());
    switch (item.type) {
    case MediaType::kVideo:
        playVideo(item);
        break;
    case MediaType::kImage:
        playImage(item);
        break;
    case MediaType::kPdf:
        playPdf(item);
        break;
    }
}

void MediaController::playVideo(const MediaItem &item) {
    endSlide();
    if (!player_ptr_) {
        playNext();
        return;
    }
    is_busy_ = true;
    if (item.is_hls) {
        openHls(item.path);
        return;
    }
    eof_listener_ptr_ = std::make_shared<EofListener>(this);
    player_ptr_->SetPlaybackListener(eof_listener_ptr_);
    std::string path = item.path.toStdString();
    bool ok = player_ptr_->Open(path);
    LOGI(kMediaTag, "playVideo Open=%d path=%s", ok ? 1 : 0, path.c_str());
    if (ok) {
        player_ptr_->Play();
    } else {
        LOGE(kMediaTag, "Failed to open video: %s", path.c_str());
        is_busy_ = false;
        playNext();
        return;
    }
    is_busy_ = false;
}

void MediaController::openHls(const QString &url, int retries, float position) {
    eof_listener_ptr_ = std::make_shared<EofListener>(this);
    player_ptr_->SetPlaybackListener(eof_listener_ptr_);
    hls_progress_ = position;
    emit hlsStatusChanged(retries ? QStringLiteral("正在恢复 HLS 点播…") : QStringLiteral("正在打开 HLS 点播…"));
    const auto id = generation_;
    hls_request_ = std::make_shared<HlsRequest>();
    hls_request_->retries = retries;
    hls_request_->onRetry = [this, id](int attempt, int delay) {
        QMetaObject::invokeMethod(this, [this, id, attempt, delay]() {
            if (id == generation_ && is_busy_)
                emit hlsStatusChanged(QStringLiteral("HLS 网络异常，%1 秒后第 %2 次重试").arg(delay).arg(attempt));
        }, Qt::QueuedConnection);
    };
    hls_request_->onReadError = [this, id, url](bool reconnect) {
        QMetaObject::invokeMethod(this, [this, id, url, reconnect]() {
            if (id != generation_) return;
            if (!reconnect) {
                failHls(QStringLiteral("HLS 读取或跳转失败，请检查网络后重试"));
                return;
            }
            // 读包中断后不能继续使用原来的 FFmpeg 上下文，从最近显示的画面恢复。
            const int attempts = hls_request_->retries;
            const bool paused = is_pause_;
            stop();
            is_pause_ = paused;
            is_playing_ = is_busy_ = true;
            openHls(url, attempts, hls_progress_);
        }, Qt::QueuedConnection);
    };
    // 打开和探测可能阻塞。只在 GUI 线程启动音频设备、更新控件。
    open_thread_ = std::thread([this, id, retries, position, request = hls_request_, path = url.toStdString()]() mutable {
        const bool ok = player_ptr_->Open(path, request);
        QMetaObject::invokeMethod(this, [this, id, ok, retries, position]() {
            if (id != generation_) return;
            open_thread_.join();
            if (!ok) {
                failHls(QStringLiteral("无法打开 HLS 点播，请检查地址和网络。仅支持有时长的视频点播清单"));
                return;
            }
            if (!retries) hls_request_->retries = 0;
            if (position > 0) player_ptr_->SeekTo(position);
            is_busy_ = false;
            emit hlsStatusChanged(QStringLiteral("HLS 点播"));
            if (!is_pause_) player_ptr_->Play();
        }, Qt::QueuedConnection);
    });
}

void MediaController::failHls(const QString &message) {
    const auto failure = hls_request_->failure;
    stop();
    emit playlistFinished();
    switch (failure) {
    case HlsRequest::Failure::NotFound:
        emit hlsStatusChanged(QStringLiteral("HLS 清单或分片不存在（HTTP 404），请检查地址"));
        break;
    case HlsRequest::Failure::Timeout:
        emit hlsStatusChanged(QStringLiteral("HLS 请求超时，已达到重试上限"));
        break;
    case HlsRequest::Failure::Network:
        emit hlsStatusChanged(QStringLiteral("HLS 多次连接失败，请检查网络、代理或视频源"));
        break;
    default:
        emit hlsStatusChanged(message);
    }
}

void MediaController::playImage(const MediaItem &item) {
    QImage img(item.path);
    if (img.isNull()) {
        LOGE(kMediaTag, "Failed to load image: %s", item.path.toUtf8().constData());
        playNext();
        return;
    }
    showRgbaImage(img);
    beginSlide(MediaItem::kSlideDuration);
}

void MediaController::playPdf(const MediaItem &item) {
    pdf_document_ = std::make_unique<QPdfDocument>();
    auto status = pdf_document_->load(item.path);
    if (status != QPdfDocument::Error::None) {
        LOGE(kMediaTag, "Failed to load pdf: %s", item.path.toUtf8().constData());
        pdf_document_.reset();
        playNext();
        return;
    }
    pdf_page_ = 0;
    // 渲染第一页
    QImage page = renderPdfPage(pdf_page_);
    if (page.isNull()) {
        playNext();
        return;
    }
    showRgbaImage(page);
    beginSlide(MediaItem::kSlideDuration);
}

void MediaController::showRgbaImage(const QImage &image) {
    if (!display_ptr_)
        return;
    // QImage 像素行序从上到下，OpenGL 纹理坐标原点在左下角，
    // 直接上传会导致画面上下颠倒，这里先垂直翻转。
    QImage rgba = image.convertToFormat(QImage::Format_RGBA8888).mirrored(false, true);
    auto frame = std::make_shared<AV::VideoFrameData>();
    frame->width = rgba.width();
    frame->height = rgba.height();
    const size_t bytes = static_cast<size_t>(rgba.sizeInBytes());
    auto *buf = new uint8_t[bytes];
    std::memcpy(buf, rgba.constBits(), bytes);
    frame->data_ptr = std::shared_ptr<uint8_t>(buf, std::default_delete<uint8_t[]>());

    // 显示帧由 GUI 线程提交，需要让 QOpenGLWidget 的 GL 上下文当前，
    // 以保证上一帧纹理在析构时能被正确释放。
    if (open_gl_view_)
        open_gl_view_->makeCurrent();
    display_ptr_->Render(frame, AV::VideoDisplay::EContentMode::kScaleAspectFit);
    if (open_gl_view_)
        open_gl_view_->doneCurrent();
}

QImage MediaController::renderPdfPage(int page) {
    if (!pdf_document_)
        return QImage();
    QSizeF pts = pdf_document_->pagePointSize(page);
    if (pts.isEmpty())
        return QImage();
    // 以宽度 1280 为基准等比缩放，保证清晰度
    const qreal targetWidth = 1280.0;
    qreal scale = targetWidth / pts.width();
    QSize renderSize = (pts * scale).toSize();
    QImage pageImg = pdf_document_->render(page, renderSize);
    if (pageImg.isNull())
        return QImage();

    // Qt 的 QPdfDocument::render 输出带透明背景（alpha=0, RGB=0），
    // 直接上屏会显示为黑色。这里合成到白底上，保证 PDF 内容正常可见。
    QImage result(renderSize, QImage::Format_RGBA8888);
    result.fill(Qt::white);
    {
        QPainter painter(&result);
        painter.drawImage(0, 0, pageImg);
    }
    return result;
}

void MediaController::beginSlide(float durationSec) {
    slide_duration_ = durationSec;
    slide_elapsed_ = 0.0f;
    emit progressChanged(0.0f, durationSec);
    slide_timer_->start();
}

void MediaController::endSlide() {
    slide_timer_->stop();
    slide_elapsed_ = 0.0f;
    slide_duration_ = 0.0f;
    if (pdf_document_) {
        pdf_document_.reset();
        pdf_page_ = -1;
    }
}

void MediaController::onSlideTick() {
    if (!is_playing_ || is_pause_)
        return;
    slide_elapsed_ += slide_timer_->interval() / 1000.0f;
    emit progressChanged(slide_elapsed_, slide_duration_);
    if (slide_elapsed_ < slide_duration_)
        return;

    // 当前条目播放完毕
    if (!play_list_)
        return;
    const MediaItem &item = play_list_->at(current_index_);
    if (item.type == MediaType::kPdf && pdf_document_ && pdf_page_ + 1 < pdf_document_->pageCount()) {
        // 翻到 PDF 下一页
        ++pdf_page_;
        QImage page = renderPdfPage(pdf_page_);
        if (!page.isNull()) {
            showRgbaImage(page);
            slide_elapsed_ = 0.0f;
            emit progressChanged(0.0f, slide_duration_);
            return;
        }
    }
    playNext();
}

void MediaController::playNext() {
    // 若用户已主动停止，则不再自动切到下一条
    if (!is_playing_)
        return;
    endSlide();
    if (!play_list_ || play_list_->count() == 0) {
        is_playing_ = false;
        return;
    }
    // 循环播放：最后一条播完后回到第一条
    int nextIndex = (current_index_ + 1) % play_list_->count();
    playItem(nextIndex);
}

void MediaController::pause() {
    if (!is_playing_ || is_busy_)
        return;
    is_pause_ = true;
    if (player_ptr_ && play_list_ && current_index_ >= 0 && current_index_ < play_list_->count() &&
        play_list_->at(current_index_).type == MediaType::kVideo) {
        player_ptr_->Pause();
    } else {
        slide_timer_->stop();
    }
}

void MediaController::resume() {
    if (!is_playing_ || !is_pause_)
        return;
    is_pause_ = false;
    if (player_ptr_ && play_list_ && current_index_ >= 0 && current_index_ < play_list_->count() &&
        play_list_->at(current_index_).type == MediaType::kVideo) {
        player_ptr_->Play();
    } else {
        slide_timer_->start();
    }
}

void MediaController::stop() {
    ++generation_;
    if (hls_request_) hls_request_->cancelled = true;
    if (open_thread_.joinable()) open_thread_.join();
    hls_request_.reset();
    // 先标记已停止，确保 Stop 过程中触发的 EOF 回调不会再启动下一条
    is_playing_ = false;
    is_pause_ = false;
    is_busy_ = false;
    emit hlsStatusChanged({});
    endSlide();
    if (player_ptr_)
        player_ptr_->Stop();
}

} // namespace AV
