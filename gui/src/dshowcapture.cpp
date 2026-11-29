// VektorPlay: DirectShow + FFmpeg capture engine (see dshowcapture.h).
#include "dshowcapture.h"
#include "vp_dshow.h"

#include <QVideoSink>
#include <QVideoFrameInput>
#include <QVideoFrameFormat>
#include <QImage>
#include <QTimer>
#include <QElapsedTimer>
#include <QDebug>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#endif

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>
#include <libavutil/pixfmt.h>
}

namespace {

QString modeKeyOf(const vp::DsMode &m)
{
    return QStringLiteral("%1x%2@%3/%4").arg(m.width).arg(m.height).arg(qRound(m.fps)).arg(QString::fromLatin1(vp::dsFormatName(m.format)));
}

QString modeLabelOf(const vp::DsMode &m)
{
    return QStringLiteral("%1 × %2  ·  %3 fps  ·  %4").arg(m.width).arg(m.height).arg(qRound(m.fps)).arg(QString::fromLatin1(vp::dsFormatName(m.format)));
}

double autoScore(const vp::DsMode &m, QSize screen)
{
    const int sw = screen.isValid() ? screen.width() : 1920, sh = screen.isValid() ? screen.height() : 1080;
    double score = 0;
    if (m.width == sw && m.height == sh) score += 1000;
    if (std::abs(double(m.width) / m.height - 16.0 / 9.0) < 0.02) score += 300;
    if (m.width > sw || m.height > sh) score -= 200;
    score += std::min(m.fps, 60.0) * 5;
    if (m.format != vp::DsFormat::MJPEG) score += 20;
    score -= std::abs(double(m.width) * m.height - double(sw) * sh) / std::max(1.0, double(sw) * sh) * 100;
    if (m.height < 720) score -= 400;
    return score;
}

// FFmpeg MJPEG decoder producing planar YUV QVideoFrames
class MjpegDecoder
{
public:
    ~MjpegDecoder()
    {
        if (frame) av_frame_free(&frame);
        if (packet) av_packet_free(&packet);
        if (ctx) avcodec_free_context(&ctx);
    }

    QVideoFrame decode(const uint8_t *data, size_t size, QString *error)
    {
        if (!ctx && !init(error))
            return {};
        buffer.resize(size + AV_INPUT_BUFFER_PADDING_SIZE);
        std::memcpy(buffer.data(), data, size);
        std::memset(buffer.data() + size, 0, AV_INPUT_BUFFER_PADDING_SIZE);
        packet->data = buffer.data();
        packet->size = int(size);
        int r = avcodec_send_packet(ctx, packet);
        if (r < 0) {
            if (error) *error = QStringLiteral("MJPEG decode error %1").arg(r);
            return {};
        }
        r = avcodec_receive_frame(ctx, frame);
        if (r < 0) {
            if (error && r != AVERROR(EAGAIN)) *error = QStringLiteral("MJPEG decode error %1").arg(r);
            return {};
        }
        QVideoFrame out = toVideoFrame(frame, error);
        av_frame_unref(frame);
        return out;
    }

private:
    bool init(QString *error)
    {
        const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_MJPEG);
        if (!codec) {
            if (error) *error = QStringLiteral("this FFmpeg build has no MJPEG decoder");
            return false;
        }
        ctx = avcodec_alloc_context3(codec);
        ctx->flags |= AV_CODEC_FLAG_LOW_DELAY;
        ctx->thread_count = 1;
        if (avcodec_open2(ctx, codec, nullptr) < 0) {
            avcodec_free_context(&ctx);
            if (error) *error = QStringLiteral("cannot open the MJPEG decoder");
            return false;
        }
        frame = av_frame_alloc();
        packet = av_packet_alloc();
        return true;
    }

