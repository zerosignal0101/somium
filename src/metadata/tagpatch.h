#pragma once

#include <QByteArray>

namespace somium {

struct TagPatch
{
    qint64 offset;
    qint64 length;
    QByteArray bytes;
};

} // namespace somium
