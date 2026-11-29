// VektorPlay: live in-game translation to Turkish (see gametranslator.h).
#include "gametranslator.h"
#include "audiopassthrough.h"
#include "vp_mt.h"
#include "vp_speech.h"

#include <QCoreApplication>
#include <QVideoSink>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QStandardPaths>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QRegularExpression>
#include <QtConcurrent/QtConcurrentRun>
#include <QDebug>
#include <algorithm>
#include <cmath>

static const char *kModelsRelease = "https://api.github.com/repos/senpaimasuta/VektorPlay/releases/tags/models-1";
static const char *kWhisperFile = "ggml-small-q5_1.bin";
static const char *kVadFile = "ggml-silero-v6.2.0.bin";
static const QStringList kTextModelFiles = { "model.bin", "config.json", "shared_vocabulary.json", "source.spm", "target.spm" };
static constexpr int kMaxBatch = 24;
static const bool kDebug = qEnvironmentVariableIsSet("VP_TRANSLATOR_DEBUG");

GameTranslator::GameTranslator(QObject *parent)
    : QObject(parent)
{
    loadSettings();
    scan_timer.setInterval(scan_ms);
    connect(&scan_timer, &QTimer::timeout, this, &GameTranslator::scan);
    sub_timer.setSingleShot(true);
    connect(&sub_timer, &QTimer::timeout, this, [this] {
        sub_text.clear();
        sub_source.clear();
        emit subtitleChanged();
    });
    refreshComponents();
}

GameTranslator::~GameTranslator()
{
    stopSpeech();
    cancelDownload();
}

// ---------------------------------------------------------------- settings

void GameTranslator::loadSettings()
{
    QSettings s;
    s.beginGroup(QStringLiteral("translator"));
    text_on = s.value(QStringLiteral("text"), true).toBool();
    speech_on = s.value(QStringLiteral("speech"), true).toBool();
    engine_id = s.value(QStringLiteral("engine"), 0).toInt();
    api_key = s.value(QStringLiteral("apiKey")).toString();
    api_model = s.value(QStringLiteral("apiModel")).toString();
    api_base = s.value(QStringLiteral("apiBaseUrl")).toString();
    game_name = s.value(QStringLiteral("gameName")).toString();
    scan_ms = std::clamp(s.value(QStringLiteral("scanMs"), 700).toInt(), 300, 3000);
}

void GameTranslator::saveSettings()
{
    QSettings s;
    s.beginGroup(QStringLiteral("translator"));
    s.setValue(QStringLiteral("text"), text_on);
    s.setValue(QStringLiteral("speech"), speech_on);
    s.setValue(QStringLiteral("engine"), engine_id);
    s.setValue(QStringLiteral("apiKey"), api_key);
    s.setValue(QStringLiteral("apiModel"), api_model);
    s.setValue(QStringLiteral("apiBaseUrl"), api_base);
    s.setValue(QStringLiteral("gameName"), game_name);
    s.setValue(QStringLiteral("scanMs"), scan_ms);
}

void GameTranslator::setEnabled(bool on)
{
    if (is_enabled == on)
        return;
    is_enabled = on;
    emit enabledChanged();
    if (!on) {
        current.clear();
        rebuildBlocks();
        sub_text.clear();
        sub_source.clear();
        is_listening = false;
        emit subtitleChanged();
        setError(QString());
    }
    updateRunning();
}

void GameTranslator::setTextEnabled(bool on)
{
    if (text_on == on) return;
    text_on = on;
    saveSettings();
    emit settingsChanged();
    if (!on) { current.clear(); rebuildBlocks(); }
    updateRunning();
}

void GameTranslator::setSpeechEnabled(bool on)
{
    if (speech_on == on) return;
    speech_on = on;
    saveSettings();
    emit settingsChanged();
    updateRunning();
}

void GameTranslator::setEngine(int e)
{
    e = std::clamp(e, 0, 2);
    if (engine_id == e) return;
    engine_id = e;
    cache.clear();
    saveSettings();
    emit settingsChanged();
    setError(QString());
    if (is_enabled && engine_id == 0)
        ensureOfflineModel();
}

void GameTranslator::setApiKey(const QString &k)
{
    if (api_key == k.trimmed()) return;
    api_key = k.trimmed();
    saveSettings();
    emit settingsChanged();
}

void GameTranslator::setApiModel(const QString &m)
{
    if (api_model == m.trimmed()) return;
    api_model = m.trimmed();
    cache.clear();
    saveSettings();
    emit settingsChanged();
}

