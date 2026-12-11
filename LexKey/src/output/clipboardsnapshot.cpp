#include "output/clipboardsnapshot.h"

#include <QMimeData>
#include <QVariant>

#include <utility>

ClipboardSnapshot::~ClipboardSnapshot() {
    clear();
}

bool ClipboardSnapshot::capture(const QMimeData *source, qsizetype maxBytes) {
    clear();
    if (!source || maxBytes < 0) return false;

    QMap<QString, QByteArray> captured;
    qsizetype total = 0;
    const QStringList offeredFormats = source->formats();

    QImage capturedImage;
    if (source->hasImage()) {
        capturedImage = qvariant_cast<QImage>(source->imageData()).copy();
        if (capturedImage.isNull()) return false;
        const qsizetype imageBytes = capturedImage.sizeInBytes();
        if (imageBytes > maxBytes) return false;
        total += imageBytes;
    }
    for (const QString &format : offeredFormats) {
        if (format == QStringLiteral("application/x-qt-image")) continue;
        QByteArray payload = source->data(format);
        if (payload.size() > maxBytes - total) {
            for (auto it = captured.begin(); it != captured.end(); ++it) {
                it.value().fill(char(0));
                it.value().clear();
            }
            payload.fill(char(0));
            payload.clear();
            return false;
        }
        total += payload.size();
        captured.insert(format, std::move(payload));
    }

    formatOrder_ = offeredFormats;
    data_ = std::move(captured);
    image_ = std::move(capturedImage);
    byteSize_ = total;
    valid_ = true;
    return true;
}

QMimeData *ClipboardSnapshot::createMimeData() const {
    if (!valid_) return nullptr;

    auto *copy = new QMimeData();
    for (const QString &format : formatOrder_) {
        if (format == QStringLiteral("application/x-qt-image")) {
            if (!image_.isNull()) copy->setImageData(image_);
        } else {
            copy->setData(format, data_.value(format));
        }
    }
    return copy;
}

void ClipboardSnapshot::clear() {
    for (auto it = data_.begin(); it != data_.end(); ++it) {
        it.value().fill(char(0));
        it.value().clear();
    }
    data_.clear();
    image_ = QImage();
    formatOrder_.clear();
    byteSize_ = 0;
    valid_ = false;
}
