// VektorPlay: capture -> (RTX VSR) -> preview (see videoenhancer.h).
#include "videoenhancer.h"
#include "vp_vsr.h"

#include <QVideoSink>
#include <QVideoFrameFormat>
#include <QImage>
#include <QElapsedTimer>
#include <QTimer>
#include <QDebug>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

struct SharedStatus
{
    QMutex mutex;
    bool initialised = false;
    bool available = false;
    bool nvidia = false;
    bool active = false;
    bool accepted = false;
    QString adapter;
    QString error;
    QSize source, inner, output;
    double process_ms = 0;
};

int even(int v) { return std::max(2, v & ~1); }

}

class VideoEnhancer::Worker : public QThread
{
public:
    explicit Worker(VideoEnhancer *owner) : q(owner) {}
    ~Worker() override { stop(); }

    SharedStatus status;
    std::atomic<bool> failed { false };

    void submit(const QVideoFrame &frame)
    {
        QMutexLocker lock(&mutex);
        pending = frame;
        has_pending = true;
        cond.wakeOne();
    }

    void stop()
    {
        if (!isRunning())
            return;
        {
            QMutexLocker lock(&mutex);
            quit_requested = true;
            cond.wakeAll();
        }
        wait();
    }

protected:
    void run() override
    {
        std::string err;
        const bool ok = vsr.init(&err);
        {
            QMutexLocker lock(&status.mutex);
            status.initialised = true;
            status.available = ok;
            status.nvidia = vsr.isNvidia();
            status.adapter = QString::fromStdString(vsr.adapterName());
            status.error = ok ? QString() : QString::fromStdString(err);
        }
        if (!ok) {
            failed = true;
            qWarning() << "RTX VSR unavailable:" << QString::fromStdString(err);
        }

        while (true) {
            QVideoFrame frame;
            {
                QMutexLocker lock(&mutex);
                while (!has_pending && !quit_requested)
                    cond.wait(&mutex);
                if (quit_requested)
                    break;
                frame = pending;
                pending = QVideoFrame();
                has_pending = false;
            }
            if (failed || q->m_mode.load() == 0) {
                q->deliver(frame);
                continue;
            }
            process(frame);
        }
    }

private:
    void process(const QVideoFrame &input)
    {
        QElapsedTimer t;
        t.start();
        QVideoFrame f = input;
        if (!f.map(QVideoFrame::ReadOnly)) {
            q->deliver(input);
            return;
        }
        vp::VsrInput in;
        QImage converted;
        const int w = even(f.width()), h = even(f.height());
        in.width = w;
        in.height = h;
        switch (f.pixelFormat()) {
        case QVideoFrameFormat::Format_NV12:
            in.format = vp::VsrFormat::NV12;
            in.planes[0] = f.bits(0); in.strides[0] = f.bytesPerLine(0);
            in.planes[1] = f.bits(1); in.strides[1] = f.bytesPerLine(1);
            break;
        case QVideoFrameFormat::Format_YUYV:
            in.format = vp::VsrFormat::YUY2;
            in.planes[0] = f.bits(0); in.strides[0] = f.bytesPerLine(0);
            break;
        case QVideoFrameFormat::Format_BGRA8888:
        case QVideoFrameFormat::Format_BGRX8888:
            in.format = vp::VsrFormat::BGRA;
            in.planes[0] = f.bits(0); in.strides[0] = f.bytesPerLine(0);
            break;
        case QVideoFrameFormat::Format_YUV420P:
        case QVideoFrameFormat::Format_YUV422P: {
            // planar YUV (DirectShow MJPEG path) -> NV12 for the video processor
            const bool is422 = f.pixelFormat() == QVideoFrameFormat::Format_YUV422P;
            nv12.resize(size_t(w) * h * 3 / 2);
            for (int y = 0; y < h; ++y)
                std::memcpy(nv12.data() + size_t(y) * w, f.bits(0) + size_t(y) * f.bytesPerLine(0), size_t(w));
            uint8_t *uv = nv12.data() + size_t(w) * h;
            for (int y = 0; y < h / 2; ++y) {
                const int src_row = is422 ? y * 2 : y;
                const uint8_t *u = f.bits(1) + size_t(src_row) * f.bytesPerLine(1);
                const uint8_t *v = f.bits(2) + size_t(src_row) * f.bytesPerLine(2);
                uint8_t *dst = uv + size_t(y) * w;
                for (int x = 0; x < w / 2; ++x) {
                    dst[2 * x] = u[x];
                    dst[2 * x + 1] = v[x];
                }
            }
            in.format = vp::VsrFormat::NV12;
            in.planes[0] = nv12.data(); in.strides[0] = w;
            in.planes[1] = uv; in.strides[1] = w;
            break;
        }
        case QVideoFrameFormat::Format_Jpeg:
            converted = QImage::fromData(f.bits(0), int(f.mappedBytes(0)), "JPG");
            break;
        default:
            break;
        }
        if (in.planes[0] == nullptr) {
            if (converted.isNull()) {
                f.unmap();
                converted = input.toImage();
            }
            if (converted.isNull()) {
                if (f.isMapped()) f.unmap();
                q->deliver(input);
                return;
            }
            converted = converted.convertToFormat(QImage::Format_ARGB32); // B,G,R,A in memory (little endian)
            in.format = vp::VsrFormat::BGRA;
            in.width = even(converted.width());
            in.height = even(converted.height());
            in.planes[0] = converted.constBits();
            in.strides[0] = int(converted.bytesPerLine());
        }

        // sizes
        const int mode = q->m_mode.load();
        QSize target;
        {
            QMutexLocker lock(&q->target_mutex);
            target = q->m_target;
        }
        if (!target.isValid() || target.width() < 64 || target.height() < 64)
            target = QSize(in.width, in.height);
        const double fit = std::min(double(target.width()) / in.width, double(target.height()) / in.height);
        int out_w = in.width, out_h = in.height;
        if (fit > 1.01) {
            out_w = even(int(std::lround(in.width * fit)));
            out_h = even(int(std::lround(in.height * fit)));
        }
        // keep the work reasonable: never above 4K
        if (out_w > 3840 || out_h > 2160) {
            const double s = std::min(3840.0 / out_w, 2160.0 / out_h);
            out_w = even(int(out_w * s));
            out_h = even(int(out_h * s));
        }
        int pre_w = in.width, pre_h = in.height;
        // RTX VSR needs the picture to be enlarged. When the screen is not bigger than the capture,
        // plain "RTX VSR" mode behaves like Smart SR (rebuild from a smaller picture).
        const bool screen_bigger = out_w > in.width + 1 || out_h > in.height + 1;
        if (mode == 2 || (mode == 1 && !screen_bigger)) {
            const double s = std::clamp(q->m_smart_scale.load(), 0.4, 0.95);
            pre_w = even(int(std::lround(in.width * s)));
            pre_h = even(int(std::lround(in.height * s)));
        }
        const bool upscales = out_w > pre_w + 1 || out_h > pre_h + 1;
        if (!upscales) {
            // RTX VSR only works when the picture is enlarged: nothing to do
            if (f.isMapped()) f.unmap();
            q->deliver(input);
            QMutexLocker lock(&status.mutex);
            status.active = false;
            status.source = QSize(in.width, in.height);
            status.inner = QSize(pre_w, pre_h);
            status.output = QSize(out_w, out_h);
            return;
        }

        vp::VsrParams params;
        params.pre_width = pre_w;
        params.pre_height = pre_h;
        params.out_width = out_w;
        params.out_height = out_h;
        params.super_resolution = true;
        params.compare = q->m_compare.load();
        std::string err;
        const bool ok = vsr.process(in, params, result, &err);
        if (f.isMapped()) f.unmap();
        if (!ok) {
            {
                QMutexLocker lock(&status.mutex);
                status.error = QString::fromStdString(err);
                status.active = false;
            }
            if (++consecutive_errors > 30)
                failed = true;   // give up and pass frames through
            q->deliver(input);
            return;
        }
        consecutive_errors = 0;

        QVideoFrameFormat fmt(QSize(result.width, result.height), QVideoFrameFormat::Format_BGRX8888);
        fmt.setColorRange(QVideoFrameFormat::ColorRange_Full);
        QVideoFrame out(fmt);
        if (out.map(QVideoFrame::WriteOnly)) {
            uchar *dst = out.bits(0);
            const int dst_stride = out.bytesPerLine(0);
            for (int y = 0; y < result.height; ++y)
                std::memcpy(dst + size_t(y) * dst_stride, result.bgra.data() + size_t(y) * result.stride, size_t(result.stride));
            out.unmap();
            out.setStartTime(input.startTime());
            out.setEndTime(input.endTime());
            q->deliver(out);
        } else {
            q->deliver(input);
        }

        const double ms = t.nsecsElapsed() / 1e6;
        QMutexLocker lock(&status.mutex);
        status.active = true;
        status.accepted = vsr.superResolutionAccepted();
        status.error.clear();
        status.source = QSize(in.width, in.height);
        status.inner = QSize(pre_w, pre_h);
        status.output = QSize(out_w, out_h);
        status.process_ms = status.process_ms * 0.9 + ms * 0.1;
    }

