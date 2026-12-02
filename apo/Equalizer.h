#pragma once

#include <array>
#include <cmath>
#include <cstdint>

namespace g321
{
constexpr std::array frequencies{31, 62, 125, 250, 500, 1000, 2000, 4000, 8000, 16000};
constexpr std::size_t maxChannels = 32;
constexpr double bandQ = 1.4;

// REG_BINARY, little endian. Gains are in hundredths of a decibel.
struct Settings
{
    std::int32_t version = 1;
    std::int32_t preamp = 0;
    std::array<std::int32_t, frequencies.size()> bands{};

    bool operator==(const Settings&) const = default;

    bool valid() const
    {
        if (version != 1 || preamp < -1800 || preamp > 1200)
            return false;
        for (const auto band : bands)
            if (band < -1200 || band > 1200)
                return false;
        return true;
    }
};
static_assert(sizeof(Settings) == 48);

struct Biquad
{
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;

    static Biquad peak(double hz, double sampleRate, double db)
    {
        if (db == 0 || hz >= sampleRate / 2)
            return {};

        constexpr double pi = 3.14159265358979323846;
        const double angle = 2 * pi * hz / sampleRate;
        const double alpha = std::sin(angle) / (2 * bandQ);
        const double amplitude = std::pow(10., db / 40);
        const double a0 = 1 + alpha / amplitude;
        const double cosine = -2 * std::cos(angle);
        return {(1 + alpha * amplitude) / a0, cosine / a0, (1 - alpha * amplitude) / a0,
            cosine / a0, (1 - alpha / amplitude) / a0};
    }
};

struct Curve
{
    double preamp = 1;
    std::array<Biquad, frequencies.size()> bands{};

    static Curve from(const Settings& settings, double sampleRate)
    {
        Curve curve;
        curve.preamp = std::pow(10., settings.preamp / 2000.);
        for (std::size_t i = 0; i < frequencies.size(); ++i)
            curve.bands[i] = Biquad::peak(frequencies[i], sampleRate, settings.bands[i] / 100.);
        return curve;
    }
};

class FilterBank
{
    struct State { double first = 0, second = 0; };
    std::array<std::array<State, maxChannels>, frequencies.size()> state{};
    Curve curve;

public:
    void reset(const Curve& updated)
    {
        curve = updated;
        clear();
    }

    void clear() { state = {}; }

    double process(double sample, std::size_t channel)
    {
        double value = sample * curve.preamp;
        for (std::size_t i = 0; i < curve.bands.size(); ++i)
        {
            const auto& c = curve.bands[i];
            if (c.b0 == 1 && c.b1 == 0 && c.b2 == 0 && c.a1 == 0 && c.a2 == 0)
                continue;
            auto& s = state[i][channel];
            const double output = c.b0 * value + s.first;
            s.first = suppressDenormal(c.b1 * value - c.a1 * output + s.second);
            s.second = suppressDenormal(c.b2 * value - c.a2 * output);
            value = output;
        }
        return value;
    }

private:
    static double suppressDenormal(double value) { return std::abs(value) < 1e-24 ? 0 : value; }
};
}