    static QVideoFrame toVideoFrame(const AVFrame *f, QString *error)
    {
        QVideoFrameFormat::PixelFormat pf;
        int chroma_h_shift = 0; // vertical subsampling of the chroma planes
        switch (f->format) {
        case AV_PIX_FMT_YUVJ422P:
        case AV_PIX_FMT_YUV422P:
            pf = QVideoFrameFormat::Format_YUV422P;
            break;
        case AV_PIX_FMT_YUVJ420P:
        case AV_PIX_FMT_YUV420P:
            pf = QVideoFrameFormat::Format_YUV420P;
            chroma_h_shift = 1;
            break;
        default:
            if (error) *error = QStringLiteral("unsupported MJPEG pixel format %1").arg(f->format);
            return {};
        }
        QVideoFrameFormat fmt(QSize(f->width, f->height), pf);
        const bool full = f->color_range != AVCOL_RANGE_MPEG; // JPEG is full range unless it says otherwise
        fmt.setColorRange(full ? QVideoFrameFormat::ColorRange_Full : QVideoFrameFormat::ColorRange_Video);
        if (f->colorspace == AVCOL_SPC_BT470BG || f->colorspace == AVCOL_SPC_SMPTE170M)
            fmt.setColorSpace(QVideoFrameFormat::ColorSpace_BT601);
        else if (f->colorspace == AVCOL_SPC_BT709 || f->height > 576)
            fmt.setColorSpace(QVideoFrameFormat::ColorSpace_BT709);
        else
            fmt.setColorSpace(QVideoFrameFormat::ColorSpace_BT601);
        QVideoFrame out(fmt);
        if (!out.map(QVideoFrame::WriteOnly)) {
            if (error) *error = QStringLiteral("cannot allocate a video frame");
            return {};
        }
        for (int plane = 0; plane < 3; ++plane) {
            const int rows = plane == 0 ? f->height : (f->height + chroma_h_shift) >> chroma_h_shift;
            const int bytes = plane == 0 ? f->width : (f->width + 1) / 2;
            uchar *dst = out.bits(plane);
            const int dst_stride = out.bytesPerLine(plane);
            const uint8_t *src = f->data[plane];
            for (int y = 0; y < rows; ++y)
                std::memcpy(dst + size_t(y) * dst_stride, src + size_t(y) * f->linesize[plane], size_t(std::min(bytes, dst_stride)));
        }
        out.unmap();
        return out;
    }

    AVCodecContext *ctx = nullptr;
    AVFrame *frame = nullptr;
    AVPacket *packet = nullptr;
    std::vector<uint8_t> buffer;
};

QVideoFrame rawFrame(const uint8_t *data, size_t size, const vp::DsMode &mode)
{
    const int w = mode.width, h = mode.height;
    QVideoFrameFormat::PixelFormat pf = mode.format == vp::DsFormat::NV12 ? QVideoFrameFormat::Format_NV12 : QVideoFrameFormat::Format_YUYV;
    const size_t need = mode.format == vp::DsFormat::NV12 ? size_t(w) * h * 3 / 2 : size_t(w) * h * 2;
    if (size < need)
        return {};
    QVideoFrameFormat fmt(QSize(w, h), pf);
    fmt.setColorRange(QVideoFrameFormat::ColorRange_Video);
    fmt.setColorSpace(h > 576 ? QVideoFrameFormat::ColorSpace_BT709 : QVideoFrameFormat::ColorSpace_BT601);
    QVideoFrame out(fmt);
    if (!out.map(QVideoFrame::WriteOnly))
        return {};
    if (mode.format == vp::DsFormat::NV12) {
        for (int y = 0; y < h; ++y)
            std::memcpy(out.bits(0) + size_t(y) * out.bytesPerLine(0), data + size_t(y) * w, size_t(w));
        const uint8_t *uv = data + size_t(w) * h;
        for (int y = 0; y < h / 2; ++y)
            std::memcpy(out.bits(1) + size_t(y) * out.bytesPerLine(1), uv + size_t(y) * w, size_t(w));
    } else {
        for (int y = 0; y < h; ++y)
            std::memcpy(out.bits(0) + size_t(y) * out.bytesPerLine(0), data + size_t(y) * w * 2, size_t(w) * 2);
    }
    out.unmap();
    return out;
}

}

// used by the unit test harness
QVideoFrame vpDecodeMjpegForTest(const QByteArray &jpeg, QString *error)
{
    MjpegDecoder dec;
    return dec.decode(reinterpret_cast<const uint8_t *>(jpeg.constData()), size_t(jpeg.size()), error);
}

