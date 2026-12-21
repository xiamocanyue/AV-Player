#include "MediaPlaylist.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QUrl>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>

#include <QPdfDocument>

namespace AV {

MediaPlaylist::MediaPlaylist(QObject *parent) : QObject(parent) {}

bool MediaPlaylist::isSupported(const QString &filePath) {
    const QString suffix = QFileInfo(filePath).suffix().toLower();
    static const QStringList exts = {"mp4", "avi",  "mov", "mkv", "flv", "wmv",  "ts",  "m4v",  "webm",
                                     "jpg", "jpeg", "png", "bmp", "gif", "webp", "tif", "tiff", "pdf"};
    return exts.contains(suffix);
}

void MediaPlaylist::normalize(MediaItem &item) {
    item.type = MediaItem::TypeFromExtension(item.path);
    if (item.type == MediaType::kPdf) {
        if (item.page_count <= 0) {
            QPdfDocument doc;
            if (doc.load(item.path) == QPdfDocument::Error::None) {
                item.page_count = doc.pageCount();
            } else {
                item.page_count = 1;
            }
        }
        item.duration = item.page_count * MediaItem::kSlideDuration;
    } else if (item.type == MediaType::kImage) {
        item.page_count = 1;
        item.duration = MediaItem::kSlideDuration;
    } else {
        item.page_count = 1;
        item.duration = 0.0f; // 视频时长由播放器提供
    }
}

void MediaPlaylist::addItem(const QString &filePath) {
    if (!QFileInfo::exists(filePath) || !isSupported(filePath))
        return;
    MediaItem item;
    item.path = filePath;
    normalize(item);
    media_item_.append(item);
    emit changed();
}

static bool parseHls(const QString &text, MediaItem &item) {
    const QUrl url(text.trimmed(), QUrl::StrictMode);
    if (!url.isValid() || url.host().isEmpty() || !url.userInfo().isEmpty() ||
        (url.scheme() != "http" && url.scheme() != "https") ||
        !url.path().endsWith(".m3u8", Qt::CaseInsensitive))
        return false;
    item.is_hls = true;
    item.type = MediaType::kVideo;
    item.path = url.toString(QUrl::FullyEncoded | QUrl::RemoveFragment);
    return true;
}

bool MediaPlaylist::addHls(const QString &url) {
    MediaItem item;
    if (!parseHls(url, item))
        return false;
    media_item_.append(item);
    emit changed();
    return true;
}

void MediaPlaylist::addItems(const QStringList &filePaths) {
    bool added = false;
    for (const QString &p : filePaths) {
        if (QFileInfo::exists(p) && isSupported(p)) {
            MediaItem item;
            item.path = p;
            normalize(item);
            media_item_.append(item);
            added = true;
        }
    }
    if (added)
        emit changed();
}

void MediaPlaylist::rebuildFromDirectory(const QString &dirPath) {
    QDir dir(dirPath);
    if (!dir.exists())
        return;
    QStringList filters;
    for (const QString &ext :
         QStringList{"*.mp4", "*.avi", "*.mov", "*.mkv", "*.flv", "*.wmv", "*.ts", "*.m4v", "*.webm", "*.jpg", "*.jpeg",
                     "*.png", "*.bmp", "*.gif", "*.webp", "*.tif", "*.tiff", "*.pdf"}) {
        filters << ext;
    }
    QFileInfoList entries = dir.entryInfoList(filters, QDir::Files, QDir::Name);
    media_item_.clear();
    for (const QFileInfo &fi : entries) {
        MediaItem item;
        item.path = fi.absoluteFilePath();
        normalize(item);
        media_item_.append(item);
    }
    emit changed();
}

void MediaPlaylist::removeAt(int index) {
    if (index < 0 || index >= media_item_.size())
        return;
    media_item_.removeAt(index);
    emit changed();
}

void MediaPlaylist::clear() {
    if (media_item_.isEmpty())
        return;
    media_item_.clear();
    emit changed();
}

bool MediaPlaylist::moveUp(int index) {
    if (index <= 0 || index >= media_item_.size())
        return false;
    media_item_.swapItemsAt(index, index - 1);
    emit changed();
    return true;
}

bool MediaPlaylist::moveDown(int index) {
    if (index < 0 || index >= media_item_.size() - 1)
        return false;
    media_item_.swapItemsAt(index, index + 1);
    emit changed();
    return true;
}

bool MediaPlaylist::saveToXml(const QString &filePath) const {
    QFile file(filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    QXmlStreamWriter writer(&file);
    writer.setAutoFormatting(true);
    writer.writeStartDocument();
    writer.writeStartElement("Playlist");
    for (const MediaItem &item : media_item_) {
        // 查询参数可能含有临时签名，只在当前会话使用这类地址。
        if (item.is_hls && QUrl(item.path).hasQuery())
            continue;
        writer.writeStartElement("Item");
        if (item.is_hls)
            writer.writeAttribute("source", "hls");
        writer.writeAttribute("type", QString::number(static_cast<int>(item.type)));
        writer.writeAttribute("path", item.path);
        writer.writeAttribute("pages", QString::number(item.page_count));
        writer.writeEndElement();
    }
    writer.writeEndElement();
    writer.writeEndDocument();
    return true;
}

bool MediaPlaylist::loadFromXml(const QString &filePath) {
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    QXmlStreamReader reader(&file);
    QVector<MediaItem> loaded;
    while (!reader.atEnd()) {
        reader.readNext();
        if (reader.isStartElement() && reader.name() == QStringLiteral("Item")) {
            const auto attrs = reader.attributes();
            MediaItem item;
            item.type = static_cast<MediaType>(attrs.value("type").toInt());
            item.path = attrs.value("path").toString();
            item.page_count = attrs.value("pages").toInt();
            if (attrs.value("source") == QStringLiteral("hls")) {
                if (parseHls(item.path, item))
                    loaded.append(item);
            } else if (QFileInfo::exists(item.path) && isSupported(item.path)) {
                normalize(item);
                loaded.append(item);
            }
        }
    }
    if (reader.hasError())
        return false;
    media_item_ = loaded;
    emit changed();
    return true;
}

QStringList MediaPlaylist::missingPaths() const {
    QStringList missing;
    for (const MediaItem &item : media_item_) {
        if (!item.is_hls && !QFileInfo::exists(item.path))
            missing << item.path;
    }
    return missing;
}

} // namespace AV
