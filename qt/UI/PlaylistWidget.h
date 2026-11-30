#pragma once
#include <QListWidget>
#include <QPushButton>
#include <QWidget>
#include <memory>

#include "Media/MediaPlaylist.h"

class PlaylistWidget : public QWidget {
    Q_OBJECT
public:
    explicit PlaylistWidget(QWidget *parent = nullptr);

    void setPlaylist(std::shared_ptr<AV::MediaPlaylist> playlist);
    int currentIndex() const;
    void setCurrentIndex(int index);

signals:
    void playRequested(int index);
    void removeRequested(int index);

private slots:
    void onAddFiles();
    void onAddFolder();
    void onRemove();
    void onMoveUp();
    void onMoveDown();
    void onPlay();
    void onPlaylistChanged();

private:
    void refresh();

    QListWidget *list_widget_{nullptr};
    QPushButton *add_file_btn_{nullptr};
    QPushButton *add_folder_btn_{nullptr};
    QPushButton *remove_btn_{nullptr};
    QPushButton *up_btn_{nullptr};
    QPushButton *down_btn_{nullptr};
    QPushButton *play_btn_{nullptr};
    std::shared_ptr<AV::MediaPlaylist> playlist_ptr_;
};