void GameTranslator::setApiBaseUrl(const QString &u)
{
    if (api_base == u.trimmed()) return;
    api_base = u.trimmed();
    saveSettings();
    emit settingsChanged();
}

void GameTranslator::setGameName(const QString &g)
{
    if (game_name == g.trimmed()) return;
    game_name = g.trimmed();
    if (engine_id != 0)
        cache.clear();
    saveSettings();
    emit settingsChanged();
}

void GameTranslator::setScanIntervalMs(int ms)
{
    ms = std::clamp(ms, 300, 3000);
    if (scan_ms == ms) return;
    scan_ms = ms;
    scan_timer.setInterval(ms);
    saveSettings();
    emit settingsChanged();
}

QObject *GameTranslator::videoSink() const { return sink.data(); }

void GameTranslator::setVideoSink(QObject *obj)
{
    auto *s = qobject_cast<QVideoSink *>(obj);
    if (sink == s) return;
    if (sink)
        disconnect(sink, nullptr, this, nullptr);
    sink = s;
    if (sink)
        connect(sink, &QVideoSink::videoFrameChanged, this, &GameTranslator::onFrame);
    emit videoSinkChanged();
}

QObject *GameTranslator::audioSource() const { return audio.data(); }

void GameTranslator::setAudioSource(QObject *obj)
{
    auto *a = qobject_cast<AudioPassthrough *>(obj);
    if (audio == a) return;
    if (audio)
        disconnect(audio, nullptr, this, nullptr);
    audio = a;
    if (audio)
        connect(audio, &AudioPassthrough::audioCaptured, this, &GameTranslator::onAudio);
    emit audioSourceChanged();
}

// ---------------------------------------------------------------- components / models

static QString modelsDir()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + QStringLiteral("/models");
}

QString GameTranslator::modelsFolder() const { return QDir::toNativeSeparators(modelsDir()); }

bool GameTranslator::offlineCompiled() const { return vp::OfflineTranslator::compiledIn(); }
bool GameTranslator::speechCompiled() const { return vp::SpeechWorker::compiledIn(); }

bool GameTranslator::textModelReady() const
{
    for (const QString &f : kTextModelFiles)
        if (!QFileInfo::exists(modelsDir() + QStringLiteral("/en-tr/") + f))
            return false;
    return true;
}

bool GameTranslator::speechModelReady() const
{
    return QFileInfo::exists(modelsDir() + QStringLiteral("/whisper/") + QLatin1String(kWhisperFile))
        && QFileInfo::exists(modelsDir() + QStringLiteral("/whisper/") + QLatin1String(kVadFile));
}

QString GameTranslator::ocrInfoText() const
{
    if (!ocr.available)
        return ocr.error;
    return ocr.engine + (ocr.language.isEmpty() ? QString() : QStringLiteral(" (") + ocr.language + QStringLiteral(")"));
}

void GameTranslator::refreshComponents()
{
    QPointer<GameTranslator> self(this);
    (void)QtConcurrent::run([self] {
        const vp::OcrInfo info = vp::ocrInfo();
        QMetaObject::invokeMethod(qApp, [self, info] {
            if (!self) return;
            self->ocr = info;
            emit self->componentsChanged();
        }, Qt::QueuedConnection);
    });
    emit componentsChanged();
}

void GameTranslator::installEnglishOcr()
{
    if (vp::installEnglishOcr())
        setStatus(tr("Installing English text recognition... This can take a few minutes; restart the translator afterwards."));
    else
        setError(tr("Could not start the installation of English text recognition."));
}

void GameTranslator::clearCache()
{
    cache.clear();
    current.clear();
    last_thumb = QImage();
    rebuildBlocks();
}

qreal GameTranslator::downloadProgress() const
{
    if (dl_total <= 0)
        return 0.0;
    return std::clamp(qreal(dl_done_bytes + dl_current) / qreal(dl_total), 0.0, 1.0);
}

