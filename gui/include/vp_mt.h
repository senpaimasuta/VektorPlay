// VektorPlay: offline English -> Turkish machine translation (OPUS-MT via CTranslate2).
#pragma once

#include <QString>
#include <QStringList>
#include <memory>

namespace vp {

class OfflineTranslator
{
public:
    OfflineTranslator();
    ~OfflineTranslator();

    static bool compiledIn();
    // Files expected in dir: model.bin, config.json, shared_vocabulary.json, source.spm, target.spm
    bool load(const QString &dir, QString *error = nullptr);
    bool isLoaded() const;
    // Blocking; call from a worker thread. Returns one translation per input (empty on failure).
    QStringList translate(const QStringList &texts, QString *error = nullptr);

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

}
