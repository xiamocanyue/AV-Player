#include "PlaylistWidget.h"

#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QMessageBox>
#include <QUrl>
#include <QVBoxLayout>

PlaylistWidget::PlaylistWidget(QWidget *parent) : QWidget(parent) {
    list_widget_ = new QListWidget(this);
    list_widget_->setSelectionMode(QAbstractItemView::SingleSelection);

    add_file_btn_ = new QPushButton(QStringLiteral("添加文件"), this);
    add_folder_btn_ = new QPushButton(QStringLiteral("添加目录"), this);
    remove_btn_ = new QPushButton(QStringLiteral("移除"), this);
    up_btn_ = new QPushButton(QStringLiteral("上移"), this);
    down_btn_ = new QPushButton(QStringLiteral("下移"), this);
    play_btn_ = new QPushButton(QStringLiteral("播放"), this);

    connect(add_file_btn_, &QPushButton::clicked, this, &PlaylistWidget::onAddFiles);
    connect(add_folder_btn_, &QPushButton::clicked, this, &PlaylistWidget::onAddFolder);
    connect(remove_btn_, &QPushButton::clicked, this, &PlaylistWidget::onRemove);
    connect(up_btn_, &QPushButton::clicked, this, &PlaylistWidget::onMoveUp);
    connect(down_btn_, &QPushButton::clicked, this, &PlaylistWidget::onMoveDown);
    connect(play_btn_, &QPushButton::clicked, this, &PlaylistWidget::onPlay);
    connect(list_widget_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *) { onPlay(); });

    auto *hls = new QPushButton(QStringLiteral("打开 HLS 点播"), this);
    connect(hls, &QPushButton::clicked, this, [this]() {
        if (!playlist_ptr_) return;
        bool ok = false;
        const auto url = QInputDialog::getText(this, QStringLiteral("打开 HLS 点播"),
            QStringLiteral("输入 HTTP 或 HTTPS 的 .m3u8 地址\\n带查询参数的地址仅本次使用"),
            QLineEdit::Normal, {}, &ok);
        if (!ok) return;
        if (!playlist_ptr_->addHls(url)) {
            QMessageBox::warning(this, QStringLiteral("无效地址"),
                QStringLiteral("请输入有效的点播地址，例如 https://example.com/video/index.m3u8"));
            return;
        }
        setCurrentIndex(playlist_ptr_->count() - 1);
        onPlay();
    });

    auto *btnRow1 = new QHBoxLayout();
    btnRow1->addWidget(add_file_btn_);
    btnRow1->addWidget(add_folder_btn_);
    btnRow1->addWidget(remove_btn_);

    auto *btnRow2 = new QHBoxLayout();
    btnRow2->addWidget(up_btn_);
    btnRow2->addWidget(down_btn_);
    btnRow2->addWidget(play_btn_);

    auto *vbox = new QVBoxLayout(this);
    vbox->setContentsMargins(4, 4, 4, 4);
    vbox->addWidget(list_widget_, 1);
    vbox->addWidget(hls);
    vbox->addLayout(btnRow1);
    vbox->addLayout(btnRow2);
}

void PlaylistWidget::setPlaylist(std::shared_ptr<AV::MediaPlaylist> playlist) {
    if (playlist_ptr_)
        disconnect(playlist_ptr_.get(), &AV::MediaPlaylist::changed, this, &PlaylistWidget::onPlaylistChanged);
    playlist_ptr_ = std::move(playlist);
    if (playlist_ptr_)
        connect(playlist_ptr_.get(), &AV::MediaPlaylist::changed, this, &PlaylistWidget::onPlaylistChanged);
    refresh();
}

void PlaylistWidget::refresh() {
    list_widget_->clear();
    if (!playlist_ptr_)
        return;
    for (int i = 0; i < playlist_ptr_->count(); ++i) {
        const auto &item = playlist_ptr_->at(i);
        if (item.is_hls) {
            const QUrl url(item.path);
            list_widget_->addItem(QStringLiteral("[HLS] %1 / %2").arg(url.host(), url.fileName()));
            continue;
        }
        QString label =
            QStringLiteral("[%1] %2").arg(AV::MediaItem::TypeName(item.type)).arg(QFileInfo(item.path).fileName());
        if (item.type == AV::MediaType::kPdf)
            label += QStringLiteral(" (%1页)").arg(item.page_count);
        list_widget_->addItem(label);
    }
}

int PlaylistWidget::currentIndex() const { return list_widget_->currentRow(); }

void PlaylistWidget::setCurrentIndex(int index) {
    if (index >= 0 && index < list_widget_->count())
        list_widget_->setCurrentRow(index);
}

void PlaylistWidget::onPlaylistChanged() { refresh(); }

void PlaylistWidget::onAddFiles() {
    if (!playlist_ptr_)
        return;
    QStringList files =
        QFileDialog::getOpenFileNames(this, QStringLiteral("选择媒体文件"), QString(),
                                      QStringLiteral("媒体文件 (*.mp4 *.avi *.mov *.mkv *.flv *.wmv *.ts *.m4v *.webm "
                                                     "*.jpg *.jpeg *.png *.bmp *.gif *.webp *.tif *.tiff *.pdf)"));
    if (!files.isEmpty())
        playlist_ptr_->addItems(files);
}

void PlaylistWidget::onAddFolder() {
    if (!playlist_ptr_)
        return;
    QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("选择媒体目录"));
    if (!dir.isEmpty())
        playlist_ptr_->rebuildFromDirectory(dir);
}

void PlaylistWidget::onRemove() {
    if (!playlist_ptr_)
        return;
    int row = currentIndex();
    if (row >= 0)
        playlist_ptr_->removeAt(row);
}

void PlaylistWidget::onMoveUp() {
    if (playlist_ptr_)
        playlist_ptr_->moveUp(currentIndex());
}

void PlaylistWidget::onMoveDown() {
    if (playlist_ptr_)
        playlist_ptr_->moveDown(currentIndex());
}

void PlaylistWidget::onPlay() {
    int row = currentIndex();
    if (row >= 0)
        emit playRequested(row);
}