void GameTranslator::downloadModels(bool text, bool speech_models)
{
    if (downloading())
        return;
    dl_text = tr("Preparing download...");
    dl_total = dl_done_bytes = dl_current = 0;
    QNetworkRequest req(QUrl(QString::fromLatin1(kModelsRelease)));
    req.setRawHeader("Accept", "application/vnd.github+json");
    req.setTransferTimeout(20000);
    QNetworkReply *reply = net.get(req);
    dl_reply = reply;
    emit downloadChanged();
    connect(reply, &QNetworkReply::finished, this, [this, reply, text, speech_models] {
        reply->deleteLater();
        dl_reply = nullptr;
        if (reply->error() != QNetworkReply::NoError) {
            dl_text = tr("Download failed: %1").arg(reply->errorString());
            emit downloadChanged();
            return;
        }
        const QJsonArray assets = QJsonDocument::fromJson(reply->readAll()).object().value(QStringLiteral("assets")).toArray();
        const QString base = modelsDir();
        for (const QJsonValue &v : assets) {
            const QJsonObject a = v.toObject();
            const QString name = a.value(QStringLiteral("name")).toString();
            const qint64 size = qint64(a.value(QStringLiteral("size")).toDouble());
            QString path;
            if (text && name.startsWith(QLatin1String("en-tr-")) && kTextModelFiles.contains(name.mid(6)))
                path = base + QStringLiteral("/en-tr/") + name.mid(6);
            else if (speech_models && (name == QLatin1String(kWhisperFile) || name == QLatin1String(kVadFile)))
                path = base + QStringLiteral("/whisper/") + name;
            if (path.isEmpty())
                continue;
            if (QFileInfo(path).size() == size)
                continue;
            dl_queue.append({ a.value(QStringLiteral("browser_download_url")).toString(), path, size });
            dl_total += size;
        }
        if (dl_queue.isEmpty()) {
            dl_text = tr("The models are already downloaded.");
            refreshComponents();
            emit downloadChanged();
            updateRunning();
            return;
        }
        startNextDownload();
    });
}

void GameTranslator::startNextDownload()
{
    if (dl_queue.isEmpty()) {
        dl_text = tr("Download finished.");
        emit downloadChanged();
        refreshComponents();
        offline_failed = false;
        if (is_enabled && engine_id == 0)
            ensureOfflineModel();
        updateRunning();
        return;
    }
    const DownloadItem item = dl_queue.first();
    QDir().mkpath(QFileInfo(item.path).absolutePath());
    dl_file = new QFile(item.path + QStringLiteral(".part"), this);
    if (!dl_file->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        dl_text = tr("Cannot write to %1").arg(QDir::toNativeSeparators(item.path));
        delete dl_file;
        dl_file = nullptr;
        dl_queue.clear();
        emit downloadChanged();
        return;
    }
    dl_text = tr("Downloading %1...").arg(QFileInfo(item.path).fileName());
    dl_current = 0;
    QNetworkRequest req{QUrl(item.url)};
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(60000);
    QNetworkReply *reply = net.get(req);
    dl_reply = reply;
    connect(reply, &QNetworkReply::readyRead, this, [this, reply] {
        if (dl_file)
            dl_file->write(reply->readAll());
    });
    connect(reply, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64) {
        dl_current = received;
        emit downloadChanged();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, item] {
        reply->deleteLater();
        dl_reply = nullptr;
        if (!dl_file)
            return; // cancelled
        dl_file->write(reply->readAll());
        dl_file->close();
        const bool ok = reply->error() == QNetworkReply::NoError && (item.expected <= 0 || dl_file->size() == item.expected);
        if (!ok) {
            dl_file->remove();
            delete dl_file;
            dl_file = nullptr;
            dl_queue.clear();
            dl_text = tr("Download failed: %1").arg(reply->error() != QNetworkReply::NoError ? reply->errorString() : tr("incomplete file"));
            emit downloadChanged();
            return;
        }
        QFile::remove(item.path);
        dl_file->rename(item.path);
        delete dl_file;
        dl_file = nullptr;
        dl_done_bytes += item.expected;
        dl_current = 0;
        dl_queue.removeFirst();
        startNextDownload();
    });
    emit downloadChanged();
}

void GameTranslator::cancelDownload()
{
    dl_queue.clear();
    if (dl_file) {
        dl_file->close();
        dl_file->remove();
        delete dl_file;
        dl_file = nullptr;
    }
    if (dl_reply) {
        QNetworkReply *r = dl_reply;
        dl_reply = nullptr;
        r->abort();
    }
    dl_text.clear();
    emit downloadChanged();
}

