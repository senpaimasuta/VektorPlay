// VektorPlay: offline English -> Turkish machine translation (OPUS-MT via CTranslate2).
#include "vp_mt.h"

#include <QDir>
#include <QMutex>
#include <QThread>
#include <QDebug>
#include <algorithm>

#ifdef VP_HAVE_CT2
#include <ctranslate2/translator.h>
#include <sentencepiece_processor.h>
#endif

namespace vp {

struct OfflineTranslator::Impl
{
#ifdef VP_HAVE_CT2
    std::unique_ptr<ctranslate2::Translator> translator;
    sentencepiece::SentencePieceProcessor sp_src;
    sentencepiece::SentencePieceProcessor sp_tgt;
#endif
    QMutex mutex;
};

OfflineTranslator::OfflineTranslator() : d(new Impl) {}
OfflineTranslator::~OfflineTranslator() = default;

bool OfflineTranslator::compiledIn()
{
#ifdef VP_HAVE_CT2
    return true;
#else
    return false;
#endif
}

bool OfflineTranslator::isLoaded() const
{
#ifdef VP_HAVE_CT2
    return d->translator != nullptr;
#else
    return false;
#endif
}

bool OfflineTranslator::load(const QString &dir, QString *error)
{
#ifdef VP_HAVE_CT2
    QMutexLocker lock(&d->mutex);
    try {
        const QString native = QDir::toNativeSeparators(dir);
        auto st = d->sp_src.Load((dir + QStringLiteral("/source.spm")).toStdString());
        if (!st.ok())
            throw std::runtime_error("source.spm: " + st.ToString());
        st = d->sp_tgt.Load((dir + QStringLiteral("/target.spm")).toStdString());
        if (!st.ok())
            throw std::runtime_error("target.spm: " + st.ToString());
        ctranslate2::models::ModelLoader loader(native.toStdString());
        loader.device = ctranslate2::Device::CPU;
        loader.compute_type = ctranslate2::ComputeType::INT8;
        ctranslate2::ReplicaPoolConfig config;
        config.num_threads_per_replica = size_t(std::clamp(QThread::idealThreadCount() / 2, 2, 8));
        d->translator = std::make_unique<ctranslate2::Translator>(loader, config);
        return true;
    } catch (const std::exception &e) {
        d->translator.reset();
        if (error) *error = QString::fromUtf8(e.what());
        qWarning() << "Offline translator load failed:" << e.what();
        return false;
    }
#else
    Q_UNUSED(dir);
    if (error) *error = QStringLiteral("offline translation is not included in this build");
    return false;
#endif
}

QStringList OfflineTranslator::translate(const QStringList &texts, QString *error)
{
    QStringList out;
#ifdef VP_HAVE_CT2
    QMutexLocker lock(&d->mutex);
    if (!d->translator) {
        if (error) *error = QStringLiteral("model not loaded");
        for (int i = 0; i < texts.size(); ++i) out << QString();
        return out;
    }
    try {
        std::vector<std::vector<std::string>> batch;
        batch.reserve(texts.size());
        for (const QString &t : texts) {
            std::vector<std::string> pieces;
            d->sp_src.Encode(t.toStdString(), &pieces);
            if (pieces.size() > 200)
                pieces.resize(200);
            pieces.emplace_back("</s>");
            batch.push_back(std::move(pieces));
        }
        ctranslate2::TranslationOptions opts;
        opts.beam_size = 2;
        opts.max_decoding_length = 256;
        opts.repetition_penalty = 1.1f;
        const auto results = d->translator->translate_batch(batch, opts, 16);
        for (const auto &r : results) {
            std::string text;
            d->sp_tgt.Decode(r.output(), &text);
            out << QString::fromStdString(text).trimmed();
        }
    } catch (const std::exception &e) {
        if (error) *error = QString::fromUtf8(e.what());
        out.clear();
        for (int i = 0; i < texts.size(); ++i) out << QString();
    }
#else
    if (error) *error = QStringLiteral("offline translation is not included in this build");
    for (int i = 0; i < texts.size(); ++i) out << QString();
#endif
    return out;
}

}
