#pragma once
#include "VideoFilter.h"
#include <QCheckBox>
#include <QLabel>
#include <QPushButton>
#include <QWidget>
#include <memory>
#include <qslider.h>

namespace AV {
struct Player;
class MediaController;
} // namespace AV

class ControllerWidget : public QWidget {
    Q_OBJECT
public:
    explicit ControllerWidget(QWidget *parent, std::shared_ptr<AV::Player> player);
    ~ControllerWidget() override = default;

    void setMediaController(AV::MediaController *controller) { controller_ptr_ = controller; }

private slots:
    void onPlayButtonClicked();
    void onExportButtonClicked();
    void onVideoFilterFlipVerticalButtonClicked();
    void onVideoFilterGrayButtonClicked();
    void onVideoFilterInvertButtonClicked();
    void onVideoFilterStickerButtonClicked();
    void onGpuCheckBoxToggled(bool checked);
    void onBrightnessChanged(int);

private:
    QPushButton *play_btn_{nullptr};
    QPushButton *export_btn_{nullptr};
    QPushButton *flip_vertical_filter_btn_{nullptr};
    QPushButton *gray_filter_btn_{nullptr};
    QPushButton *invert_filter_btn_{nullptr};
    QPushButton *sticker_filter_btn_{nullptr};
    QCheckBox *gpu_check_box_{nullptr};
    QSlider *bright_slider_{nullptr};

    std::shared_ptr<AV::Player> player_ptr_;
    AV::MediaController *controller_ptr_{nullptr};
    std::shared_ptr<AV::VideoFilter> bright_filter_;
};
