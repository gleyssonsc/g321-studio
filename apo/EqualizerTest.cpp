#include "Equalizer.h"

#include <cstdio>

namespace
{
double measure(const g321::Settings& settings, int frequency, int sampleRate)
{
    auto filter = g321::FilterBank{};
    filter.reset(g321::Curve::from(settings, sampleRate));
    double inputEnergy = 0;
    double outputEnergy = 0;
    constexpr double tau = 6.28318530717958647692;
    for (int i = 0; i < sampleRate; ++i)
    {
        const double input = 0.04 * std::sin(tau * frequency * i / sampleRate);
        const double output = filter.process(input, 0);
        if (filter.process(0, 1) != 0)
            return NAN;
        if (i >= sampleRate / 2)
        {
            inputEnergy += input * input;
            outputEnergy += output * output;
        }
    }
    return 10 * std::log10(outputEnergy / inputEnergy);
}

bool check(const g321::Settings& settings, int frequency, int sampleRate, double expected)
{
    const auto db = measure(settings, frequency, sampleRate);
    if (std::abs(db - expected) < 0.025)
        return true;
    std::fprintf(stderr, "%d Hz at %d Hz: expected %.2f dB, measured %.4f dB\n",
        frequency, sampleRate, expected, db);
    return false;
}
}

int main()
{
    g321::Settings settings;
    bool passed = check(settings, 125, 48000, 0);
    settings.preamp = 1200;
    passed &= check(settings, 125, 48000, 12);
    settings.preamp = -1800;
    passed &= check(settings, 4000, 48000, -18);
    settings.preamp = 0;
    for (std::size_t band = 0; band < g321::frequencies.size(); ++band)
    {
        settings.bands[band] = 650;
        passed &= check(settings, g321::frequencies[band], 48000, 6.5);
        settings.bands[band] = -450;
        passed &= check(settings, g321::frequencies[band], 48000, -4.5);
        settings.bands[band] = 0;
    }
    settings.bands.back() = 1200;
    passed &= check(settings, 4000, 32000, 0);
    settings.bands.back() = 1201;
    passed &= !settings.valid();
    return passed ? 0 : 1;
}