void GameTranslator::ensureOfflineModel()
{
    if (offline && offline->isLoaded())
        return;
    if (offline_loading || offline_failed)
        return;
    if (!vp::OfflineTranslator::compiledIn()) {
        setError(tr("Offline translation is not available in this build. Choose Claude or OpenAI in the settings."));
        return;
    }
    if (!textModelReady()) {
        setError(tr("Download the translation model in the settings panel (Tab) first."));
        return;
    }
    offline_loading = true;
    setStatus(tr("Loading the translation model..."));
    if (!offline)
        offline = std::make_unique<vp::OfflineTranslator>();
    vp::OfflineTranslator *mt = offline.get();
    const QString dir = modelsDir() + QStringLiteral("/en-tr");
    QPointer<GameTranslator> self(this);
    (void)QtConcurrent::run([self, mt, dir] {
        QString err;
        const bool ok = mt->load(dir, &err);
        QMetaObject::invokeMethod(qApp, [self, ok, err] {
            if (!self) return;
            self->offline_loading = false;
            if (!ok) {
                self->offline_failed = true;
                self->setError(GameTranslator::tr("The translation model could not be loaded: %1").arg(err));
                return;
            }
            self->setStatus(QString());
            // flush whatever queued up while loading
            if (!self->queued_speech.isEmpty())
                self->requestTranslations({}, true);
            if (!self->queued_text.isEmpty())
                self->requestTranslations({}, false);
        }, Qt::QueuedConnection);
    });
}

// ---------------------------------------------------------------- running state

void GameTranslator::updateRunning()
{
    const bool text_run = is_enabled && text_on;
    if (text_run && !scan_timer.isActive()) {
        last_thumb = QImage();
        prev_thumb = QImage();
        since_ocr.invalidate();
        scan_timer.start();
    } else if (!text_run) {
        scan_timer.stop();
    }
    if (is_enabled && engine_id == 0 && (text_on || speech_on))
        ensureOfflineModel();

    const bool speech_run = is_enabled && speech_on && speechModelReady() && vp::SpeechWorker::compiledIn();
    if (speech_run && !speech)
        startSpeech();
    else if (!speech_run && speech)
        stopSpeech();
    if (is_enabled && speech_on && !speechModelReady() && !text_on)
        setError(tr("Download the speech model in the settings panel (Tab) first."));
}

void GameTranslator::setStatus(const QString &s)
{
    if (status_text == s) return;
    status_text = s;
    emit statusChanged();
}

void GameTranslator::setError(const QString &e)
{
    if (error_text == e) return;
    error_text = e;
    emit statusChanged();
}

// ---------------------------------------------------------------- text pipeline

void GameTranslator::onFrame(const QVideoFrame &frame)
{
    if (scan_timer.isActive())
        last_frame = frame;
}

static QImage thumbnail(const QImage &img)
{
    return img.scaled(96, 54, Qt::IgnoreAspectRatio, Qt::FastTransformation).convertToFormat(QImage::Format_Grayscale8);
}

static double thumbDiff(const QImage &a, const QImage &b)
{
    if (a.isNull() || b.isNull() || a.size() != b.size())
        return 1e9;
    double sum = 0;
    for (int y = 0; y < a.height(); ++y) {
        const uchar *pa = a.constScanLine(y), *pb = b.constScanLine(y);
        for (int x = 0; x < a.width(); ++x)
            sum += std::abs(int(pa[x]) - int(pb[x]));
    }
    return sum / (a.width() * a.height());
}

void GameTranslator::scan()
{
    if (ocr_busy || !last_frame.isValid())
        return;
    QImage img = last_frame.toImage();
    last_frame = QVideoFrame();
    if (kDebug) {
        qInfo() << "translator: scan frame" << img.size() << img.format();
        static bool saved = false;
        if (!saved && !qEnvironmentVariable("VP_TRANSLATOR_DUMP").isEmpty())
            saved = img.save(qEnvironmentVariable("VP_TRANSLATOR_DUMP"));
    }
    if (img.isNull())
        return;
    const QImage thumb = thumbnail(img);
    const bool changed = thumbDiff(thumb, last_thumb) >= 1.5;
    const bool stale = !since_ocr.isValid() || since_ocr.elapsed() > 4000;
    const bool moving = thumbDiff(thumb, prev_thumb) > 6.0;
    prev_thumb = thumb;
    if (!changed && !stale)
        return; // picture did not change since the last OCR
    // wait for menu transitions / fades to settle (but never wait forever on moving backgrounds)
    if (moving && changed && unstable_ticks < 2) {
        ++unstable_ticks;
        return;
    }
    unstable_ticks = 0;
    last_thumb = thumb;
    since_ocr.start();
    startOcr(img);
}

void GameTranslator::processImageFile(const QString &path)
{
    QImage img(path);
    if (img.isNull()) {
        setError(QStringLiteral("cannot read %1").arg(path));
        return;
    }
    startOcr(img);
}

