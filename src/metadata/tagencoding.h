#pragma once

#include "storage/preferences.h"

#include <QByteArrayView>
#include <QString>

namespace somium {

struct DecodedTag
{
    QString text;
    bool replaced = false;
};

TagEncoding tagEncodingForFile(const Preferences &preferences, const QString &filePath);
DecodedTag decodeTag(QByteArrayView data, TagEncoding fallback, QStringView cjkLanguage);

} // namespace somium
