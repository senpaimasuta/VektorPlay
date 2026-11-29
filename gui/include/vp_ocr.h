// VektorPlay: on-screen text recognition (OCR) for the in-game translator.
// Windows uses the built-in Windows.Media.Ocr engine (no download, runs on the CPU in ~50-150 ms
// per 1080p frame). Other platforms use Tesseract when available (development builds).
#pragma once

#include <QImage>
#include <QRectF>
#include <QString>
#include <QVector>

namespace vp {

struct OcrLine
{
    QRectF rect;     // in source image pixels
    QString text;
    float confidence = 1.0f; // 0..1, 1 when the engine does not report it
};

struct OcrInfo
{
    bool available = false;
    QString engine;      // "Windows OCR", "Tesseract"
    QString language;    // e.g. "en-US"
    bool english = false;
    QString error;
};

// Thread-safe; may be called from worker threads.
OcrInfo ocrInfo();
QVector<OcrLine> recognizeText(const QImage &image, QString *error = nullptr);

// Windows: asks for admin rights and installs the English OCR language pack.
bool installEnglishOcr();

}
