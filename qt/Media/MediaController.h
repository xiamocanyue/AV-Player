#pragma once
#include <QObject>
#include <QTimer>
#include <memory>
#include <thread>

#include "Interface/VideoDisplay.h"
#include "MediaPlaylist.h"
#include "Player.h"

QT_BEGIN_NAMESPACE
class QPdfDocument;
QT_END_NAMESPACE

namespace AV {
class OpenGLView;
/// 媒体播放调度器：按播放列表依次播放视频 / 图片 / PDF。
/// - 视频：走原有 AV::Player（CPU/GPU 解码渲染路径不变）。
/// - 图片：解码为 RGBA 后直接上屏，停留 3 秒。
/// - PDF：每页渲染为图片上屏，每页停留 3 秒。
class MediaController : public QObject {
    Q_OBJECT
public:
    MediaController(std::shared_ptr<AV::Player> player, std::shared_ptr<AV::VideoDisplay> display,
                    AV::OpenGLView *glView, QObject *parent = nullptr);
    ~MediaController() override;

    void setPlaylist(std::shared_ptr<MediaPlaylist> playlist);

    void play(int index = 0);
    void playNext();
    void pause();
    void resume();
    void stop();

    bool isPlaying() const { return is_playing_; }
    bool isBusy() const { return is_busy_; }
    int currentIndex() const { return current_index_; }

signals:
    void currentItemChanged(int index);
    void progressChanged(float current, float total);
    void playlistFinished();
    void hlsStatusChanged(const QString &message);

private slots:
    void onSlideTick();

private:
    void playItem(int index);
    void playVideo(const MediaItem &item);
    void openHls(const QString &url, int retries = 0, float position = 0.0f);
    void failHls(const QString &message);
    void playImage(const MediaItem &item);
    void playPdf(const MediaItem &item);
    void showRgbaImage(const QImage &image);
    QImage renderPdfPage(int page);

    void beginSlide(float durationSec);
    void endSlide();

    std::shared_ptr<AV::Player> player_ptr_;
    std::shared_ptr<AV::VideoDisplay> display_ptr_;
    AV::OpenGLView *open_gl_view_{nullptr};
    std::shared_ptr<MediaPlaylist> play_list_;

    QTimer *slide_timer_{nullptr};
    float slide_duration_{0.0f};
    float slide_elapsed_{0.0f};

    int current_index_{-1};
    bool is_playing_{false};
    bool is_pause_{false};
    bool is_busy_{false}; ///< 防重入：playVideo 执行期间为 true

    std::thread open_thread_;
    std::shared_ptr<HlsRequest> hls_request_;
    float hls_progress_{0.0f};
    quint64 generation_{0};

    // PDF 播放状态
    std::unique_ptr<QPdfDocument> pdf_document_;
    int pdf_page_{-1};

    class EofListener;
    std::shared_ptr<EofListener> eof_listener_ptr_;
};

} // namespace AV
