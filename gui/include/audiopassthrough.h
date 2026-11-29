// VektorPlay: low-latency audio monitoring for capture cards.
//
// Qt's built-in CaptureSession audio monitoring uses large buffers and does not compensate
// for the clock difference between the capture card and the output device, so the sound
// slowly drifts away from the picture. This class reads the card's audio input and plays it
// on the default output with a small, constant latency:
//  - tiny input / output buffers (~10 ms / ~30 ms)
//  - a FIFO that is kept at "delayMs" (user adjustable lip-sync offset); if the card runs
//    faster than the speakers, a few samples are skipped so latency never builds up.
#pragma once

#include <QObject>
#include <QAudioDevice>
#include <QAudioFormat>
#include <QByteArray>
#include <QTimer>
#include <QElapsedTimer>

class QAudioSource;
class QAudioSink;
class QIODevice;

class AudioPassthrough : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QAudioDevice device READ device WRITE setDevice NOTIFY deviceChanged)
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)
    Q_PROPERTY(qreal volume READ volume WRITE setVolume NOTIFY volumeChanged)
    Q_PROPERTY(int delayMs READ delayMs WRITE setDelayMs NOTIFY delayMsChanged)
    Q_PROPERTY(int latencyMs READ latencyMs NOTIFY statsChanged)
    Q_PROPERTY(bool running READ running NOTIFY statsChanged)
    Q_PROPERTY(QString errorString READ errorString NOTIFY statsChanged)

public:
    explicit AudioPassthrough(QObject *parent = nullptr);
    ~AudioPassthrough() override;

    QAudioDevice device() const { return in_device; }
    void setDevice(const QAudioDevice &device);
    bool active() const { return is_active; }
    void setActive(bool active);
    qreal volume() const { return vol; }
    void setVolume(qreal volume);
    int delayMs() const { return delay_ms; }
    void setDelayMs(int ms);
    int latencyMs() const { return latency_ms; }
    bool running() const { return sink != nullptr; }
    QString errorString() const { return error; }

signals:
    void deviceChanged();
    void activeChanged();
    void volumeChanged();
    void delayMsChanged();
    void statsChanged();
    // raw capture card audio (used by the in-game translator for speech recognition)
    void audioCaptured(const QByteArray &data, const QAudioFormat &format);

private:
    void restart();
    void stop();
    void onInput();
    void pump();
    qsizetype bytesFor(int ms) const;
    void updateStats();

    QAudioDevice in_device;
    bool is_active = false;
    qreal vol = 1.0;
    int delay_ms = 0;
    int latency_ms = 0;
    QString error;

    QAudioFormat format;
    QAudioSource *source = nullptr;
    QAudioSink *sink = nullptr;
    QIODevice *in_io = nullptr;
    QIODevice *out_io = nullptr;
    QByteArray fifo;
    QTimer pump_timer;
    QElapsedTimer stats_timer;
};