void GameTranslator::startOcr(const QImage &img)
{
    ocr_busy = true;
    scan_clock.start();
    QPointer<GameTranslator> self(this);
    (void)QtConcurrent::run([self, img] {
        QString err;
        const QVector<vp::OcrLine> lines = vp::recognizeText(img, &err);
        const QSize size = img.size();
        QMetaObject::invokeMethod(qApp, [self, lines, size, err] {
            if (self) self->onOcrDone(lines, size, err);
        }, Qt::QueuedConnection);
    });
}

bool GameTranslator::looksTranslatable(const QString &s)
{
    if (s.size() < 2 || s.size() > 400)
        return false;
    int letters = 0, total = 0;
    for (const QChar c : s) {
        if (c.isSpace()) continue;
        ++total;
        if (c.isLetter()) ++letters;
    }
    if (letters < 3 || letters * 10 < total * 4)
        return false;
    // at least one real word (3+ letters in a row)
    static const QRegularExpression word(QStringLiteral("\\p{L}{3,}"));
    if (!word.match(s).hasMatch())
        return false;
    // already Turkish? (letters that do not exist in English)
    static const QRegularExpression turkish(QStringLiteral("[ğĞışŞİ]"));
    if (turkish.match(s).hasMatch())
        return false;
    return true;
}

QString GameTranslator::normalizeKey(const QString &s, bool *upper)
{
    QString t = s.simplified();
    int letters = 0, uppers = 0;
    for (const QChar c : t) {
        if (c.isLetter()) {
            ++letters;
            if (c.isUpper()) ++uppers;
        }
    }
    const bool is_upper = letters >= 4 && uppers * 10 >= letters * 8;
    if (upper) *upper = is_upper;
    if (is_upper) {
        // MT models translate ALL CAPS badly: use sentence case
        QString out = t.toLower();
        bool start = true;
        for (int i = 0; i < out.size(); ++i) {
            if (start && out[i].isLetter()) {
                out[i] = out[i].toUpper();
                start = false;
            } else if (out[i] == QLatin1Char('.') || out[i] == QLatin1Char('!') || out[i] == QLatin1Char('?')) {
                start = true;
            }
        }
        out.replace(QRegularExpression(QStringLiteral("\\bi\\b")), QStringLiteral("I"));
        t = out;
    }
    return t;
}

QVector<GameTranslator::Block> GameTranslator::groupBlocks(const QVector<vp::OcrLine> &input, QSize size) const
{
    QVector<vp::OcrLine> lines;
    for (const auto &l : input) {
        if (l.confidence < 0.45f || l.rect.height() < 6 || !looksTranslatable(l.text))
            continue;
        lines.push_back(l);
    }
    std::sort(lines.begin(), lines.end(), [](const vp::OcrLine &a, const vp::OcrLine &b) {
        return a.rect.top() < b.rect.top();
    });

    struct Group { QRectF rect; QString text; qreal line_h; };
    QVector<Group> groups;
    for (const auto &l : lines) {
        const qreal h = l.rect.height();
        bool merged = false;
        for (Group &g : groups) {
            const qreal ratio = h / g.line_h;
            if (ratio < 0.65 || ratio > 1.55)
                continue;
            const qreal gap = l.rect.top() - g.rect.bottom();
            if (gap > 0.9 * g.line_h || gap < -0.5 * h)
                continue;
            const qreal overlap = std::min(l.rect.right(), g.rect.right()) - std::max(l.rect.left(), g.rect.left());
            const bool aligned = std::abs(l.rect.left() - g.rect.left()) < 1.5 * h
                              || std::abs(l.rect.center().x() - g.rect.center().x()) < 1.5 * h;
            if (!aligned && overlap < 0.3 * std::min(l.rect.width(), g.rect.width()))
                continue;
            if (g.text.endsWith(QLatin1Char('-')) && !l.text.isEmpty() && l.text.at(0).isLower())
                g.text = g.text.left(g.text.size() - 1) + l.text;
            else
                g.text += QLatin1Char(' ') + l.text;
            g.rect = g.rect.united(l.rect);
            merged = true;
            break;
        }
        if (!merged)
            groups.push_back({ l.rect, l.text, h });
    }

    QVector<Block> out;
    const qreal W = std::max(1, size.width()), H = std::max(1, size.height());
    for (const Group &g : groups) {
        Block b;
        b.rect = QRectF(g.rect.x() / W, g.rect.y() / H, g.rect.width() / W, g.rect.height() / H);
        b.line_h = g.line_h / H;
        b.source = g.text.simplified();
        b.key = normalizeKey(b.source, &b.upper);
        out.push_back(b);
    }
    return out;
}

