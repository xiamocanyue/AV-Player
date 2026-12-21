#include "ControllerWidget.h"

#include <QFileDialog>
#include <QHBoxLayout>
#include <QMessageBox>
#include <QPushButton>
#include <QStandardPaths>

#include "Media/MediaController.h"
#include "Player.h"
#include "VideoFilter.h"

ControllerWidget::ControllerWidget(QWidget *parent, std::shared_ptr<AV::Player> player)
    : QWidget(parent), player_ptr_(player) {
    // 初始化播放按钮（播放/停止切换）
    play_btn_ = new QPushButton("播放", this);
    connect(play_btn_, &QPushButton::clicked, this, &ControllerWidget::onPlayButtonClicked);

    // 初始化导出按钮
    export_btn_ = new QPushButton("录制", this);
    connect(export_btn_, &QPushButton::clicked, this, &ControllerWidget::onExportButtonClicked);

    // 初始化视频滤镜按钮 - 垂直翻转
    flip_vertical_filter_btn_ = new QPushButton("添加垂直翻转滤镜", this);
    connect(flip_vertical_filter_btn_, &QPushButton::clicked, this,
            &ControllerWidget::onVideoFilterFlipVerticalButtonClicked);

    // 亮度调节slid
    bright_slider_ = new QSlider(Qt::Horizontal, this);
    bright_slider_->setRange(-100, 100);
    bright_slider_->setValue(0);

    connect(bright_slider_, &QSlider::valueChanged, this, &ControllerWidget::onBrightnessChanged);

    // 初始化视频滤镜按钮 - 灰度
    gray_filter_btn_ = new QPushButton("添加黑白滤镜", this);
    connect(gray_filter_btn_, &QPushButton::clicked, this, &ControllerWidget::onVideoFilterGrayButtonClicked);

    // 初始化视频滤镜按钮 - 反转
    invert_filter_btn_ = new QPushButton("添加反色滤镜", this);
    connect(invert_filter_btn_, &QPushButton::clicked, this, &ControllerWidget::onVideoFilterInvertButtonClicked);

    sticker_filter_btn_ = new QPushButton("添加贴纸滤镜", this);
    connect(sticker_filter_btn_, &QPushButton::clicked, this, &ControllerWidget::onVideoFilterStickerButtonClicked);

    // GPU 编解码开关（默认关闭，即使用 CPU）
    gpu_check_box_ = new QCheckBox("GPU 编解码", this);
    gpu_check_box_->setChecked(false);
    gpu_check_box_->setToolTip("勾选后使用 NVIDIA GPU 进行视频编解码，需重新打开视频或重新录制生效");
    connect(gpu_check_box_, &QCheckBox::toggled, this, &ControllerWidget::onGpuCheckBoxToggled);

    // 布局设置
    auto *layout = new QHBoxLayout(this);
    layout->addWidget(play_btn_);
    layout->addWidget(export_btn_);
    layout->addStretch();
    layout->addWidget(flip_vertical_filter_btn_);
    layout->addWidget(gray_filter_btn_);
    layout->addWidget(invert_filter_btn_);
    layout->addWidget(sticker_filter_btn_);
    layout->addWidget(gpu_check_box_);
    layout->addWidget(bright_slider_);
    setLayout(layout);
}

void ControllerWidget::onBrightnessChanged(int num) {
    if (!player_ptr_)
        return;
    float brightness = static_cast<float>(num) / 100.0f;
    if (!bright_filter_) {
        bright_filter_ = player_ptr_->AddVideoFilter(AV::VideoFilterType::kBrightness);
    }
    if (bright_filter_) {
        bright_filter_->SetFloat("Brightness", brightness);
    }
}

void ControllerWidget::onPlayButtonClicked() {
    // 优先走媒体调度器（可统一处理视频 / 图片 / PDF 的播放/停止）
    if (controller_ptr_) {
        if (controller_ptr_->isPlaying()) {
            // 播放中 -> 停止
            controller_ptr_->stop();
            play_btn_->setText("播放");
        } else {
            // 停止中 -> 从播放列表第一项开始播放
            controller_ptr_->play(0);
            play_btn_->setText("停止");
        }
        return;
    }

    if (!player_ptr_)
        return;

    if (player_ptr_->IsPlaying()) {
        player_ptr_->Stop();
        play_btn_->setText("播放");
    } else {
        player_ptr_->Play();
        play_btn_->setText("停止");
    }
}

