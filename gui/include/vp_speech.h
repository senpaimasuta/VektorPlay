// VektorPlay: live speech recognition (whisper.cpp + Silero VAD) for in-game dialogue subtitles.
// Audio is fed as 16 kHz mono float. Speech segments are detected with the VAD model and each
// finished segment is transcribed; non-English speech is translated to English by Whisper so the
// same English -> Turkish step can be used afterwards.
#pragma once

#include <QThread>
#include <QMutex>
#include <QWaitCondition>
#include <QString>
#include <vector>
#include <atomic>

namespace vp {

class SpeechWorker : public QThread
{
    Q_OBJECT
public:
    explicit SpeechWorker(QObject *parent = nullptr);
    ~SpeechWorker() override;

    static bool compiledIn();
    void startWorker(const QString &whisper_model, const QString &vad_model, bool use_gpu);
    void stopWorker();
    void pushAudio(const float *samples, int count); // 16 kHz mono, any thread

signals:
    void loaded(bool ok, const QString &info);
    void speechStarted();
    void transcribed(const QString &text, const QString &language);

protected:
    void run() override;

private:
    QString model_path, vad_path;
    bool gpu = true;
    std::atomic<bool> stopping { false };
    QMutex mutex;
    QWaitCondition cond;
    std::vector<float> pending;
};

}