void GameTranslator::onOcrDone(const QVector<vp::OcrLine> &lines, QSize size, const QString &error)
{
    ocr_busy = false;
    if (!error.isEmpty()) {
        setError(tr("Text recognition failed: %1").arg(error));
        return;
    }
    if (!is_enabled && !scan_timer.isActive() && lines.isEmpty())
        return;
    current = groupBlocks(lines, size);
    if (kDebug) {
        qInfo() << "translator: OCR" << lines.size() << "lines," << current.size() << "blocks in" << scan_clock.elapsed() << "ms";
        for (const auto &l : lines) qInfo() << "   line" << l.confidence << l.rect << l.text;
    }
    QStringList missing;
    for (const Block &b : current)
        if (!cache.contains(b.key))
            missing << b.key;
    rebuildBlocks();
    if (!missing.isEmpty())
        requestTranslations(missing, false);
}

void GameTranslator::rebuildBlocks()
{
    static const QLocale turkish(QLocale::Turkish, QLocale::Turkey);
    QVariantList list;
    for (const Block &b : current) {
        const auto it = cache.constFind(b.key);
        if (it == cache.constEnd() || it->isEmpty())
            continue;
        if (it->compare(b.key, Qt::CaseInsensitive) == 0)
            continue; // names, numbers ... no need to cover the original
        QVariantMap m;
        m.insert(QStringLiteral("x"), b.rect.x());
        m.insert(QStringLiteral("y"), b.rect.y());
        m.insert(QStringLiteral("w"), b.rect.width());
        m.insert(QStringLiteral("h"), b.rect.height());
        m.insert(QStringLiteral("lh"), b.line_h);
        m.insert(QStringLiteral("text"), b.upper ? turkish.toUpper(*it) : *it);
        m.insert(QStringLiteral("source"), b.source);
        list.append(m);
    }
    if (list != block_list) {
        block_list = list;
        emit blocksChanged();
    }
}

void GameTranslator::requestTranslations(const QStringList &keys, bool speech_keys)
{
    QStringList &queue = speech_keys ? queued_speech : queued_text;
    for (const QString &k : keys)
        if (!cache.contains(k) && !queue.contains(k))
            queue << k;
    if (!speech_keys) {
        // only translate text that is still on screen
        QStringList visible;
        for (const Block &b : current) visible << b.key;
        queue.erase(std::remove_if(queue.begin(), queue.end(), [&](const QString &k) { return !visible.contains(k); }), queue.end());
    }
    bool &inflight = speech_keys ? speech_inflight : text_inflight;
    if (inflight || queue.isEmpty())
        return;
    if (engine_id == 0) {
        if (!offline || !offline->isLoaded()) {
            ensureOfflineModel();
            return;
        }
    } else if (api_key.isEmpty() && engine_id == 1) {
        setError(tr("Enter your Claude API key in the settings panel (Tab)."));
        return;
    } else if (api_key.isEmpty() && engine_id == 2 && api_base.isEmpty()) {
        setError(tr("Enter your OpenAI API key in the settings panel (Tab)."));
        return;
    }
    const QStringList batch = queue.mid(0, kMaxBatch);
    queue = queue.mid(batch.size());
    inflight = true;
    if (engine_id == 0)
        translateOffline(batch, speech_keys);
    else
        translateOnline(batch, speech_keys);
}

void GameTranslator::translateOffline(const QStringList &keys, bool speech_keys)
{
    vp::OfflineTranslator *mt = offline.get();
    QPointer<GameTranslator> self(this);
    (void)QtConcurrent::run([self, mt, keys, speech_keys] {
        QString err;
        const QStringList out = mt->translate(keys, &err);
        QMetaObject::invokeMethod(qApp, [self, keys, out, speech_keys, err] {
            if (self) self->onTranslated(keys, out, speech_keys, err);
        }, Qt::QueuedConnection);
    });
}