    VideoEnhancer *q;
    vp::D3D11Vsr vsr;
    vp::VsrOutput result;
    std::vector<uint8_t> nv12;
    int consecutive_errors = 0;
    QMutex mutex;
    QWaitCondition cond;
    QVideoFrame pending;
    bool has_pending = false;
    bool quit_requested = false;
};

// ------------------------------------------------------------------------------------------------

VideoEnhancer::VideoEnhancer(QObject *parent)
    : QObject(parent)
    , in_sink(new QVideoSink(this))
{
    connect(in_sink, &QVideoSink::videoFrameChanged, this, &VideoEnhancer::onFrame, Qt::DirectConnection);
    auto *timer = new QTimer(this);
    timer->setInterval(500);
    connect(timer, &QTimer::timeout, this, &VideoEnhancer::publishStatus);
    timer->start();
    m_available = vp::D3D11Vsr::compiledIn();
}

VideoEnhancer::~VideoEnhancer()
{
    disconnect(in_sink, nullptr, this, nullptr);
    if (worker) {
        worker->stop();
        delete worker;
        worker = nullptr;
    }
}

QObject *VideoEnhancer::inputSink() const { return in_sink; }
QObject *VideoEnhancer::outputSink() const { return out_sink.data(); }

void VideoEnhancer::setOutputSink(QObject *obj)
{
    auto *s = qobject_cast<QVideoSink *>(obj);
    {
        QMutexLocker lock(&sink_mutex);
        if (out_sink == s)
            return;
        out_sink = s;
    }
    emit outputSinkChanged();
}

