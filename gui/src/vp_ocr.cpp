// VektorPlay: OCR backends (Windows.Media.Ocr on Windows, Tesseract elsewhere).
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Storage.Streams.h>
#endif

#include "vp_ocr.h"

#include <QDebug>
#include <QMutex>
#include <cstring>
#include <cmath>
#include <algorithm>

#if !defined(_WIN32) && defined(VP_HAVE_TESSERACT)
#include <tesseract/baseapi.h>
#include <tesseract/resultiterator.h>
#endif

namespace vp {

#ifdef _WIN32

namespace wocr = winrt::Windows::Media::Ocr;
namespace wimg = winrt::Windows::Graphics::Imaging;

static QString toQString(const winrt::hstring &s)
{
    return QString::fromWCharArray(s.c_str(), int(s.size()));
}

static void ensureApartment()
{
    thread_local bool done = false;
    if (done)
        return;
    done = true;
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
    } catch (...) {
        // already initialized on this thread (any mode works for the OCR engine off the UI thread)
    }
}

static wocr::OcrEngine createEngine(QString *language)
{
    try {
        winrt::Windows::Globalization::Language en(L"en-US");
        if (wocr::OcrEngine::IsLanguageSupported(en)) {
            auto e = wocr::OcrEngine::TryCreateFromLanguage(en);
            if (e) {
                if (language) *language = QStringLiteral("en-US");
                return e;
            }
        }
        // Any installed English variant (en-GB, ...)
        for (const auto &lang : wocr::OcrEngine::AvailableRecognizerLanguages()) {
            const QString tag = toQString(lang.LanguageTag());
            if (tag.startsWith(QLatin1String("en"))) {
                auto e = wocr::OcrEngine::TryCreateFromLanguage(lang);
                if (e) {
                    if (language) *language = tag;
                    return e;
                }
            }
        }
        auto e = wocr::OcrEngine::TryCreateFromUserProfileLanguages();
        if (e && language)
            *language = toQString(e.RecognizerLanguage().LanguageTag());
        return e;
    } catch (const winrt::hresult_error &err) {
        qWarning() << "Windows OCR init failed:" << toQString(err.message());
    }
    return nullptr;
}

OcrInfo ocrInfo()
{
    OcrInfo info;
    ensureApartment();
    QString lang;
    auto e = createEngine(&lang);
    info.engine = QStringLiteral("Windows OCR");
    info.available = bool(e);
    info.language = lang;
    info.english = lang.startsWith(QLatin1String("en"));
    if (!e)
        info.error = QStringLiteral("no OCR language installed");
    return info;
}