void GameTranslator::translateOnline(const QStringList &keys, bool speech_keys)
{
    QString system = QStringLiteral(
        "You translate video game text into natural, concise Turkish (Türkiye). "
        "The user sends a JSON array of English strings: text read from the game screen with OCR "
        "(it may contain recognition mistakes, fix them silently) or transcribed spoken dialogue. "
        "Reply with ONLY a JSON array of the same length containing the Turkish translations in the same order. "
        "Keep proper names, car models, brands, place names, numbers, units and controller button names "
        "(Cross, Circle, Square, Triangle, L1, R2, Options ...) unchanged. Use the short, natural wording "
        "a Turkish game localization would use. If a string is not real text, return it unchanged.");
    if (!game_name.isEmpty())
        system += QStringLiteral(" The game is: %1.").arg(game_name);
    const QString user = QString::fromUtf8(QJsonDocument(QJsonArray::fromStringList(keys)).toJson(QJsonDocument::Compact));

    QNetworkRequest req;
    QJsonObject body;
    if (engine_id == 1) {
        req.setUrl(QUrl(QStringLiteral("https://api.anthropic.com/v1/messages")));
        req.setRawHeader("x-api-key", api_key.toUtf8());
        req.setRawHeader("anthropic-version", "2023-06-01");
        body.insert(QStringLiteral("model"), api_model.isEmpty() ? QStringLiteral("claude-haiku-5-5") : api_model);
        body.insert(QStringLiteral("max_tokens"), 2048);
        body.insert(QStringLiteral("system"), system);
        body.insert(QStringLiteral("messages"), QJsonArray { QJsonObject { { "role", "user" }, { "content", user } } });
    } else {
        QString base = api_base.isEmpty() ? QStringLiteral("https://api.openai.com/v1") : api_base;
        while (base.endsWith(QLatin1Char('/'))) base.chop(1);
        req.setUrl(QUrl(base + QStringLiteral("/chat/completions")));
        if (!api_key.isEmpty())
            req.setRawHeader("Authorization", "Bearer " + api_key.toUtf8());
        body.insert(QStringLiteral("model"), api_model.isEmpty() ? QStringLiteral("gpt-4.1-mini") : api_model);
        body.insert(QStringLiteral("messages"), QJsonArray {
            QJsonObject { { "role", "system" }, { "content", system } },
            QJsonObject { { "role", "user" }, { "content", user } } });
    }
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    req.setTransferTimeout(25000);
    QNetworkReply *reply = net.post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
    const int engine_at_send = engine_id;
    connect(reply, &QNetworkReply::finished, this, [this, reply, keys, speech_keys, engine_at_send] {
        reply->deleteLater();
        const QByteArray data = reply->readAll();
        QStringList out;
        QString err;
        const QJsonObject obj = QJsonDocument::fromJson(data).object();
        if (reply->error() != QNetworkReply::NoError) {
            const QString api_msg = obj.value(QStringLiteral("error")).toObject().value(QStringLiteral("message")).toString();
            err = api_msg.isEmpty() ? reply->errorString() : api_msg;
        } else {
            QString content;
            if (engine_at_send == 1) {
                for (const QJsonValue &c : obj.value(QStringLiteral("content")).toArray())
                    if (c.toObject().value(QStringLiteral("type")).toString() == QLatin1String("text"))
                        content += c.toObject().value(QStringLiteral("text")).toString();
            } else {
                content = obj.value(QStringLiteral("choices")).toArray().at(0).toObject()
                              .value(QStringLiteral("message")).toObject().value(QStringLiteral("content")).toString();
            }
            const int a = content.indexOf(QLatin1Char('[')), b = content.lastIndexOf(QLatin1Char(']'));
            const QJsonArray arr = (a >= 0 && b > a) ? QJsonDocument::fromJson(content.mid(a, b - a + 1).toUtf8()).array() : QJsonArray();
            if (arr.size() == keys.size()) {
                for (const QJsonValue &v : arr) out << v.toString().trimmed();
            } else {
                err = tr("unexpected answer from the AI service");
            }
        }
        onTranslated(keys, out, speech_keys, err);
    });
}

void GameTranslator::onTranslated(const QStringList &keys, const QStringList &results, bool speech_keys, const QString &error)
{
    (speech_keys ? speech_inflight : text_inflight) = false;
    if (kDebug) qInfo() << "translator: translated" << keys << "->" << results << error;
    if (!error.isEmpty()) {
        setError(tr("Translation failed: %1").arg(error));
    } else {
        setError(QString());
        for (int i = 0; i < keys.size() && i < results.size(); ++i)
            if (!results[i].isEmpty())
                cache.insert(keys[i], results[i]);
        if (cache.size() > 5000)
            cache.clear();
    }
    if (speech_keys) {
        for (const QString &k : keys) {
            const QString tr_text = cache.value(k);
            if (pending_speech_order.contains(k)) {
                pending_speech_order.removeAll(k);
                showSubtitle(tr_text.isEmpty() ? k : tr_text, k);
            }
        }
    } else {
        latency_ms = int(scan_clock.isValid() ? scan_clock.elapsed() : 0);
        rebuildBlocks();
        emit statusChanged();
    }
    if (error.isEmpty())
        requestTranslations({}, speech_keys);
}