// ------------------------------------------------------------------------------------------------

class DShowCapture::Engine
{
public:
    Engine(DShowCapture *owner, QString id, QString name, QString key, QSize screen)
        : q(owner), device_id(std::move(id)), device_name(std::move(name)), mode_key(std::move(key)), screen_size(screen)
    {
        clock.start();
    }

    ~Engine() { stop(); }

    void start()
    {
        graph_thread = std::thread([this] { graphMain(); });
        decode_thread = std::thread([this] { decodeMain(); });
    }

    void stop()
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            quit = true;
        }
        cv.notify_all();
        if (graph_thread.joinable()) graph_thread.join();
        if (decode_thread.joinable()) decode_thread.join();
    }

    // status shared with the GUI thread
    std::mutex status_mutex;
    bool opening = true;
    bool modes_ready = false;
    QString error;
    QVariantList modes;
    QString auto_key;
    QVariantMap current;
    std::deque<qint64> sample_times;   // ms
    double decode_ms = 0;
    qint64 last_frame_ms = -1;
    QElapsedTimer clock;

private:
    void setError(const QString &e)
    {
        std::lock_guard<std::mutex> lock(status_mutex);
        error = e;
        opening = false;
    }

    void graphMain()
    {
#ifdef _WIN32
        const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        {
            vp::DShowSource source;
            std::string err;
            if (!source.open(device_id.toStdWString(), device_name.toStdWString(), &err)) {
                setError(QString::fromStdString(err));
            } else {
                // list: best frame rate per resolution and format
                const auto &all = source.modes();
                std::vector<int> best;
                for (int i = 0; i < int(all.size()); ++i) {
                    bool replaced = false;
                    for (int &b : best) {
                        const auto &o = all[size_t(b)];
                        if (o.width == all[size_t(i)].width && o.height == all[size_t(i)].height && o.format == all[size_t(i)].format) {
                            if (all[size_t(i)].fps > o.fps) b = i;
                            replaced = true;
                            break;
                        }
                    }
                    if (!replaced) best.push_back(i);
                }
                std::sort(best.begin(), best.end(), [&](int a, int b) {
                    const auto &x = all[size_t(a)], &y = all[size_t(b)];
                    if (x.width * x.height != y.width * y.height) return x.width * x.height > y.width * y.height;
                    if (std::lround(x.fps) != std::lround(y.fps)) return x.fps > y.fps;
                    return x.format != vp::DsFormat::MJPEG && y.format == vp::DsFormat::MJPEG;
                });
                QVariantList list;
                int auto_index = best.empty() ? -1 : best.front();
                for (int i : best) {
                    const auto &m = all[size_t(i)];
                    QVariantMap e;
                    e.insert(QStringLiteral("key"), modeKeyOf(m));
                    e.insert(QStringLiteral("label"), modeLabelOf(m));
                    e.insert(QStringLiteral("width"), m.width);
                    e.insert(QStringLiteral("height"), m.height);
                    e.insert(QStringLiteral("fps"), m.fps);
                    e.insert(QStringLiteral("format"), QString::fromLatin1(vp::dsFormatName(m.format)));
                    list.append(e);
                    if (autoScore(m, screen_size) > autoScore(all[size_t(auto_index)], screen_size))
                        auto_index = i;
                }
                int chosen = auto_index;
                if (mode_key != QLatin1String("auto")) {
                    for (int i : best)
                        if (modeKeyOf(all[size_t(i)]) == mode_key)
                            chosen = i;
                }
                {
                    std::lock_guard<std::mutex> lock(status_mutex);
                    modes = list;
                    auto_key = auto_index >= 0 ? modeKeyOf(all[size_t(auto_index)]) : QString();
                    modes_ready = true;
                }
                if (chosen < 0) {
                    setError(QStringLiteral("no usable mode"));
                } else {
                    const vp::DsMode mode = all[size_t(chosen)];
                    const bool ok = source.start(chosen, [this](const uint8_t *data, size_t size, const vp::DsMode &m) {
                        onSample(data, size, m);
                    }, &err);
                    if (!ok) {
                        setError(QString::fromStdString(err));
                    } else {
                        std::lock_guard<std::mutex> lock(status_mutex);
                        QVariantMap cur;
                        cur.insert(QStringLiteral("key"), modeKeyOf(mode));
                        cur.insert(QStringLiteral("label"), modeLabelOf(mode));
                        cur.insert(QStringLiteral("width"), mode.width);
                        cur.insert(QStringLiteral("height"), mode.height);
                        cur.insert(QStringLiteral("fps"), mode.fps);
                        cur.insert(QStringLiteral("format"), QString::fromLatin1(vp::dsFormatName(mode.format)));
                        current = cur;
                        opening = false;
                        error.clear();
                    }
                    std::unique_lock<std::mutex> lock(mutex);
                    cv.wait(lock, [this] { return quit; });
                    lock.unlock();
                    source.stop();
                }
            }
        }
        if (SUCCEEDED(co))
            CoUninitialize();
#else
        setError(QStringLiteral("DirectShow needs Windows"));
#endif
    }

    void onSample(const uint8_t *data, size_t size, const vp::DsMode &mode)
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            pending.assign(data, data + size);
            pending_mode = mode;
            has_pending = true;
        }
        cv.notify_all();
        std::lock_guard<std::mutex> lock(status_mutex);
        const qint64 now = clock.elapsed();
        sample_times.push_back(now);
        while (!sample_times.empty() && now - sample_times.front() > 1000)
            sample_times.pop_front();
    }

    void decodeMain()
    {
        MjpegDecoder decoder;
        std::vector<uint8_t> work;
        vp::DsMode mode;
        while (true) {
            {
                std::unique_lock<std::mutex> lock(mutex);
                cv.wait(lock, [this] { return quit || has_pending; });
                if (quit)
                    break;
                work.swap(pending);
                mode = pending_mode;
                has_pending = false;
            }
            QElapsedTimer t;
            t.start();
            QVideoFrame frame;
            QString err;
            if (mode.format == vp::DsFormat::MJPEG)
                frame = decoder.decode(work.data(), work.size(), &err);
            else
                frame = rawFrame(work.data(), work.size(), mode);
            if (!frame.isValid()) {
                if (!err.isEmpty()) {
                    std::lock_guard<std::mutex> lock(status_mutex);
                    error = err;
                }
                continue;
            }
            const qint64 now_ms = clock.elapsed();
            frame.setStartTime(now_ms * 1000);
            frame.setEndTime(now_ms * 1000 + qint64(1e6 / std::max(1.0, mode.fps)));
            q->deliver(frame);
            std::lock_guard<std::mutex> lock(status_mutex);
            decode_ms = decode_ms * 0.9 + t.nsecsElapsed() / 1e6 * 0.1;
            last_frame_ms = now_ms;
        }
    }

    DShowCapture *q;
    QString device_id, device_name, mode_key;
    QSize screen_size;
    std::thread graph_thread, decode_thread;
    std::mutex mutex;
    std::condition_variable cv;
    bool quit = false;
    std::vector<uint8_t> pending;
    vp::DsMode pending_mode;
    bool has_pending = false;
};

