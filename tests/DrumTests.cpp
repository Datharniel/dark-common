#include "dark/drums/DrumKit.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <new>

namespace
{

/** Renders `seconds` of the kit; returns the peak of both channels, and checks every sample is finite. */
float renderPeak(dark::DrumKit& kit, double rate, double seconds, bool& finite)
{
    float peak = 0.0f;
    finite = true;
    const auto samples = (int) (rate * seconds);
    for (int i = 0; i < samples; ++i)
    {
        float l = 0.0f, r = 0.0f;
        kit.renderSample(l, r);
        if (! std::isfinite(l) || ! std::isfinite(r))
            finite = false;
        peak = std::max({ peak, std::abs(l), std::abs(r) });
    }
    return peak;
}

} // namespace

TEST_CASE("Drum kit: every piece sounds, stays finite and under full scale, and dies away", "[drums]")
{
    for (const double rate : { 44100.0, 48000.0, 96000.0 })
    {
        dark::DrumKit kit;
        kit.prepare(rate);
        REQUIRE(kit.isSilent());

        for (int v = 0; v < dark::numDrumVoices; ++v)
        {
            kit.reset();
            kit.trigger((dark::DrumVoice) v, 1.0f);
            REQUIRE_FALSE(kit.isSilent());

            bool finite = false;
            const auto peak = renderPeak(kit, rate, 0.25, finite);
            CHECK(finite);
            CHECK(peak > 0.02f);
            CHECK(peak < 1.5f); // a hit on its own peaks near full scale: the app sets the level and limits

            renderPeak(kit, rate, 20.0, finite); // cymbals ring for up to 15 s before -80 dB, then the room
            CHECK(kit.isSilent());
        }
    }
}

TEST_CASE("Drum kit: a softer hit is quieter, and a full kit hit at once stays bounded", "[drums]")
{
    constexpr double rate = 48000.0;
    dark::DrumKit kit;
    kit.prepare(rate);
    bool finite = false;

    kit.trigger(dark::DrumVoice::snare, 1.0f);
    const auto loud = renderPeak(kit, rate, 0.2, finite);
    kit.reset();
    kit.trigger(dark::DrumVoice::snare, 0.3f);
    const auto soft = renderPeak(kit, rate, 0.2, finite);
    CHECK(soft < loud * 0.6f);

    kit.reset();
    for (int v = 0; v < dark::numDrumVoices; ++v)
        kit.trigger((dark::DrumVoice) v, 1.0f);
    const auto all = renderPeak(kit, rate, 0.5, finite);
    CHECK(finite);
    CHECK(all < 6.0f); // the app's limiter takes it from there
}

TEST_CASE("Drum pattern: a new grid keeps every hit at its time", "[drums]")
{
    dark::DrumPattern p;
    p.set(dark::DrumPattern::groove, dark::DrumVoice::kick, 0, dark::DrumHit::accent);
    p.set(dark::DrumPattern::groove, dark::DrumVoice::snare, 4, dark::DrumHit::normal);  // beat 2 in 16ths
    p.set(dark::DrumPattern::groove, dark::DrumVoice::closedHat, 2, dark::DrumHit::ghost); // the "and" of 1
    p.resize(4, 2);
    CHECK(p.at(dark::DrumPattern::groove, dark::DrumVoice::kick, 0) == dark::DrumHit::accent);
    CHECK(p.at(dark::DrumPattern::groove, dark::DrumVoice::snare, 2) == dark::DrumHit::normal);
    CHECK(p.at(dark::DrumPattern::groove, dark::DrumVoice::closedHat, 1) == dark::DrumHit::ghost);
    CHECK(p.partIsEmpty(dark::DrumPattern::fill));
    p.resize(2, 2); // the bar gets shorter: the snare on beat 2 stays, nothing past the end
    CHECK(p.numSteps() == 4);
    CHECK(p.at(dark::DrumPattern::groove, dark::DrumVoice::snare, 2) == dark::DrumHit::normal);
}
