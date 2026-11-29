// VektorPlay: capture card engine based on DirectShow + FFmpeg (Windows). Delivers the card's native
// modes (MJPEG decoded by FFmpeg, YUY2 / NV12 as they are) to a QVideoSink with "latest frame wins"
// semantics, and to a QVideoFrameInput so the Qt recorder keeps working.
#pragma once

#include <QObject>
#include <QPointer>
#include <QSize>
#include <QVariantList>
#include <QVariantMap>
#include <QVideoFrame>
#include <QVideoFrameInput>
#include <QMutex>
#include <QThread>
#include <atomic>
#include <memory>

class QVideoSink;

class DShowCapture : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool available READ available CONSTANT)
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY settingsChanged)
    Q_PROPERTY(QString deviceId READ deviceId WRITE setDeviceId NOTIFY settingsChanged)
    Q_PROPERTY(QString deviceName READ deviceName WRITE setDeviceName NOTIFY settingsChanged)
    Q_PROPERTY(QString modeKey READ modeKey WRITE setModeKey NOTIFY settingsChanged)        // "auto" or a key from modes
    Q_PROPERTY(QSize screenSize READ screenSize WRITE setScreenSize NOTIFY settingsChanged)
    Q_PROPERTY(QObject *outputSink READ outputSink WRITE setOutputSink NOTIFY settingsChanged)
    Q_PROPERTY(QVideoFrameInput *frameInput READ frameInput CONSTANT)

    Q_PROPERTY(bool active READ active NOTIFY statusChanged)              // frames are arriving
    Q_PROPERTY(bool opening READ opening NOTIFY statusChanged)
    Q_PROPERTY(QString errorString READ errorString NOTIFY statusChanged)
    Q_PROPERTY(QVariantList modes READ modes NOTIFY modesChanged)         // [{key, label, width, height, fps, format}]
    Q_PROPERTY(QVariantMap currentMode READ currentMode NOTIFY statusChanged)
    Q_PROPERTY(QString autoKey READ autoKey NOTIFY modesChanged)
    Q_PROPERTY(qreal deviceFps READ deviceFps NOTIFY statusChanged)       // samples per second from the driver
    Q_PROPERTY(qreal decodeMs READ decodeMs NOTIFY statusChanged)

public:
    explicit DShowCapture(QObject *parent = nullptr);
    ~DShowCapture() override;

    bool available() const;
    bool enabled() const { return m_enabled; }
    void setEnabled(bool on);
    QString deviceId() const { return m_device_id; }
    void setDeviceId(const QString &id);
    QString deviceName() const { return m_device_name; }
    void setDeviceName(const QString &name);
    QString modeKey() const { return m_mode_key; }
    void setModeKey(const QString &key);
    QSize screenSize() const { return m_screen; }
    void setScreenSize(const QSize &s);
    QObject *outputSink() const;
    void setOutputSink(QObject *sink);
    QVideoFrameInput *frameInput() const { return m_frame_input; }

    bool active() const { return m_active; }
    bool opening() const { return m_opening; }
    QString errorString() const { return m_error; }
    QVariantList modes() const { return m_modes; }
    QVariantMap currentMode() const { return m_current; }
    QString autoKey() const { return m_auto_key; }
    qreal deviceFps() const { return m_device_fps; }
    qreal decodeMs() const { return m_decode_ms; }

    Q_INVOKABLE bool saveSnapshot(const QString &path);

signals:
    void settingsChanged();
    void statusChanged();
    void modesChanged();

private:
    class Engine;
    void scheduleRestart();
    void restart();
    void stopEngine();
    void publish();
    void deliver(const QVideoFrame &frame);   // decoder thread

    bool m_enabled = false;
    QString m_device_id, m_device_name, m_mode_key = QStringLiteral("auto");
    QSize m_screen;
    QPointer<QVideoSink> out_sink;
    QMutex sink_mutex;
    QVideoFrameInput *m_frame_input = nullptr;
    bool restart_pending = false;

    Engine *engine = nullptr;

    bool m_active = false, m_opening = false;
    QString m_error, m_auto_key;
    QVariantList m_modes;
    QVariantMap m_current;
    qreal m_device_fps = 0, m_decode_ms = 0;

    QMutex last_mutex;
    QVideoFrame last_frame;
};