void ControllerWidget::onExportButtonClicked() {
    if (!player_ptr_)
        return;

    if (player_ptr_->IsRecording()) {
        player_ptr_->StopRecording();
        export_btn_->setText("录制");
    } else {
        if (!player_ptr_->IsPlaying()) {
            QMessageBox::information(nullptr, "提示", "非播放状态下无法录制视频！");
            return;
        }

#ifdef DEBUG_PATH
        // 如果cache 目录不存在，创建cache目录
        QDir dir(CACHE_DIR);
        if (!dir.exists())
            dir.mkpath(".");
        // 当前时间作为文件名
        auto fileName = std::to_string(std::chrono::system_clock::now().time_since_epoch().count()) + ".mp4";
        std::string outputPath = std::string(CACHE_DIR) + "/" + fileName;
        player_ptr_->StartRecording(outputPath, 0);
        export_btn_->setText("停止");
        return;
#endif

        QString dirName = QFileDialog::getSaveFileName(
            this, tr("选择导出路径"), QStandardPaths::writableLocation(QStandardPaths::DownloadLocation));
        if (dirName.isEmpty()) {
            return;
        }
        std::string dirNameStd = dirName.toStdString();
        player_ptr_->StartRecording(dirNameStd, 0);
        export_btn_->setText("停止");
    }
}

void ControllerWidget::onVideoFilterFlipVerticalButtonClicked() {
    if (!player_ptr_)
        return;

    if (flip_vertical_filter_btn_->text() == "添加垂直翻转滤镜") {
        auto videoFilter = player_ptr_->AddVideoFilter(AV::VideoFilterType::kFlipVertical);
        flip_vertical_filter_btn_->setText("移除垂直翻转滤镜");
    } else {
        player_ptr_->RemoveVideoFilter(AV::VideoFilterType::kFlipVertical);
        flip_vertical_filter_btn_->setText("添加垂直翻转滤镜");
    }
}

void ControllerWidget::onVideoFilterGrayButtonClicked() {
    if (!player_ptr_)
        return;

    if (gray_filter_btn_->text() == "添加黑白滤镜") {
        auto videoFilter = player_ptr_->AddVideoFilter(AV::VideoFilterType::kGray);
        gray_filter_btn_->setText("移除黑白滤镜");
    } else {
        player_ptr_->RemoveVideoFilter(AV::VideoFilterType::kGray);
        gray_filter_btn_->setText("添加黑白滤镜");
    }
}

void ControllerWidget::onVideoFilterInvertButtonClicked() {
    if (!player_ptr_)
        return;

    if (invert_filter_btn_->text() == "添加反色滤镜") {
        auto videoFilter = player_ptr_->AddVideoFilter(AV::VideoFilterType::kInvert);
        invert_filter_btn_->setText("移除反色滤镜");
    } else {
        player_ptr_->RemoveVideoFilter(AV::VideoFilterType::kInvert);
        invert_filter_btn_->setText("添加反色滤镜");
    }
}

void ControllerWidget::onVideoFilterStickerButtonClicked() {
    if (!player_ptr_)
        return;

    if (sticker_filter_btn_->text() == "添加贴纸滤镜") {
        auto videoFilter = player_ptr_->AddVideoFilter(AV::VideoFilterType::kSticker);
        if (videoFilter) {
            videoFilter->SetString("StickerPath", std::string(RESOURCE_DIR) + "/sticker/Sticker0.png");
            videoFilter->SetString("ModelPath", std::string(RESOURCE_DIR) + "/pack/Megatron");
        }
        sticker_filter_btn_->setText("移除贴纸滤镜");
    } else {
        player_ptr_->RemoveVideoFilter(AV::VideoFilterType::kSticker);
        sticker_filter_btn_->setText("添加贴纸滤镜");
    }
}

void ControllerWidget::onGpuCheckBoxToggled(bool checked) {
    if (!player_ptr_)
        return;
    player_ptr_->SetUseGpu(checked);
    if (checked) {
        QMessageBox::information(nullptr, "提示", "已开启 GPU 编解码。\n请重新打开视频或重新开始录制以生效。");
    }
}
