#pragma once
#include <qslider.h>
#ifdef _WIN32
#include <glad/glad.h>
#endif
#include <QDockWidget>
#include <QLabel>
#include <QMainWindow>
#include <QOpenGLContext>
#include <QSlider>
#include <QSplitter>

#include "Media/MediaController.h"
#include "Media/MediaPlaylist.h"
#include "Player.h"
#include "UI/ControllerWidget.h"
#include "UI/PlayerWidget.h"
#include "UI/PlaylistWidget.h"

class MainWindow : public QWidget {
    Q_OBJECT
public:
    MainWindow();
    ~MainWindow() override;

protected:
    void resizeEvent(QResizeEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;

private slots:
    void onSliderMoved(int value);
    void onPlaylistPlayRequested(int index);
    void onControllerCurrentChanged(int index);
    void onControllerProgress(float current, float total);
    void onPlaylistChanged();

private:
    PlayerWidget *player_widget_{nullptr};
    QSlider *progress_slider_{nullptr};
    ControllerWidget *controller_widget_{nullptr};
    PlaylistWidget *play_list_widget_{nullptr};

    std::shared_ptr<AV::Player> player_ptr_;
    std::shared_ptr<AV::MediaPlaylist> playlist_ptr_;
    std::shared_ptr<AV::MediaController> controller_ptr_;

    QString play_list_xml_path_;
};
