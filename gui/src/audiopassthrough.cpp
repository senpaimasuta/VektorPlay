// VektorPlay: low-latency audio monitoring for capture cards. See audiopassthrough.h.
#include "audiopassthrough.h"

#include <QAudioSource>
#include <QAudioSink>
#include <QMediaDevices>
#include <QIODevice>
#include <QDebug>

#include <algorithm>

namespace {
static int envInt(const char *name, int def) { bool ok = false; const int v = qEnvironmentVariableIntValue(name, &ok); return ok ? v : def; }
constexpr int kInputBufferMs = 40;   // capture side (max size; data is read as soon as it arrives)
static const int kOutputBufferMs = envInt("VP_OUT_MS", 40);  // playback side (WASAPI shared mode is happy with this)
static const int kBaseFifoMs = envInt("VP_BASE_MS", 15);       // always keep a little in the FIFO to ride out jitter
static const int kDriftSlackMs = envInt("VP_SLACK_MS", 30);    // above delay + slack: start skipping samples
static const int kMaxSkipPerPumpMs = envInt("VP_SKIP_MS", 1); // skip gently so it is inaudible
constexpr int kPumpIntervalMs = 4;
}

AudioPassthrough::AudioPassthrough(QObject *parent)
    : QObject(parent)
{
    pump_timer.setTimerType(Qt::PreciseTimer);
    pump_timer.setInterval(kPumpIntervalMs);
    connect(&pump_timer, &QTimer::timeout, this, &AudioPassthrough::pump);
}

AudioPassthrough::~AudioPassthrough()
{
    stop();
}

void AudioPassthrough::setDevice(const QAudioDevice &device)
{
    if (device == in_device)
        return;
    in_device = device;
    emit deviceChanged();
    restart();
}

void AudioPassthrough::setActive(bool active)
{
    if (active == is_active)
        return;
    is_active = active;
    emit activeChanged();
    restart();
}

void AudioPassthrough::setVolume(qreal volume)
{
    volume = std::clamp(volume, 0.0, 1.0);
    if (qFuzzyCompare(volume, vol))
        return;
    vol = volume;
    if (sink)
        sink->setVolume(vol);
    emit volumeChanged();
}

void AudioPassthrough::setDelayMs(int ms)
{
    ms = std::clamp(ms, 0, 500);
    if (ms == delay_ms)
        return;
    delay_ms = ms;
    emit delayMsChanged();
}

qsizetype AudioPassthrough::bytesFor(int ms) const
{
    if (!format.isValid())
        return 0;
    const qsizetype frames = qsizetype(format.sampleRate()) * ms / 1000;
    return frames * format.bytesPerFrame();
}

void AudioPassthrough::stop()
{
    pump_timer.stop();
    if (source) {
        source->stop();
        delete source;
        source = nullptr;
    }
    if (sink) {
        sink->stop();
        delete sink;
        sink = nullptr;
    }
    in_io = nullptr;
    out_io = nullptr;
    fifo.clear();
    latency_ms = 0;
}

void AudioPassthrough::restart()
{
    stop();
    error.clear();
    if (!is_active || in_device.isNull()) {
        emit statsChanged();
        return;
    }

    const QAudioDevice out_device = QMediaDevices::defaultAudioOutput();
    if (out_device.isNull()) {
        error = tr("No audio output device");
        emit statsChanged();
        return;
    }

    // Pick a format both ends support; 48 kHz stereo is what HDMI capture cards deliver.
    QList<QAudioFormat> candidates;
    for (auto sample_format : { QAudioFormat::Int16, QAudioFormat::Float, QAudioFormat::Int32 }) {
        QAudioFormat f;
        f.setSampleRate(48000);
        f.setChannelCount(2);
        f.setSampleFormat(sample_format);
        candidates.append(f);
    }
    candidates.append(in_device.preferredFormat());

    format = QAudioFormat();
    for (const QAudioFormat &f : candidates) {
        if (f.isValid() && in_device.isFormatSupported(f) && out_device.isFormatSupported(f)) {
            format = f;
            break;
        }
    }
    if (!format.isValid()) {
        format = in_device.preferredFormat(); // let the output side convert if it can
        qWarning() << "AudioPassthrough: no common format, trying" << format;
    }

    source = new QAudioSource(in_device, format, this);
    source->setBufferSize(bytesFor(kInputBufferMs));
    sink = new QAudioSink(out_device, format, this);
    sink->setBufferSize(bytesFor(kOutputBufferMs));
    sink->setVolume(vol);

    out_io = sink->start();
    in_io = source->start();
    if (!in_io || !out_io || source->error() != QAudio::NoError || sink->error() != QAudio::NoError) {
        error = tr("Could not open the capture card audio (%1)").arg(in_device.description());
        qWarning() << "AudioPassthrough:" << error << source->error() << sink->error();
        stop();
        emit statsChanged();
        return;
    }

    connect(in_io, &QIODevice::readyRead, this, &AudioPassthrough::onInput);
    pump_timer.start();
    stats_timer.start();
    emit statsChanged();
}

static qint64 dbg_in = 0, dbg_out = 0, dbg_skip = 0;

void AudioPassthrough::onInput()
{
    if (!in_io)
        return;
    const QByteArray data = in_io->readAll();
    dbg_in += data.size();
    fifo.append(data);
    if (!data.isEmpty())
        emit audioCaptured(data, format);
    pump();
}

void AudioPassthrough::pump()
{
    if (!sink || !out_io)
        return;

    const qsizetype frame = std::max(1, format.bytesPerFrame());
    const qsizetype keep = bytesFor(delay_ms + kBaseFifoMs);

    // Clock drift / start-up backlog: skip a little audio so latency stays constant.
    const qsizetype excess = fifo.size() - (keep + bytesFor(kDriftSlackMs));
    if (excess > 0) {
        qsizetype skip = std::min(excess, bytesFor(kMaxSkipPerPumpMs));
        if (fifo.size() - keep > bytesFor(500)) // huge backlog (e.g. after a hiccup): jump at once
            skip = fifo.size() - keep;
        skip -= skip % frame;
        dbg_skip += skip;
        fifo.remove(0, skip);
    }

    // Output about to run dry (input jitter): use the safety cushion instead of letting it underrun.
    const bool sink_low = sink->bytesFree() > sink->bufferSize() * 3 / 4;
    qsizetype available = fifo.size() - (sink_low ? bytesFor(delay_ms) : keep);
    qsizetype n = std::min<qsizetype>(available, sink->bytesFree());
    n -= n % frame;
    if (n > 0) {
        const qint64 written = out_io->write(fifo.constData(), n);
        if (written > 0) {
            dbg_out += written;
            fifo.remove(0, written - written % frame);
        }
    }

    if (stats_timer.elapsed() > 500) {
        stats_timer.restart();
        updateStats();
        if (qEnvironmentVariableIsSet("VP_AUDIO_DEBUG"))
            qInfo() << "AudioPassthrough in" << dbg_in << "out" << dbg_out << "skip" << dbg_skip << "fifo" << fifo.size()
                    << "free" << sink->bytesFree() << "/" << sink->bufferSize() << "fmt" << format;
    }
}

void AudioPassthrough::updateStats()
{
    if (!sink)
        return;
    const qsizetype queued_out = sink->bufferSize() - sink->bytesFree();
    const qsizetype per_ms = std::max<qsizetype>(1, bytesFor(1));
    const int ms = int((fifo.size() + queued_out) / per_ms) + 5; // + capture period
    if (ms != latency_ms) {
        latency_ms = ms;
        emit statsChanged();
    }
}
