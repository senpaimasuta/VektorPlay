// VektorPlay: sits between the capture card and the preview. Passes frames straight through, or runs
// them through NVIDIA RTX Video Super Resolution (vp_vsr.h) on a worker thread.
//
// Modes: 0 off, 1 RTX VSR (upscale to the preview / screen size), 2 Smart SR (scale the picture
// down first, then rebuild it with RTX VSR: removes capture-card compression and sharpens detail
// even when the screen has the same resolution as the source).
#pragma once

#include <QObject>
#include <QPointer>
#include <QVideoFrame>
#include <QSize>
#include <QMutex>
#include <QWaitCondition>
#include <QThread>
#include <atomic>
#include <memory>

class QVideoSink;

class VideoEnhancer : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QObject *inputSink READ inputSink CONSTANT)
    Q_PROPERTY(QObject *outputSink READ outputSink WRITE setOutputSink NOTIFY outputSinkChanged)
    Q_PROPERTY(int mode READ mode WRITE setMode NOTIFY settingsChanged)
    Q_PROPERTY(qreal smartScale READ smartScale WRITE setSmartScale NOTIFY settingsChanged)
    Q_PROPERTY(QSize targetSize READ targetSize WRITE setTargetSize NOTIFY settingsChanged)  // preview size in device pixels
    Q_PROPERTY(bool compare READ compare WRITE setCompare NOTIFY settingsChanged)
    Q_PROPERTY(bool available READ available NOTIFY statusChanged)    // Windows + D3D11 video processor
    Q_PROPERTY(bool nvidia READ nvidia NOTIFY statusChanged)
    Q_PROPERTY(bool active READ active NOTIFY statusChanged)          // frames are currently processed by VSR
    Q_PROPERTY(bool vsrAccepted READ vsrAccepted NOTIFY statusChanged) // driver accepted the RTX VSR extension
    Q_PROPERTY(QString adapter READ adapter NOTIFY statusChanged)
    Q_PROPERTY(QString errorString READ errorString NOTIFY statusChanged)
    Q_PROPERTY(QSize sourceSize READ sourceSize NOTIFY statusChanged)
    Q_PROPERTY(QSize innerSize READ innerSize NOTIFY statusChanged)
    Q_PROPERTY(QSize outputSize READ outputSize NOTIFY statusChanged)
    Q_PROPERTY(qreal processMs READ processMs NOTIFY statusChanged)

public:
    explicit VideoEnhancer(QObject *parent = nullptr);
    ~VideoEnhancer() override;

    QObject *inputSink() const;
    QObject *outputSink() const;
    void setOutputSink(QObject *sink);
    int mode() const { return m_mode; }
    void setMode(int m);
    qreal smartScale() const { return m_smart_scale; }
    void setSmartScale(qreal s);
    QSize targetSize() const { return m_target; }
    void setTargetSize(const QSize &s);
    bool compare() const { return m_compare; }
    void setCompare(bool on);

    bool available() const { return m_available; }
    bool nvidia() const { return m_nvidia; }
    bool active() const { return m_active; }
    bool vsrAccepted() const { return m_accepted; }
    QString adapter() const { return m_adapter; }
    QString errorString() const { return m_error; }
    QSize sourceSize() const { return m_source; }
    QSize innerSize() const { return m_inner; }
    QSize outputSize() const { return m_output; }
    qreal processMs() const { return m_process_ms; }

signals:
    void outputSinkChanged();
    void settingsChanged();
    void statusChanged();

private:
    class Worker;
    void onFrame(const QVideoFrame &frame);    // capture thread
    void deliver(const QVideoFrame &frame);    // any thread
    void publishStatus();

    QVideoSink *in_sink = nullptr;
    QPointer<QVideoSink> out_sink;
    QMutex sink_mutex;

    std::atomic<int> m_mode { 0 };
    std::atomic<double> m_smart_scale { 2.0 / 3.0 };
    std::atomic<bool> m_compare { false };
    QSize m_target;
    QMutex target_mutex;

    Worker *worker = nullptr;

    // status (GUI thread copies)
    bool m_available = false, m_nvidia = false, m_active = false, m_accepted = false;
    QString m_adapter, m_error;
    QSize m_source, m_inner, m_output;
    qreal m_process_ms = 0;
};