QVector<OcrLine> recognizeText(const QImage &image, QString *error)
{
    QVector<OcrLine> out;
    ensureApartment();
    thread_local wocr::OcrEngine engine = nullptr;
    if (!engine)
        engine = createEngine(nullptr);
    if (!engine) {
        if (error) *error = QStringLiteral("Windows OCR is not available");
        return out;
    }
    try {
        // Small game text is recognised better when slightly enlarged.
        const int max_dim = int(wocr::OcrEngine::MaxImageDimension());
        const int longest = std::max(image.width(), image.height());
        qreal scale = std::min<qreal>(1.33, qreal(max_dim) / qreal(std::max(1, longest)));
        QImage img = image;
        if (std::abs(scale - 1.0) > 0.01)
            img = image.scaled(qRound(image.width() * scale), qRound(image.height() * scale), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        img = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        const int w = img.width(), h = img.height();
        const uint32_t bytes = uint32_t(w) * uint32_t(h) * 4u;

        winrt::Windows::Storage::Streams::Buffer buf(bytes);
        buf.Length(bytes);
        uint8_t *dst = buf.data();
        for (int y = 0; y < h; ++y)
            std::memcpy(dst + size_t(y) * w * 4, img.constScanLine(y), size_t(w) * 4);
        wimg::SoftwareBitmap bmp(wimg::BitmapPixelFormat::Bgra8, w, h, wimg::BitmapAlphaMode::Premultiplied);
        bmp.CopyFromBuffer(buf);

        auto result = engine.RecognizeAsync(bmp).get();
        for (const auto &line : result.Lines()) {
            QRectF r;
            for (const auto &word : line.Words()) {
                const auto b = word.BoundingRect();
                r = r.united(QRectF(b.X / scale, b.Y / scale, b.Width / scale, b.Height / scale));
            }
            OcrLine l;
            l.rect = r;
            l.text = toQString(line.Text()).simplified();
            if (!l.text.isEmpty())
                out.push_back(l);
        }
    } catch (const winrt::hresult_error &err) {
        if (error) *error = toQString(err.message());
    } catch (const std::exception &e) {
        if (error) *error = QString::fromUtf8(e.what());
    }
    return out;
}

bool installEnglishOcr()
{
    const wchar_t *args = L"-NoProfile -WindowStyle Hidden -Command \"Add-WindowsCapability -Online -Name 'Language.OCR~~~en-US~0.0.1.0'\"";
    const auto r = reinterpret_cast<intptr_t>(ShellExecuteW(nullptr, L"runas", L"powershell.exe", args, nullptr, SW_HIDE));
    return r > 32;
}

#elif defined(VP_HAVE_TESSERACT)

OcrInfo ocrInfo()
{
    OcrInfo info;
    info.engine = QStringLiteral("Tesseract");
    tesseract::TessBaseAPI api;
    info.available = api.Init(nullptr, "eng", tesseract::OEM_LSTM_ONLY) == 0;
    info.language = QStringLiteral("en");
    info.english = info.available;
    if (!info.available)
        info.error = QStringLiteral("Tesseract English data not found");
    api.End();
    return info;
}

QVector<OcrLine> recognizeText(const QImage &image, QString *error)
{
    QVector<OcrLine> out;
    thread_local tesseract::TessBaseAPI *api = nullptr;
    if (!api) {
        api = new tesseract::TessBaseAPI();
        if (api->Init(nullptr, "eng", tesseract::OEM_LSTM_ONLY) != 0) {
            delete api;
            api = nullptr;
            if (error) *error = QStringLiteral("Tesseract English data not found");
            return out;
        }
        api->SetPageSegMode(tesseract::PSM_SPARSE_TEXT);
    }
    const qreal scale = image.width() <= 2600 ? 1.5 : 1.0;
    QImage gray = image.convertToFormat(QImage::Format_Grayscale8);
    // Tesseract expects dark text on a light background; game UIs are mostly the opposite
    qint64 sum = 0;
    for (int y = 0; y < gray.height(); y += 4) {
        const uchar *row = gray.constScanLine(y);
        for (int x = 0; x < gray.width(); x += 4) sum += row[x];
    }
    const qint64 samples = qint64((gray.height() + 3) / 4) * ((gray.width() + 3) / 4);
    if (samples > 0 && sum / samples < 128)
        gray.invertPixels();
    if (scale != 1.0)
        gray = gray.scaled(qRound(gray.width() * scale), qRound(gray.height() * scale), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    // Tesseract's page layout analysis often drops text on gradient / mixed backgrounds of full
    // screens, so recognise overlapping tiles and merge the results.
    const int W = gray.width(), H = gray.height();
    const int cols = W > 1400 ? 2 : 1, rows = H > 900 ? 2 : 1;
    const int ox = cols > 1 ? W / 12 : 0, oy = rows > 1 ? H / 12 : 0;
    for (int ty = 0; ty < rows; ++ty) {
        for (int tx = 0; tx < cols; ++tx) {
            const int x0 = std::max(0, tx * W / cols - ox), y0 = std::max(0, ty * H / rows - oy);
            const int x1 = std::min(W, (tx + 1) * W / cols + ox), y1 = std::min(H, (ty + 1) * H / rows + oy);
            const QImage tile = gray.copy(x0, y0, x1 - x0, y1 - y0);
            api->SetImage(tile.constBits(), tile.width(), tile.height(), 1, int(tile.bytesPerLine()));
            api->SetSourceResolution(96);
            if (api->Recognize(nullptr) != 0)
                continue;
            tesseract::ResultIterator *ri = api->GetIterator();
            if (!ri)
                continue;
            const auto level = tesseract::RIL_TEXTLINE;
            do {
                char *txt = ri->GetUTF8Text(level);
                if (!txt)
                    continue;
                int bx1, by1, bx2, by2;
                ri->BoundingBox(level, &bx1, &by1, &bx2, &by2);
                OcrLine l;
                l.text = QString::fromUtf8(txt).simplified();
                l.rect = QRectF((x0 + bx1) / scale, (y0 + by1) / scale, (bx2 - bx1) / scale, (by2 - by1) / scale);
                l.confidence = ri->Confidence(level) / 100.0f;
                delete[] txt;
                if (l.text.isEmpty())
                    continue;
                // drop duplicates from the overlap area (keep the more confident one)
                bool dup = false;
                for (OcrLine &o : out) {
                    const QRectF inter = o.rect.intersected(l.rect);
                    const qreal a = inter.width() * inter.height();
                    const qreal m = std::min(o.rect.width() * o.rect.height(), l.rect.width() * l.rect.height());
                    if (m > 0 && a / m > 0.5) {
                        if (l.confidence > o.confidence) o = l;
                        dup = true;
                        break;
                    }
                }
                if (!dup)
                    out.push_back(l);
            } while (ri->Next(level));
            delete ri;
        }
    }
    api->Clear();
    return out;
}

bool installEnglishOcr() { return false; }

#else

OcrInfo ocrInfo()
{
    OcrInfo info;
    info.error = QStringLiteral("no OCR engine in this build");
    return info;
}

QVector<OcrLine> recognizeText(const QImage &, QString *error)
{
    if (error) *error = QStringLiteral("no OCR engine in this build");
    return {};
}

bool installEnglishOcr() { return false; }

#endif

}