// ------------------------------------------------------------------------------------------------

DShowCapture::DShowCapture(QObject *parent)
    : QObject(parent)
    , m_frame_input(new QVideoFrameInput(this))
{
    auto *timer = new QTimer(this);
    timer->setInterval(250);
    connect(timer, &QTimer::timeout, this, &DShowCapture::publish);
    timer->start();
}

DShowCapture::~DShowCapture()
{
    stopEngine();
}

bool DShowCapture::available() const { return vp::DShowSource::compiledIn(); }

void DShowCapture::setEnabled(bool on)
{
    if (m_enabled == on) return;
    m_enabled = on;
    emit settingsChanged();
    scheduleRestart();
}

void DShowCapture::setDeviceId(const QString &id)
{
    if (m_device_id == id) return;
    m_device_id = id;
    emit settingsChanged();
    scheduleRestart();
}

void DShowCapture::setDeviceName(const QString &name)
{
    if (m_device_name == name) return;
    m_device_name = name;
    emit settingsChanged();
    scheduleRestart();
}

void DShowCapture::setModeKey(const QString &key)
{
    const QString k = key.isEmpty() ? QStringLiteral("auto") : key;
    if (m_mode_key == k) return;
    m_mode_key = k;
    emit settingsChanged();
    scheduleRestart();
}