void VideoEnhancer::setMode(int m)
{
    m = std::clamp(m, 0, 2);
    if (m_mode.load() == m)
        return;
    m_mode = m;
    if (m > 0 && vp::D3D11Vsr::compiledIn() && !worker) {
        worker = new Worker(this);
        worker->start(QThread::HighPriority);
    }
    emit settingsChanged();
    publishStatus();
}

void VideoEnhancer::setSmartScale(qreal s)
{
    s = std::clamp(s, 0.4, 0.95);
    if (std::abs(m_smart_scale.load() - s) < 1e-4)
        return;
    m_smart_scale = s;
    emit settingsChanged();
}

void VideoEnhancer::setTargetSize(const QSize &s)
{
    {
        QMutexLocker lock(&target_mutex);
        if (m_target == s)
            return;
        m_target = s;
    }
    emit settingsChanged();
}

void VideoEnhancer::setCompare(bool on)
{
    if (m_compare.load() == on)
        return;
    m_compare = on;
    emit settingsChanged();
}

void VideoEnhancer::deliver(const QVideoFrame &frame)
{
    QMutexLocker lock(&sink_mutex);
    if (out_sink)
        out_sink->setVideoFrame(frame);
}

void VideoEnhancer::onFrame(const QVideoFrame &frame)
{
    if (m_mode.load() == 0 || !worker || worker->failed.load()) {
        deliver(frame);
        return;
    }
    worker->submit(frame);
}

void VideoEnhancer::publishStatus()
{
    bool available = vp::D3D11Vsr::compiledIn(), nvidia = false, active = false, accepted = false;
    QString adapter, error;
    QSize source, inner, output;
    double ms = 0;
    if (worker) {
        QMutexLocker lock(&worker->status.mutex);
        if (worker->status.initialised)
            available = worker->status.available;
        nvidia = worker->status.nvidia;
        active = worker->status.active && m_mode.load() > 0 && !worker->failed.load();
        accepted = worker->status.accepted;
        adapter = worker->status.adapter;
        error = worker->status.error;
        source = worker->status.source;
        inner = worker->status.inner;
        output = worker->status.output;
        ms = worker->status.process_ms;
    }
    if (m_mode.load() == 0)
        active = false;
    const bool changed = available != m_available || nvidia != m_nvidia || active != m_active || accepted != m_accepted
        || adapter != m_adapter || error != m_error || source != m_source || inner != m_inner || output != m_output
        || std::abs(ms - m_process_ms) > 0.05;
    m_available = available;
    m_nvidia = nvidia;
    m_active = active;
    m_accepted = accepted;
    m_adapter = adapter;
    m_error = error;
    m_source = source;
    m_inner = inner;
    m_output = output;
    m_process_ms = ms;
    if (changed)
        emit statusChanged();
}
