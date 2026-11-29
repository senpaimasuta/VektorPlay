// VektorPlay: live speech recognition (whisper.cpp + Silero VAD).
#include "vp_speech.h"

#include <QDebug>
#include <QRegularExpression>
#include <algorithm>
#include <cstring>
#include <deque>
#include <mutex>

#ifdef VP_HAVE_WHISPER
#include <whisper.h>
#include <ggml-backend.h>
#endif

namespace vp {

static constexpr int kSampleRate = 16000;
static constexpr int kWindow = 512;                  // Silero VAD window (32 ms)
static constexpr int kPreRollWindows = 10;           // ~320 ms kept before speech starts
static constexpr int kEndSilenceWindows = 19;        // ~600 ms of silence ends a sentence
static constexpr int kMaxSegmentSamples = kSampleRate * 12;
static constexpr float kSpeechOn = 0.5f;
static constexpr float kSpeechOff = 0.35f;

SpeechWorker::SpeechWorker(QObject *parent) : QThread(parent) {}

SpeechWorker::~SpeechWorker()
{
    stopWorker();
}

bool SpeechWorker::compiledIn()
{
#ifdef VP_HAVE_WHISPER
    return true;
#else
    return false;
#endif
}

void SpeechWorker::startWorker(const QString &whisper_model, const QString &vad_model, bool use_gpu)
{
    stopWorker();
    model_path = whisper_model;
    vad_path = vad_model;
    gpu = use_gpu;
    stopping = false;
    {
        QMutexLocker lock(&mutex);
        pending.clear();
    }
    start(QThread::LowPriority);
}

void SpeechWorker::stopWorker()
{
    if (!isRunning())
        return;
    stopping = true;
    cond.wakeAll();
    wait();
}

void SpeechWorker::pushAudio(const float *samples, int count)
{
    if (!isRunning() || count <= 0)
        return;
    QMutexLocker lock(&mutex);
    pending.insert(pending.end(), samples, samples + count);
    // never let a stalled recogniser eat memory: keep at most ~20 s
    if (pending.size() > size_t(kSampleRate) * 20)
        pending.erase(pending.begin(), pending.end() - kSampleRate * 20);
    if (pending.size() >= size_t(kWindow) * 8)
        cond.wakeOne();
}

static bool isHallucination(const QString &text)
{
    static const QRegularExpression only_noise(QStringLiteral(R"(^[\s\.\,\!\?\-\*♪~…"']*$)"));
    static const QRegularExpression bracketed(QStringLiteral(R"(^\s*[\[\(\*].*[\]\)\*]\s*$)"));
    if (text.size() < 2 || only_noise.match(text).hasMatch() || bracketed.match(text).hasMatch())
        return true;
    static const char *phrases[] = {
        "thank you.", "thanks for watching", "thank you for watching", "please subscribe",
        "subtitles by", "you", "bye.", "so", "okay.", "music", "applause", "silence",
    };
    const QString t = text.trimmed().toLower();
    for (const char *p : phrases) {
        if (t == QLatin1String(p) || (strlen(p) > 10 && t.contains(QLatin1String(p))))
            return true;
    }
    return false;
}

void SpeechWorker::run()
{
#ifdef VP_HAVE_WHISPER
    static std::once_flag backends_once;
    std::call_once(backends_once, [] { ggml_backend_load_all(); });

    whisper_context_params cparams = whisper_context_default_params();
    cparams.use_gpu = gpu;
    cparams.flash_attn = gpu;
    whisper_context *ctx = whisper_init_from_file_with_params(model_path.toUtf8().constData(), cparams);
    if (!ctx) {
        emit loaded(false, QStringLiteral("whisper model could not be loaded"));
        return;
    }
    whisper_vad_context_params vparams = whisper_vad_default_context_params();
    vparams.n_threads = 1;
    vparams.use_gpu = false;
    whisper_vad_context *vad = whisper_vad_init_from_file_with_params(vad_path.toUtf8().constData(), vparams);
    if (!vad) {
        whisper_free(ctx);
        emit loaded(false, QStringLiteral("VAD model could not be loaded"));
        return;
    }
    QString device = QStringLiteral("CPU");
    for (size_t i = 0; i < ggml_backend_dev_count(); ++i) {
        ggml_backend_dev_t dev = ggml_backend_dev_get(i);
        if (gpu && ggml_backend_dev_type(dev) == GGML_BACKEND_DEVICE_TYPE_GPU) {
            device = QString::fromUtf8(ggml_backend_dev_description(dev));
            break;
        }
    }
    const bool on_gpu = device != QLatin1String("CPU");
    emit loaded(true, device);

    const int threads = std::clamp(QThread::idealThreadCount() / 2, 2, 6);
    std::deque<std::vector<float>> preroll;
    std::vector<float> segment;
    bool in_speech = false;
    int silence = 0;

    auto transcribe = [&](std::vector<float> samples) {
        // drop most of the trailing silence, keep a short tail
        const size_t tail = size_t(std::max(0, silence - 6)) * kWindow;
        if (tail < samples.size())
            samples.resize(samples.size() - tail);
        if (samples.size() < size_t(kSampleRate) * 4 / 10)
            return;
        if (samples.size() < size_t(kSampleRate) * 11 / 10)
            samples.resize(size_t(kSampleRate) * 11 / 10, 0.0f);

        whisper_full_params p = whisper_full_default_params(WHISPER_SAMPLING_GREEDY);
        p.n_threads = threads;
        p.language = "auto";
        p.translate = true;          // non-English speech -> English
        p.no_context = true;
        p.single_segment = false;
        p.print_special = false;
        p.print_progress = false;
        p.print_realtime = false;
        p.print_timestamps = false;
        p.suppress_blank = true;
        p.suppress_nst = true;
        p.no_speech_thold = 0.6f;
        if (!on_gpu) {
            // CPU only: shrink the encoder window to the segment length (much faster on slow machines)
            const int ctx_len = int(double(samples.size()) / kSampleRate * 50.0) + 64;
            p.audio_ctx = std::clamp(ctx_len, 384, 1500);
        }
        if (whisper_full(ctx, p, samples.data(), int(samples.size())) != 0)
            return;
        QString text;
        const int n = whisper_full_n_segments(ctx);
        for (int i = 0; i < n; ++i) {
            if (whisper_full_get_segment_no_speech_prob(ctx, i) > 0.6f)
                continue;
            text += QString::fromUtf8(whisper_full_get_segment_text(ctx, i));
            text += QLatin1Char(' ');
        }
        text = text.simplified();
        if (isHallucination(text))
            return;
        const int lang = whisper_full_lang_id(ctx);
        emit transcribed(text, lang >= 0 ? QString::fromUtf8(whisper_lang_str(lang)) : QString());
    };

    std::vector<float> chunk;
    while (!stopping) {
        {
            QMutexLocker lock(&mutex);
            while (!stopping && pending.size() < size_t(kWindow) * 8)
                cond.wait(&mutex, 200);
            if (stopping)
                break;
            const size_t n = (pending.size() / kWindow) * kWindow;
            chunk.assign(pending.begin(), pending.begin() + n);
            pending.erase(pending.begin(), pending.begin() + n);
        }
        if (!whisper_vad_detect_speech_no_reset(vad, chunk.data(), int(chunk.size())))
            continue;
        const int n_probs = whisper_vad_n_probs(vad);
        const float *probs = whisper_vad_probs(vad);
        const int windows = std::min<int>(n_probs, int(chunk.size() / kWindow));
        for (int w = 0; w < windows; ++w) {
            const float prob = probs[w];
            const float *win = chunk.data() + size_t(w) * kWindow;
            if (!in_speech) {
                preroll.emplace_back(win, win + kWindow);
                if (preroll.size() > kPreRollWindows)
                    preroll.pop_front();
                if (prob >= kSpeechOn) {
                    in_speech = true;
                    silence = 0;
                    segment.clear();
                    for (const auto &pw : preroll)
                        segment.insert(segment.end(), pw.begin(), pw.end());
                    preroll.clear();
                    emit speechStarted();
                }
                continue;
            }
            segment.insert(segment.end(), win, win + kWindow);
            silence = prob < kSpeechOff ? silence + 1 : 0;
            if (silence >= kEndSilenceWindows || segment.size() >= size_t(kMaxSegmentSamples)) {
                transcribe(std::move(segment));
                segment.clear();
                in_speech = false;
                silence = 0;
                whisper_vad_reset_state(vad);
            }
        }
    }

    whisper_vad_free(vad);
    whisper_free(ctx);
#else
    emit loaded(false, QStringLiteral("speech recognition is not included in this build"));
#endif
}

}