// ---------------------------------------------------------------- speech pipeline

void GameTranslator::startSpeech()
{
    speech = new vp::SpeechWorker(this);
    speech_loaded = false;
    resample_pos = 0.0;
    connect(speech, &vp::SpeechWorker::loaded, this, [this](bool ok, const QString &info) {
        speech_loaded = ok;
        if (ok) {
            speech_device = info;
            emit componentsChanged();
        } else {
            setError(tr("Speech recognition could not start: %1").arg(info));
        }
    });
    connect(speech, &vp::SpeechWorker::speechStarted, this, [this] {
        is_listening = true;
        emit subtitleChanged();
    });
    connect(speech, &vp::SpeechWorker::transcribed, this, &GameTranslator::onTranscribed);
    const QString dir = modelsDir() + QStringLiteral("/whisper/");
    speech->startWorker(dir + QLatin1String(kWhisperFile), dir + QLatin1String(kVadFile), true);
}

void GameTranslator::stopSpeech()
{
    if (!speech)
        return;
    speech->stopWorker();
    delete speech;
    speech = nullptr;
    speech_loaded = false;
    is_listening = false;
    emit subtitleChanged();
}

void GameTranslator::onAudio(const QByteArray &data, const QAudioFormat &format)
{
    if (!speech || !speech_loaded)
        return;
    const int ch = std::max(1, format.channelCount());
    const int bps = format.bytesPerSample();
    if (bps <= 0 || format.sampleRate() <= 0)
        return;
    const qsizetype frames = data.size() / (bps * ch);
    if (frames <= 0)
        return;
    // mix to mono float
    std::vector<float> mono(size_t(frames), 0.0f);
    const char *p = data.constData();
    for (qsizetype f = 0; f < frames; ++f) {
        float sum = 0.0f;
        for (int c = 0; c < ch; ++c, p += bps) {
            switch (format.sampleFormat()) {
            case QAudioFormat::Int16: sum += *reinterpret_cast<const qint16 *>(p) / 32768.0f; break;
            case QAudioFormat::Int32: sum += float(*reinterpret_cast<const qint32 *>(p) / 2147483648.0); break;
            case QAudioFormat::Float: sum += *reinterpret_cast<const float *>(p); break;
            case QAudioFormat::UInt8: sum += (int(*reinterpret_cast<const quint8 *>(p)) - 128) / 128.0f; break;
            default: break;
            }
        }
        mono[size_t(f)] = sum / ch;
    }
    // resample to 16 kHz (box filter + linear pick; good enough for speech recognition)
    const double step = double(format.sampleRate()) / 16000.0;
    std::vector<float> out;
    out.reserve(size_t(frames / step) + 2);
    const int box = std::max(1, int(std::floor(step)));
    while (resample_pos < double(frames)) {
        const qsizetype i = qsizetype(resample_pos);
        float acc = 0.0f;
        int n = 0;
        for (int k = 0; k < box && i + k < frames; ++k, ++n)
            acc += mono[size_t(i + k)];
        out.push_back(n ? acc / n : 0.0f);
        resample_pos += step;
    }
    resample_pos -= double(frames);
    speech->pushAudio(out.data(), int(out.size()));
}

void GameTranslator::onTranscribed(const QString &text, const QString &language)
{
    if (kDebug) qInfo() << "translator: speech" << language << text;
    is_listening = false;
    emit subtitleChanged();
    if (!is_enabled || !speech_on)
        return;
    const QString key = text.simplified();
    if (cache.contains(key)) {
        showSubtitle(cache.value(key), key);
        return;
    }
    pending_speech_order << key;
    if (pending_speech_order.size() > 6)
        pending_speech_order.removeFirst();
    requestTranslations({ key }, true);
}

void GameTranslator::showSubtitle(const QString &text, const QString &source)
{
    sub_text = text;
    sub_source = source;
    emit subtitleChanged();
    sub_timer.start(std::clamp(int(text.size()) * 65 + 1800, 3000, 9000));
}
