#pragma once

#include "PluginProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace pico2vibe::test {

constexpr double kPiD = 3.14159265358979323846;

class SimPlayHead final : public juce::AudioPlayHead {
public:
    Optional<PositionInfo> getPosition() const override {
        return available ? Optional<PositionInfo>(position) : Optional<PositionInfo>();
    }

    void set(double bpm, double ppq, bool playing, bool looping = false) {
        position = {};
        position.setBpm(bpm);
        position.setPpqPosition(ppq);
        position.setIsPlaying(playing);
        position.setIsLooping(looping);
        available = true;
    }

    void setWithoutBpm(double ppq, bool playing) {
        position = {};
        position.setPpqPosition(ppq);
        position.setIsPlaying(playing);
        available = true;
    }

    void setWithoutPpq(double bpm, bool playing) {
        position = {};
        position.setBpm(bpm);
        position.setIsPlaying(playing);
        available = true;
    }

    void clear() {
        available = false;
    }

private:
    PositionInfo position {};
    bool available = false;
};

inline void require(bool condition, const std::string& message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

inline void requireNear(double actual, double expected, double tolerance, const std::string& message) {
    if (!std::isfinite(actual) || std::abs(actual - expected) > tolerance) {
        throw std::runtime_error(message + "; actual=" + std::to_string(actual)
                                 + ", expected=" + std::to_string(expected));
    }
}

inline void setParameter(Pico2VibeAudioProcessor& processor, const char* id, float value) {
    auto* param = processor.parameters.getParameter(id);
    require(param != nullptr, std::string("missing parameter: ") + id);
    param->setValueNotifyingHost(param->convertTo0to1(value));
}

inline float getParameterValue(Pico2VibeAudioProcessor& processor, const char* id) {
    auto* param = processor.parameters.getParameter(id);
    require(param != nullptr, std::string("missing parameter: ") + id);
    return param->convertFrom0to1(param->getValue());
}

struct StereoBuffer {
    std::vector<float> left;
    std::vector<float> right;
};

inline double circularPhaseDiff(double a, double b) {
    double d = std::fmod(std::abs(a - b), 1.0);
    if (d > 0.5) d = 1.0 - d;
    return d;
}

inline double relativeRmsDiffDb(const StereoBuffer& a, const StereoBuffer& b, std::size_t startSample) {
    require(a.left.size() == b.left.size() && a.right.size() == b.right.size(), "size mismatch in relativeRmsDiffDb");
    double errSq = 0.0;
    double refSq = 0.0;
    for (std::size_t i = startSample; i < a.left.size(); ++i) {
        require(std::isfinite(a.left[i]) && std::isfinite(a.right[i])
                    && std::isfinite(b.left[i]) && std::isfinite(b.right[i]),
                "non-finite sample in relativeRmsDiffDb at " + std::to_string(i));
        const double dl = static_cast<double>(a.left[i]) - static_cast<double>(b.left[i]);
        const double dr = static_cast<double>(a.right[i]) - static_cast<double>(b.right[i]);
        errSq += dl * dl + dr * dr;
        refSq += static_cast<double>(a.left[i]) * a.left[i]
               + static_cast<double>(a.right[i]) * a.right[i];
    }
    require(std::isfinite(errSq) && std::isfinite(refSq), "non-finite accumulator in relativeRmsDiffDb");
    if (errSq <= 0.0) {
        return -300.0;
    }
    const double ratio = std::sqrt(errSq / std::max(1.0e-30, refSq));
    return 20.0 * std::log10(std::max(1.0e-15, ratio));
}

inline void requireFiniteStereo(const StereoBuffer& buf, const std::string& context) {
    for (std::size_t i = 0; i < buf.left.size(); ++i) {
        require(std::isfinite(buf.left[i]) && std::isfinite(buf.right[i]),
                context + ": non-finite sample at " + std::to_string(i));
    }
}

}  // namespace pico2vibe::test
