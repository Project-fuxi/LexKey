#pragma once

#include <QByteArray>
#include <QMap>
#include <QImage>
#include <QString>
#include <QStringList>

class QMimeData;

// Bounded in-memory snapshot of the current clipboard formats.
// It is local-only and intentionally refuses snapshots larger than the configured cap.
class ClipboardSnapshot {
  public:
    static constexpr qsizetype kDefaultMaxBytes = 16 * 1024 * 1024;

    ClipboardSnapshot() = default;
    ~ClipboardSnapshot();

    ClipboardSnapshot(const ClipboardSnapshot &) = delete;
    ClipboardSnapshot &operator=(const ClipboardSnapshot &) = delete;

    bool capture(const QMimeData *source, qsizetype maxBytes = kDefaultMaxBytes);
    QMimeData *createMimeData() const;
    void clear();

    bool isValid() const { return valid_; }
    qsizetype byteSize() const { return byteSize_; }
    QStringList formats() const { return formatOrder_; }

  private:
    QMap<QString, QByteArray> data_;
    QImage image_;
    QStringList formatOrder_;
    qsizetype byteSize_ = 0;
    bool valid_ = false;
};
