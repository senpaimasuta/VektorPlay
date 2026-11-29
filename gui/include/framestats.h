// VektorPlay: live frame statistics for the capture card studio view
// (input frame rate, frame time history, jitter, dropped frames, render rate of the window).
#pragma once

#include <QObject>
#include <QPointer>
#include <QMutex>
#include <QElapsedTimer>
#include <QTimer>
#include <QVariantList>
#include <QSize>
#include <deque>
#include <atomic>

class QVideoSink;
class QVideoFrame;
class QQuickWindow;

class FrameStats : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QObject *videoSink READ videoSink WRITE setVideoSink NOTIFY videoSinkChanged)
    Q_PROPERTY(QObject *window READ window WRITE setWindow NOTIFY windowChanged)
    Q_PROPERTY(bool running READ running WRITE setRunning NOTIFY runningChanged)
    Q_PROPERTY(qreal fps READ fps NOTIFY updated)
    Q_PROPERTY(qreal renderFps READ renderFps NOTIFY updated)
    Q_PROPERTY(qreal frameTimeMs READ frameTimeMs NOTIFY updated)
    Q_PROPERTY(qreal jitterMs READ jitterMs NOTIFY updated)
    Q_PROPERTY(int droppedFrames READ droppedFrames NOTIFY updated)   // in the last 10 s
    Q_PROPERTY(QSize resolution READ resolution NOTIFY updated)
    Q_PROPERTY(QString pixelFormat READ pixelFormat NOTIFY updated)
    Q_PROPERTY(QVariantList history READ history NOTIFY updated)      // frame intervals in ms, oldest first

public:
    explicit FrameStats(QObject *parent = nullptr);

    QObject *videoSink() const;
    void setVideoSink(QObject *sink);
    QObject *window() const;
    void setWindow(QObject *w);
    bool running() const { return is_running; }
    void setRunning(bool on);

    qreal fps() const { return m_fps; }
    qreal renderFps() const { return m_render_fps; }
    qreal frameTimeMs() const { return m_frame_ms; }
    qreal jitterMs() const { return m_jitter; }
    int droppedFrames() const { return m_dropped; }
    QSize resolution() const { return m_size; }
    QString pixelFormat() const { return m_format; }
    QVariantList history() const { return m_history; }

signals:
    void videoSinkChanged();
    void windowChanged();
    void runningChanged();
    void updated();

private:
    void onFrame(const QVideoFrame &frame);   // called on the video thread
    void publish();

    QPointer<QVideoSink> sink;
    QPointer<QQuickWindow> win;
    bool is_running = true;
    QTimer timer;

    QMutex mutex;
    QElapsedTimer clock;
    std::deque<qint64> stamps_us;      // arrival time of recent frames
    QSize last_size;
    int last_format = -1;
    std::atomic<int> swaps { 0 };
    QElapsedTimer swap_clock;

    qreal m_fps = 0, m_render_fps = 0, m_frame_ms = 0, m_jitter = 0;
    int m_dropped = 0;
    QSize m_size;
    QString m_format;
    QVariantList m_history;
};
