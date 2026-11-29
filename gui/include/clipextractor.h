// VektorPlay: cut clips out of the capture card's rolling recording without re-encoding.
//
// The capture view records continuously into short Matroska files (readable while they are
// still being written). Saving an "instant replay" or a manual clip copies the wanted time
// range - starting at the previous key frame - into an MP4 file with libavformat (stream
// copy: no quality loss, takes about a second).
#pragma once

#include <QObject>
#include <QVariantList>

class ClipExtractor : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)

public:
    explicit ClipExtractor(QObject *parent = nullptr);

    bool busy() const { return is_busy; }

    // segments: list of { path: string, fromMs: number, toMs: number (-1 = until end) },
    // concatenated in order. Runs in a background thread; emits finished().
    Q_INVOKABLE void extract(const QVariantList &segments, const QString &outPath);

    // Blocking variant (used by tests); returns an empty string on success, else the error.
    static QString extractBlocking(const QVariantList &segments, const QString &outPath);

    // Helpers for the rolling recording's temporary files.
    Q_INVOKABLE QString tempDir() const;           // created if missing
    Q_INVOKABLE void removeFile(const QString &path) const;
    Q_INVOKABLE void clearTempDir() const;
    Q_INVOKABLE QString localPath(const QUrl &url) const;
    Q_INVOKABLE void showInFolder(const QString &path) const;

signals:
    void busyChanged();
    void finished(bool ok, const QString &outPath, const QString &error);

private:
    bool is_busy = false;
};
