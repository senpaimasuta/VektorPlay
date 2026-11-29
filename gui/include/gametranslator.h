// VektorPlay: live in-game translation to Turkish for the capture card view.
//
//  Text:   video frame -> (only when the picture changed) OCR -> lines grouped into blocks
//          -> translation (cached) -> overlay boxes placed over the original text
//  Speech: capture card audio -> 16 kHz mono -> VAD + Whisper -> translation -> subtitle
//
// Translation engines: offline (OPUS-MT via CTranslate2, default), Claude (Anthropic API) or any
// OpenAI-compatible chat API (OpenAI, OpenRouter, a local LM Studio / Ollama server ...).
#pragma once

#include <QObject>
#include <QPointer>
#include <QHash>
#include <QImage>
#include <QTimer>
#include <QElapsedTimer>
#include <QVariantList>
#include <QVideoFrame>
#include <QAudioFormat>
#include <QNetworkAccessManager>
#include <memory>

#include "vp_ocr.h"

class QVideoSink;
class QNetworkReply;
class QFile;
class AudioPassthrough;

namespace vp { class OfflineTranslator; class SpeechWorker; }

class GameTranslator : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY enabledChanged)
    Q_PROPERTY(bool textEnabled READ textEnabled WRITE setTextEnabled NOTIFY settingsChanged)
    Q_PROPERTY(bool speechEnabled READ speechEnabled WRITE setSpeechEnabled NOTIFY settingsChanged)
    Q_PROPERTY(int engine READ engine WRITE setEngine NOTIFY settingsChanged) // 0 offline, 1 Claude, 2 OpenAI-compatible
    Q_PROPERTY(QString apiKey READ apiKey WRITE setApiKey NOTIFY settingsChanged)
    Q_PROPERTY(QString apiModel READ apiModel WRITE setApiModel NOTIFY settingsChanged)
    Q_PROPERTY(QString apiBaseUrl READ apiBaseUrl WRITE setApiBaseUrl NOTIFY settingsChanged)
    Q_PROPERTY(QString gameName READ gameName WRITE setGameName NOTIFY settingsChanged)
    Q_PROPERTY(int scanIntervalMs READ scanIntervalMs WRITE setScanIntervalMs NOTIFY settingsChanged)
    Q_PROPERTY(QObject *videoSink READ videoSink WRITE setVideoSink NOTIFY videoSinkChanged)
    Q_PROPERTY(QObject *audioSource READ audioSource WRITE setAudioSource NOTIFY audioSourceChanged)

    Q_PROPERTY(QVariantList blocks READ blocks NOTIFY blocksChanged)
    Q_PROPERTY(QString subtitle READ subtitle NOTIFY subtitleChanged)
    Q_PROPERTY(QString subtitleSource READ subtitleSource NOTIFY subtitleChanged)
    Q_PROPERTY(bool listening READ listening NOTIFY subtitleChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(QString errorString READ errorString NOTIFY statusChanged)
    Q_PROPERTY(int lastLatencyMs READ lastLatencyMs NOTIFY statusChanged)

    Q_PROPERTY(bool ocrAvailable READ ocrAvailable NOTIFY componentsChanged)
    Q_PROPERTY(bool ocrEnglish READ ocrEnglish NOTIFY componentsChanged)
    Q_PROPERTY(QString ocrInfo READ ocrInfoText NOTIFY componentsChanged)
    Q_PROPERTY(bool offlineCompiled READ offlineCompiled CONSTANT)
    Q_PROPERTY(bool speechCompiled READ speechCompiled CONSTANT)
    Q_PROPERTY(bool textModelReady READ textModelReady NOTIFY componentsChanged)
    Q_PROPERTY(bool speechModelReady READ speechModelReady NOTIFY componentsChanged)
    Q_PROPERTY(QString speechDevice READ speechDevice NOTIFY componentsChanged)
    Q_PROPERTY(bool downloading READ downloading NOTIFY downloadChanged)
    Q_PROPERTY(qreal downloadProgress READ downloadProgress NOTIFY downloadChanged)
    Q_PROPERTY(QString downloadText READ downloadText NOTIFY downloadChanged)

public:
    explicit GameTranslator(QObject *parent = nullptr);
    ~GameTranslator() override;

    bool enabled() const { return is_enabled; }
    void setEnabled(bool on);
    bool textEnabled() const { return text_on; }
    void setTextEnabled(bool on);
    bool speechEnabled() const { return speech_on; }
    void setSpeechEnabled(bool on);
    int engine() const { return engine_id; }
    void setEngine(int e);
    QString apiKey() const { return api_key; }
    void setApiKey(const QString &k);
    QString apiModel() const { return api_model; }
    void setApiModel(const QString &m);
    QString apiBaseUrl() const { return api_base; }
    void setApiBaseUrl(const QString &u);
    QString gameName() const { return game_name; }
    void setGameName(const QString &g);
    int scanIntervalMs() const { return scan_ms; }
    void setScanIntervalMs(int ms);
    QObject *videoSink() const;
    void setVideoSink(QObject *sink);
    QObject *audioSource() const;
    void setAudioSource(QObject *src);

    QVariantList blocks() const { return block_list; }
    QString subtitle() const { return sub_text; }
    QString subtitleSource() const { return sub_source; }
    bool listening() const { return is_listening; }
    QString status() const { return status_text; }
    QString errorString() const { return error_text; }
    int lastLatencyMs() const { return latency_ms; }

    bool ocrAvailable() const { return ocr.available; }
    bool ocrEnglish() const { return ocr.english; }
    QString ocrInfoText() const;
    bool offlineCompiled() const;
    bool speechCompiled() const;
    bool textModelReady() const;
    bool speechModelReady() const;
    QString speechDevice() const { return speech_device; }
    bool downloading() const { return dl_reply != nullptr || !dl_queue.isEmpty(); }
    qreal downloadProgress() const;
    QString downloadText() const { return dl_text; }

    Q_INVOKABLE void downloadModels(bool text, bool speech);
    Q_INVOKABLE void cancelDownload();
    Q_INVOKABLE void clearCache();
    Q_INVOKABLE void installEnglishOcr();
    Q_INVOKABLE void refreshComponents();
    Q_INVOKABLE QString modelsFolder() const;
    // Debug / testing: translate an image file as if it was a video frame.
    Q_INVOKABLE void processImageFile(const QString &path);

signals:
    void enabledChanged();
    void settingsChanged();
    void videoSinkChanged();
    void audioSourceChanged();
    void blocksChanged();
    void subtitleChanged();
    void statusChanged();
    void componentsChanged();
    void downloadChanged();

private:
    struct Block {
        QRectF rect;        // normalized 0..1
        QString source;
        QString key;        // normalized source used for the cache
        qreal line_h = 0;   // normalized height of one text line
        bool upper = false;
    };
    struct DownloadItem { QString url; QString path; qint64 expected = 0; };

    void loadSettings();
    void saveSettings();
    void updateRunning();
    void onFrame(const QVideoFrame &frame);
    void scan();
    void startOcr(const QImage &img);
    void onOcrDone(const QVector<vp::OcrLine> &lines, QSize size, const QString &error);
    QVector<Block> groupBlocks(const QVector<vp::OcrLine> &lines, QSize size) const;
    void requestTranslations(const QStringList &keys, bool speech);
    void translateOffline(const QStringList &keys, bool speech);
    void translateOnline(const QStringList &keys, bool speech);
    void onTranslated(const QStringList &keys, const QStringList &results, bool speech, const QString &error);
    void rebuildBlocks();
    void ensureOfflineModel();
    void startSpeech();
    void stopSpeech();
    void onAudio(const QByteArray &data, const QAudioFormat &format);
    void onTranscribed(const QString &text, const QString &language);
    void showSubtitle(const QString &text, const QString &source);
    void setStatus(const QString &s);
    void setError(const QString &e);
    void startNextDownload();
    static QString normalizeKey(const QString &s, bool *upper);
    static bool looksTranslatable(const QString &s);

    // settings
    bool is_enabled = false;
    bool text_on = true;
    bool speech_on = true;
    int engine_id = 0;
    QString api_key, api_model, api_base, game_name;
    int scan_ms = 700;

    QPointer<QVideoSink> sink;
    QPointer<AudioPassthrough> audio;
    QVideoFrame last_frame;
    QTimer scan_timer;
    bool ocr_busy = false;
    QImage last_thumb;      // thumbnail of the frame that was last sent to OCR
    QImage prev_thumb;      // thumbnail of the previous scan tick
    int unstable_ticks = 0;
    QElapsedTimer since_ocr;
    QElapsedTimer scan_clock;
    vp::OcrInfo ocr;

    QVector<Block> current;
    QVariantList block_list;
    QHash<QString, QString> cache;
    QStringList queued_text, queued_speech;
    bool text_inflight = false, speech_inflight = false;

    std::unique_ptr<vp::OfflineTranslator> offline;
    bool offline_loading = false;
    bool offline_failed = false;

    vp::SpeechWorker *speech = nullptr;
    QString speech_device;
    bool speech_loaded = false;
    double resample_pos = 0.0;
    QString sub_text, sub_source;
    bool is_listening = false;
    QTimer sub_timer;
    QStringList pending_speech_order;

    QString status_text, error_text;
    int latency_ms = 0;

    QNetworkAccessManager net;
    QList<DownloadItem> dl_queue;
    QNetworkReply *dl_reply = nullptr;
    QFile *dl_file = nullptr;
    qint64 dl_total = 0, dl_done_bytes = 0, dl_current = 0;
    QString dl_text;
};