void DShowCapture::setScreenSize(const QSize &s)
{
    if (m_screen == s) return;
    m_screen = s;
    emit settingsChanged();
    if (m_mode_key == QLatin1String("auto"))
        scheduleRestart();
}

QObject *DShowCapture::outputSink() const { return out_sink.data(); }

void DShowCapture::setOutputSink(QObject *obj)
{
    auto *s = qobject_cast<QVideoSink *>(obj);
    {
        QMutexLocker lock(&sink_mutex);
        if (out_sink == s) return;
        out_sink = s;
    }
    emit settingsChanged();
}

void DShowCapture::scheduleRestart()
{
    if (restart_pending)
        return;
    restart_pending = true;
    QTimer::singleShot(150, this, [this] {
        restart_pending = false;
        restart();
    });
}

void DShowCapture::stopEngine()
{
    if (!engine)
        return;
    engine->stop();
    delete engine;
    engine = nullptr;
}

void DShowCapture::restart()
{
    stopEngine();
    m_active = false;
    m_opening = false;
    m_current.clear();
    if (!m_enabled || !available() || (m_device_id.isEmpty() && m_device_name.isEmpty())) {
        emit statusChanged();
        return;
    }
    m_opening = true;
    m_error.clear();
    emit statusChanged();
    engine = new Engine(this, m_device_id, m_device_name, m_mode_key, m_screen);
    engine->start();
}

void DShowCapture::deliver(const QVideoFrame &frame)
{
    {
        QMutexLocker lock(&sink_mutex);
        if (out_sink)
            out_sink->setVideoFrame(frame);
    }
    {
        QMutexLocker lock(&last_mutex);
        last_frame = frame;
    }
    // the recorder input lives on the GUI thread
    QPointer<QVideoFrameInput> input(m_frame_input);
    QMetaObject::invokeMethod(m_frame_input, [input, frame] {
        if (input && input->captureSession())
            input->sendVideoFrame(frame);
    }, Qt::QueuedConnection);
}

bool DShowCapture::saveSnapshot(const QString &path)
{
    QVideoFrame frame;
    {
        QMutexLocker lock(&last_mutex);
        frame = last_frame;
    }
    if (!frame.isValid())
        return false;
    const QImage img = frame.toImage();
    return !img.isNull() && img.save(path);
}

void DShowCapture::publish()
{
    if (!engine) {
        if (m_active) {
            m_active = false;
            emit statusChanged();
        }
        return;
    }
    bool opening, modes_ready, active;
    QString error, auto_key;
    QVariantList modes;
    QVariantMap current;
    double fps, ms;
    {
        std::lock_guard<std::mutex> lock(engine->status_mutex);
        opening = engine->opening;
        modes_ready = engine->modes_ready;
        error = engine->error;
        modes = engine->modes;
        auto_key = engine->auto_key;
        current = engine->current;
        const qint64 now = engine->clock.elapsed();
        while (!engine->sample_times.empty() && now - engine->sample_times.front() > 1000)
            engine->sample_times.pop_front();
        fps = double(engine->sample_times.size());
        ms = engine->decode_ms;
        active = engine->last_frame_ms >= 0 && now - engine->last_frame_ms < 1500;
    }
    if (modes_ready && (modes != m_modes || auto_key != m_auto_key)) {
        m_modes = modes;
        m_auto_key = auto_key;
        emit modesChanged();
    }
    const bool changed = opening != m_opening || error != m_error || current != m_current || active != m_active
        || std::abs(fps - m_device_fps) > 0.5 || std::abs(ms - m_decode_ms) > 0.1;
    m_opening = opening;
    m_error = error;
    m_current = current;
    m_active = active;
    m_device_fps = fps;
    m_decode_ms = ms;
    if (changed)
        emit statusChanged();
}
