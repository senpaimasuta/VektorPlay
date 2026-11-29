// VektorPlay: live frame statistics (see framestats.h).
#include "framestats.h"

#include <QVideoSink>
#include <QVideoFrame>
#include <QVideoFrameFormat>
#include <QQuickWindow>
#include <algorithm>
#include <cmath>
#include <vector>

static constexpr qint64 kWindowUs = 10'000'000;   // statistics over the last 10 s
static constexpr int kHistory = 120;

FrameStats::FrameStats(QObject *parent)
    : QObject(parent)
{
    clock.start();
    swap_clock.start();
    timer.setInterval(250);
    connect(&timer, &QTimer::timeout, this, &FrameStats::publish);
    timer.start();
}

QObject *FrameStats::videoSink() const { return sink.data(); }

void FrameStats::setVideoSink(QObject *obj)
{
    auto *s = qobject_cast<QVideoSink *>(obj);
    if (sink == s)
        return;
    if (sink)
        disconnect(sink, nullptr, this, nullptr);
    sink = s;
    if (sink)
        connect(sink, &QVideoSink::videoFrameChanged, this, &FrameStats::onFrame, Qt::DirectConnection);
    emit videoSinkChanged();
}

QObject *FrameStats::window() const { return win.data(); }

void FrameStats::setWindow(QObject *obj)
{
    auto *w = qobject_cast<QQuickWindow *>(obj);
    if (win == w)
        return;
    if (win)
        disconnect(win, nullptr, this, nullptr);
    win = w;
    // afterRendering is emitted for every rendered frame, also when the scene is rendered
    // through QQuickRenderControl (the main window renders that way, so frameSwapped never fires)
    if (win)
        connect(win, &QQuickWindow::afterRendering, this, [this] { swaps.fetch_add(1, std::memory_order_relaxed); }, Qt::DirectConnection);
    emit windowChanged();
}

void FrameStats::setRunning(bool on)
{
    if (is_running == on)
        return;
    is_running = on;
    if (on)
        timer.start();
    else
        timer.stop();
    emit runningChanged();
}

void FrameStats::onFrame(const QVideoFrame &frame)
{
    if (!frame.isValid())
        return;
    QMutexLocker lock(&mutex);
    const qint64 now = clock.nsecsElapsed() / 1000;
    stamps_us.push_back(now);
    while (!stamps_us.empty() && now - stamps_us.front() > kWindowUs)
        stamps_us.pop_front();
    last_size = frame.size();
    last_format = int(frame.pixelFormat());
}

void FrameStats::publish()
{
    std::vector<qint64> stamps;
    QSize size;
    int format;
    {
        QMutexLocker lock(&mutex);
        const qint64 now = clock.nsecsElapsed() / 1000;
        while (!stamps_us.empty() && now - stamps_us.front() > kWindowUs)
            stamps_us.pop_front();
        stamps.assign(stamps_us.begin(), stamps_us.end());
        size = last_size;
        format = last_format;
    }

    // render rate of the window
    const qint64 swap_ms = swap_clock.restart();
    m_render_fps = swap_ms > 0 ? swaps.exchange(0) * 1000.0 / swap_ms : 0;

    std::vector<double> intervals;
    for (size_t i = 1; i < stamps.size(); ++i)
        intervals.push_back((stamps[i] - stamps[i - 1]) / 1000.0);

    if (intervals.size() < 2) {
        m_fps = m_frame_ms = m_jitter = 0;
        m_dropped = 0;
        m_history.clear();
    } else {
        // frame rate: frames that arrived during the last second
        const qint64 last = stamps.back();
        const qint64 newest = clock.nsecsElapsed() / 1000;
        int in_last_second = 0;
        for (auto it = stamps.rbegin(); it != stamps.rend() && newest - *it < 1'000'000; ++it)
            ++in_last_second;
        Q_UNUSED(last);
        m_fps = in_last_second;
        m_frame_ms = m_fps > 0 ? 1000.0 / m_fps : 0;
        const size_t recent = std::min<size_t>(intervals.size(), size_t(std::max(2, in_last_second)));

        // jitter: standard deviation of the interval over the last second
        double var = 0;
        for (size_t i = intervals.size() - recent; i < intervals.size(); ++i)
            var += (intervals[i] - m_frame_ms) * (intervals[i] - m_frame_ms);
        m_jitter = std::sqrt(var / recent);

        // dropped frames: gaps longer than 1.6x the median interval, over the last 10 s
        std::vector<double> sorted = intervals;
        std::nth_element(sorted.begin(), sorted.begin() + sorted.size() / 2, sorted.end());
        const double median = sorted[sorted.size() / 2];
        int dropped = 0;
        for (double v : intervals)
            if (median >= 2.0 && v > median * 1.6)
                dropped += std::max(1, int(std::lround(v / median)) - 1);
        m_dropped = dropped;

        m_history.clear();
        const size_t from = intervals.size() > size_t(kHistory) ? intervals.size() - kHistory : 0;
        for (size_t i = from; i < intervals.size(); ++i)
            m_history.append(intervals[i]);
    }
    m_size = size;
    m_format = format >= 0 ? QVideoFrameFormat::pixelFormatToString(QVideoFrameFormat::PixelFormat(format)) : QString();
    emit updated();
}
