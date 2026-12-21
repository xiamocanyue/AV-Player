#include "MainWindow.h"

#include <QApplication>
#include <QDir>
#include <QSplitter>
#include <QVBoxLayout>
#include <qslider.h>

#include "ControllerWidget.h"
#include "OpenGLView.h"

MainWindow::MainWindow() : QWidget() {
    // 创建共享的OpenGL上下文
    auto sharedContext = std::make_shared<AV::GLContext>(QOpenGLContext::globalShareContext());
    player_ptr_ = std::shared_ptr<AV::Player>(AV::Player::Create(sharedContext));

    // 播放列表（XML 索引）
    play_list_xml_path_ = QDir::currentPath() + "/playlist.xml";
    playlist_ptr_ = std::make_shared<AV::MediaPlaylist>();
    // 启动时从 XML 恢复；若文件不存在则保持空列表，等待用户添加
    playlist_ptr_->loadFromXml(play_list_xml_path_);

    // 设置布局
    auto *vbox = new QVBoxLayout();
    vbox->setContentsMargins(0, 0, 0, 0);
    setLayout(vbox);

    // 左右分栏：左侧播放器，右侧播放列表
    auto *hbox = new QHBoxLayout();

    // 播放器主界面
    player_widget_ = new PlayerWidget(this, player_ptr_);
    hbox->addWidget(player_widget_, 4);

    // 播放列表面板
    play_list_widget_ = new PlaylistWidget(this);
    play_list_widget_->setPlaylist(playlist_ptr_);
    hbox->addWidget(play_list_widget_, 1);

    vbox->addLayout(hbox, 1);

    // 进度条：松开滑块时执行 seek，避免拖动过程中高频 seek 且防止进度更新抢夺滑块
    progress_slider_ = new QSlider(Qt::Horizontal, this);
    progress_slider_->setRange(0, 1000);
    progress_slider_->setValue(0);
    connect(progress_slider_, &QSlider::sliderReleased, this, [this]() { onSliderMoved(progress_slider_->value()); });
    connect(progress_slider_, &QSlider::actionTriggered, this, [this](int action) {
        if (action == QAbstractSlider::SliderPageStepAdd || action == QAbstractSlider::SliderPageStepSub) {
            onSliderMoved(progress_slider_->sliderPosition());
        }
    });
    vbox->addWidget(progress_slider_);

    auto *status = new QLabel(this);
    status->hide();
    vbox->addWidget(status);

    // 播放控件
    controller_widget_ = new ControllerWidget(this, player_ptr_);
    vbox->addWidget(controller_widget_);

    // 媒体播放调度器：统一编排视频 / 图片 / PDF
    controller_ptr_ = std::make_shared<AV::MediaController>(
        player_ptr_, player_widget_->openGLView()->GetVideoDisplayView(), player_widget_->openGLView(), this);
    controller_ptr_->setPlaylist(playlist_ptr_);
    controller_widget_->setMediaController(controller_ptr_.get());

    connect(controller_ptr_.get(), &AV::MediaController::hlsStatusChanged, status, [this, status](const QString &text) {
        status->setText(text);
        status->setVisible(!text.isEmpty());
        progress_slider_->setEnabled(!controller_ptr_->isBusy() || text.isEmpty());
        progress_slider_->setValue(0);
    });
    connect(play_list_widget_, &PlaylistWidget::playRequested, this, &MainWindow::onPlaylistPlayRequested);
    connect(controller_ptr_.get(), &AV::MediaController::currentItemChanged, this,
            &MainWindow::onControllerCurrentChanged);
    connect(controller_ptr_.get(), &AV::MediaController::progressChanged, this, &MainWindow::onControllerProgress);
    connect(controller_ptr_.get(), &AV::MediaController::playlistFinished, this,
            [this]() { controller_widget_->findChild<QPushButton *>()->setText(QStringLiteral("播放")); });
    connect(playlist_ptr_.get(), &AV::MediaPlaylist::changed, this, &MainWindow::onPlaylistChanged);

    // 启动后自动播放第一个条目，便于验证视频/图片/PDF 切换
    QTimer::singleShot(1200, this, [this]() {
        if (controller_ptr_->currentIndex() < 0 && playlist_ptr_->count() > 0 && !playlist_ptr_->at(0).is_hls)
            onPlaylistPlayRequested(0);
    });

    setMinimumWidth(1280);
    setMinimumHeight(720);
}

MainWindow::~MainWindow() {
    // 退出前持久化播放列表索引
    if (playlist_ptr_)
        playlist_ptr_->saveToXml(play_list_xml_path_);
}

void MainWindow::resizeEvent(QResizeEvent *event) { QWidget::resizeEvent(event); }
void MainWindow::mousePressEvent(QMouseEvent *event) { QWidget::mousePressEvent(event); }
void MainWindow::mouseMoveEvent(QMouseEvent *event) { QWidget::mouseMoveEvent(event); }
void MainWindow::mouseReleaseEvent(QMouseEvent *event) { QWidget::mouseReleaseEvent(event); }

void MainWindow::mouseDoubleClickEvent(QMouseEvent *event) {
    QWidget::mouseDoubleClickEvent(event);
    if (windowState() == Qt::WindowMaximized) {
        showNormal();
    } else {
        showMaximized();
    }
}

void MainWindow::onSliderMoved(int value) {
    // 仅视频支持 seek；图片/PDF 的进度由定时器驱动，不可拖动
    if (controller_ptr_ && playlist_ptr_) {
        int idx = controller_ptr_->currentIndex();
        if (!controller_ptr_->isBusy() && controller_ptr_->isPlaying() && idx >= 0 && idx < playlist_ptr_->count() &&
            playlist_ptr_->at(idx).type == AV::MediaType::kVideo) {
            player_ptr_->SeekTo(static_cast<float>(value) / 1000);
        }
    }
}

void MainWindow::onPlaylistPlayRequested(int index) {
    if (controller_ptr_) {
        controller_ptr_->play(index);
        controller_widget_->findChild<QPushButton *>()->setText(QStringLiteral("停止"));
    }
}

void MainWindow::onControllerCurrentChanged(int index) {
    if (play_list_widget_)
        play_list_widget_->setCurrentIndex(index);
}

void MainWindow::onControllerProgress(float current, float total) {
    if (progress_slider_->isSliderDown())
        return;
    if (total > 0.0f) {
        progress_slider_->setValue(static_cast<int>(current / total * 1000));
    } else {
        progress_slider_->setValue(0);
    }
}

void MainWindow::onPlaylistChanged() {
    // 列表变化时自动保存 XML 索引，支持目录重建后恢复
    if (playlist_ptr_)
        playlist_ptr_->saveToXml(play_list_xml_path_);
}
