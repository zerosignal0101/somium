#pragma once

#include <QStringList>

#include <array>
#include <functional>
#include <optional>

namespace somium {

struct AcousticFeatures
{
    std::array<double, 8> bands{};
    double durationSeconds = 0;
    double loudness = -100;
    double centroidHz = 0;
    bool loopable = false;
};

std::optional<AcousticFeatures> analyzeAcoustics(const QString &path, const std::function<bool()> &canceled = {});
QStringList acousticKeywords(const AcousticFeatures &features);
double acousticDistance(const AcousticFeatures &reference, const AcousticFeatures &candidate);

} // namespace somium
