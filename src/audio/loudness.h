#pragma once

#include <QMetaType>

#include <limits>
#include <memory>
#include <span>

namespace somium {

struct LoudnessFrame {
    double momentary = std::numeric_limits<double>::quiet_NaN();
    double shortTerm = std::numeric_limits<double>::quiet_NaN();
    double integrated = std::numeric_limits<double>::quiet_NaN();
    double range = std::numeric_limits<double>::quiet_NaN();
    double truePeak = std::numeric_limits<double>::quiet_NaN();
    double correlation = std::numeric_limits<double>::quiet_NaN();
    bool rangeStable = false;
};

class LoudnessMeter
{
public:
    LoudnessMeter(int sampleRate, int channels, quint32 speakerMask = 0);
    ~LoudnessMeter();

    void add(std::span<const float> interleaved);
    LoudnessFrame snapshot() const;
    LoudnessFrame finish();

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace somium

Q_DECLARE_METATYPE(somium::LoudnessFrame)
