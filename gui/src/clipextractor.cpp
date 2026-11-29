// VektorPlay: cut clips out of the rolling recording without re-encoding. See clipextractor.h.
#include "clipextractor.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QUrl>
#include <QDesktopServices>
#include <QProcess>
#include <QPointer>
#include <QtConcurrent/QtConcurrentRun>
#include <QFutureWatcher>

extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/mathematics.h>
}

#include <algorithm>
#include <limits>
#include <vector>

namespace {

struct Segment
{
    QString path;
    qint64 from_us = 0;
    qint64 to_us = std::numeric_limits<qint64>::max();
};

QString averr(int err)
{
    char buf[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(err, buf, sizeof(buf));
    return QString::fromUtf8(buf);
}

struct OutStream
{
    int index = -1;
    int64_t last_dts = std::numeric_limits<int64_t>::min();
};

QString remux(const std::vector<Segment> &segments, const QString &out_path)
{
    if (segments.empty())
        return QStringLiteral("nothing to save");

    AVFormatContext *octx = nullptr;
    const QByteArray out_utf8 = out_path.toUtf8();
    int r = avformat_alloc_output_context2(&octx, nullptr, "mp4", out_utf8.constData());
    if (r < 0 || !octx)
        return QStringLiteral("cannot create MP4: %1").arg(averr(r));

    OutStream out_video, out_audio;
    bool header_written = false;
    int64_t offset_us = 0;     // where the current segment starts on the output timeline
    int64_t written_end_us = 0;
    QString error;

    for (const Segment &seg : segments) {
        AVFormatContext *ictx = nullptr;
        const QByteArray in_utf8 = seg.path.toUtf8();
        r = avformat_open_input(&ictx, in_utf8.constData(), nullptr, nullptr);
        if (r < 0) {
            error = QStringLiteral("cannot open %1: %2").arg(seg.path, averr(r));
            break;
        }
        if ((r = avformat_find_stream_info(ictx, nullptr)) < 0) {
            error = QStringLiteral("cannot read %1: %2").arg(seg.path, averr(r));
            avformat_close_input(&ictx);
            break;
        }
        const int in_v = av_find_best_stream(ictx, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
        const int in_a = av_find_best_stream(ictx, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
        if (in_v < 0) {
            error = QStringLiteral("no video in %1").arg(seg.path);
            avformat_close_input(&ictx);
            break;
        }

        if (!header_written) {
            auto add = [&](int in_index, OutStream &os) -> bool {
                if (in_index < 0)
                    return true;
                AVStream *is = ictx->streams[in_index];
                AVStream *ost = avformat_new_stream(octx, nullptr);
                if (!ost || avcodec_parameters_copy(ost->codecpar, is->codecpar) < 0)
                    return false;
                ost->codecpar->codec_tag = 0;
                if (ost->codecpar->codec_id == AV_CODEC_ID_HEVC)
                    ost->codecpar->codec_tag = MKTAG('h', 'v', 'c', '1'); // plays in Windows / QuickTime
                ost->time_base = is->time_base;
                os.index = ost->index;
                return true;
            };
            if (!add(in_v, out_video) || !add(in_a, out_audio)) {
                error = QStringLiteral("cannot set up output streams");
                avformat_close_input(&ictx);
                break;
            }
            if (!(octx->oformat->flags & AVFMT_NOFILE)) {
                if ((r = avio_open(&octx->pb, out_utf8.constData(), AVIO_FLAG_WRITE)) < 0) {
                    error = QStringLiteral("cannot write %1: %2").arg(out_path, averr(r));
                    avformat_close_input(&ictx);
                    break;
                }
            }
            AVDictionary *opts = nullptr;
            av_dict_set(&opts, "movflags", "+faststart", 0);
            r = avformat_write_header(octx, &opts);
            av_dict_free(&opts);
            if (r < 0) {
                error = QStringLiteral("cannot write MP4 header: %1").arg(averr(r));
                avformat_close_input(&ictx);
                break;
            }
            header_written = true;
        }

        // Single pass: keep everything since the last video key frame until the wanted start
        // time is reached, then start copying from that key frame.
        std::vector<AVPacket *> gop;
        int64_t key_us = AV_NOPTS_VALUE;   // input time of the key frame we start from
        bool started = false;
        bool video_done = false;
        int64_t seg_end_us = 0;
        AVPacket *pkt = av_packet_alloc();

        // Frame duration for packets without one (the recorder often leaves it at 0), so the
        // next segment starts one frame after the last one instead of on top of it.
        int64_t frame_us = 16667;
        {
            const AVRational fr = ictx->streams[in_v]->avg_frame_rate.num > 0 ? ictx->streams[in_v]->avg_frame_rate : ictx->streams[in_v]->r_frame_rate;
            if (fr.num > 0 && fr.den > 0)
                frame_us = std::clamp<int64_t>(av_rescale(AV_TIME_BASE, fr.den, fr.num), 4000, 100000);
        }

        auto pkt_us = [&](const AVPacket *p) -> int64_t {
            const int64_t ts = p->pts != AV_NOPTS_VALUE ? p->pts : p->dts;
            if (ts == AV_NOPTS_VALUE)
                return AV_NOPTS_VALUE;
            return av_rescale_q(ts, ictx->streams[p->stream_index]->time_base, AV_TIME_BASE_Q);
        };

        auto write = [&](AVPacket *p) -> bool {
            const bool is_video = p->stream_index == in_v;
            OutStream &os = is_video ? out_video : out_audio;
            if (os.index < 0)
                return true;
            AVStream *is = ictx->streams[p->stream_index];
            AVStream *ost = octx->streams[os.index];
            const int64_t base = av_rescale_q(key_us, AV_TIME_BASE_Q, is->time_base);
            const int64_t off = av_rescale_q(offset_us, AV_TIME_BASE_Q, is->time_base);
            if (p->pts != AV_NOPTS_VALUE)
                p->pts = p->pts - base + off;
            if (p->dts != AV_NOPTS_VALUE)
                p->dts = p->dts - base + off;
            av_packet_rescale_ts(p, is->time_base, ost->time_base);
            if (p->dts != AV_NOPTS_VALUE) {
                if (os.last_dts != std::numeric_limits<int64_t>::min() && p->dts <= os.last_dts) {
                    const int64_t fix = os.last_dts + 1 - p->dts;
                    p->dts += fix;
                    if (p->pts != AV_NOPTS_VALUE)
                        p->pts = std::max(p->pts + fix, p->dts);
                }
                os.last_dts = p->dts;
            }
            if (p->pts != AV_NOPTS_VALUE) {
                int64_t end = av_rescale_q(p->pts + p->duration, ost->time_base, AV_TIME_BASE_Q);
                if (p->duration <= 0 && is_video)
                    end += frame_us;
                seg_end_us = std::max(seg_end_us, end);
            }
            p->stream_index = os.index;
            p->pos = -1;
            const int wr = av_interleaved_write_frame(octx, p);
            return wr >= 0;
        };

        while (av_read_frame(ictx, pkt) >= 0) { // a file that is still being written just ends early
            const bool is_video = pkt->stream_index == in_v;
            const bool is_audio = pkt->stream_index == in_a;
            if (!is_video && !is_audio) {
                av_packet_unref(pkt);
                continue;
            }
            const int64_t t = pkt_us(pkt);

            if (!started) {
                if (is_video && (pkt->flags & AV_PKT_FLAG_KEY) && t != AV_NOPTS_VALUE && t <= seg.from_us) {
                    for (AVPacket *g : gop)
                        av_packet_free(&g);
                    gop.clear();
                    key_us = t;
                }
                if (key_us == AV_NOPTS_VALUE && is_video && (pkt->flags & AV_PKT_FLAG_KEY) && t != AV_NOPTS_VALUE)
                    key_us = t; // first key frame comes after the wanted start: begin there
                if (key_us != AV_NOPTS_VALUE)
                    gop.push_back(av_packet_clone(pkt));
                av_packet_unref(pkt);
                if (key_us != AV_NOPTS_VALUE && t != AV_NOPTS_VALUE && t >= seg.from_us) {
                    started = true;
                    for (AVPacket *g : gop) {
                        const int64_t gt = pkt_us(g);
                        const bool keep = g->stream_index == in_v || (gt != AV_NOPTS_VALUE && gt >= key_us);
                        if (keep && !write(g)) {
                            error = QStringLiteral("write failed");
                            break;
                        }
                    }
                    for (AVPacket *g : gop)
                        av_packet_free(&g);
                    gop.clear();
                    if (!error.isEmpty())
                        break;
                }
                continue;
            }

            if (t != AV_NOPTS_VALUE && t > seg.to_us) {
                if (is_video)
                    video_done = true;
                av_packet_unref(pkt);
                if (video_done && (in_a < 0 || is_audio))
                    break;
                continue;
            }
            if (is_audio && t != AV_NOPTS_VALUE && t < key_us) {
                av_packet_unref(pkt);
                continue;
            }
            if (!write(pkt)) {
                av_packet_unref(pkt);
                error = QStringLiteral("write failed");
                break;
            }
            av_packet_unref(pkt);
        }
        for (AVPacket *g : gop)
            av_packet_free(&g);
        av_packet_free(&pkt);
        avformat_close_input(&ictx);
        if (!error.isEmpty())
            break;

        written_end_us = std::max(written_end_us, seg_end_us);
        offset_us = written_end_us; // next segment continues right after this one
    }

    if (header_written)
        av_write_trailer(octx);
    if (octx && !(octx->oformat->flags & AVFMT_NOFILE))
        avio_closep(&octx->pb);
    avformat_free_context(octx);

    if (error.isEmpty() && written_end_us <= 0)
        error = QStringLiteral("the recording is still empty, try again in a moment");
    if (!error.isEmpty())
        QFile::remove(out_path);
    return error;
}

std::vector<Segment> parseSegments(const QVariantList &list)
{
    std::vector<Segment> out;
    for (const QVariant &v : list) {
        const QVariantMap m = v.toMap();
        Segment s;
        s.path = m.value(QStringLiteral("path")).toString();
        s.from_us = qint64(std::max(0.0, m.value(QStringLiteral("fromMs")).toDouble()) * 1000.0);
        const double to = m.value(QStringLiteral("toMs"), -1).toDouble();
        if (to >= 0)
            s.to_us = qint64(to * 1000.0);
        if (!s.path.isEmpty() && QFileInfo::exists(s.path))
            out.push_back(s);
    }
    return out;
}

} // namespace

ClipExtractor::ClipExtractor(QObject *parent)
    : QObject(parent)
{
}

QString ClipExtractor::extractBlocking(const QVariantList &segments, const QString &outPath)
{
    QDir().mkpath(QFileInfo(outPath).absolutePath());
    return remux(parseSegments(segments), outPath);
}

void ClipExtractor::extract(const QVariantList &segments, const QString &outPath)
{
    if (is_busy) {
        emit finished(false, outPath, tr("A clip is already being saved"));
        return;
    }
    is_busy = true;
    emit busyChanged();
    auto *watcher = new QFutureWatcher<QString>(this);
    connect(watcher, &QFutureWatcher<QString>::finished, this, [this, watcher, outPath]() {
        const QString err = watcher->result();
        watcher->deleteLater();
        is_busy = false;
        emit busyChanged();
        emit finished(err.isEmpty(), outPath, err);
    });
    watcher->setFuture(QtConcurrent::run([segments, outPath]() { return extractBlocking(segments, outPath); }));
}

QString ClipExtractor::tempDir() const
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/capture-replay");
    QDir().mkpath(dir);
    return dir;
}

void ClipExtractor::removeFile(const QString &path) const
{
    if (!path.isEmpty())
        QFile::remove(path);
}

void ClipExtractor::clearTempDir() const
{
    QDir dir(tempDir());
    for (const QString &f : dir.entryList({ QStringLiteral("*.mkv"), QStringLiteral("*.mp4") }, QDir::Files))
        dir.remove(f);
}

QString ClipExtractor::localPath(const QUrl &url) const
{
    return url.isLocalFile() ? url.toLocalFile() : url.toString();
}

void ClipExtractor::showInFolder(const QString &path) const
{
#ifdef Q_OS_WIN
    QProcess::startDetached(QStringLiteral("explorer.exe"), { QStringLiteral("/select,"), QDir::toNativeSeparators(path) });
#else
    QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).absolutePath()));
#endif
}
