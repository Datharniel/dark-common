#include "dark/drums/DrumKit.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace dark
{

namespace
{
// The six square waves of the classic analog cymbal and hi-hat (Hz, before each piece's scale).
constexpr std::array<double, 6> metalFrequencies { 205.3, 304.4, 369.6, 522.7, 540.0, 800.0 };

constexpr float silentLevel = 1.0e-4f; // -80 dB: a hit below this is over
constexpr float roomOutput = 0.32f;
constexpr double roomDecaySeconds = 0.75;

std::array<DrumKit::Shape, numDrumVoices> makeShapes()
{
    std::array<DrumKit::Shape, numDrumVoices> s {};

    // Kick: a sine falling from about 165 Hz to 52 Hz, a beater click, a little thump of low noise.
    {
        auto& k = s[(size_t) DrumVoice::kick];
        k.toneHz = 52.0f;
        k.ratio = { 1.0f, 2.0f, 0.0f };
        k.level = { 1.0f, 0.06f, 0.0f };
        k.decay = { 0.30f, 0.05f, 0.1f };
        k.bend = 2.2f;
        k.bendDecay = 0.028f;
        k.noiseLevel = 0.10f;
        k.noiseDecay = 0.018f;
        k.noiseHighPass = 60.0f;
        k.noiseLowPass = 700.0f;
        k.clickLevel = 0.55f;
        k.clickHz = 3800.0f;
        k.clickDecay = 0.0035f;
        k.drive = 1.7f;
        k.gain = 0.95f;
        k.room = 0.04f;
    }

    // Snare: two head modes, a crack and the wires (high-passed noise with a long-ish tail).
    {
        auto& n = s[(size_t) DrumVoice::snare];
        n.toneHz = 188.0f;
        n.ratio = { 1.0f, 1.76f, 2.62f };
        n.level = { 0.55f, 0.32f, 0.10f };
        n.decay = { 0.075f, 0.05f, 0.03f };
        n.bend = 0.22f;
        n.bendDecay = 0.012f;
        n.noiseLevel = 0.62f;
        n.noiseDecay = 0.15f;
        n.noiseBurst = 0.55f;
        n.noiseBurstDecay = 0.012f;
        n.noiseHighPass = 1100.0f;
        n.noiseLowPass = 8500.0f;
        n.clickLevel = 0.35f;
        n.clickHz = 2600.0f;
        n.clickDecay = 0.003f;
        n.drive = 1.35f;
        n.gain = 0.85f;
        n.room = 0.24f;
    }

    // Hi-hats: the metal at its original pitch, very high, with some bright noise; the open one rings.
    for (const auto voice : { DrumVoice::closedHat, DrumVoice::openHat })
    {
        auto& h = s[(size_t) voice];
        const bool open = voice == DrumVoice::openHat;
        h.metalLevel = 0.55f;
        h.metalScale = 1.0f;
        h.metalDecay = open ? 0.42f : 0.045f;
        h.metalBurst = 0.5f;
        h.metalBurstDecay = 0.006f;
        h.metalBand = 10000.0f;
        h.metalQ = 1.1f;
        h.metalHighPass = 7000.0f;
        h.noiseLevel = 0.30f;
        h.noiseDecay = open ? 0.36f : 0.035f;
        h.noiseHighPass = 7500.0f;
        h.noiseLowPass = 15000.0f;
        h.gain = open ? 0.36f : 0.40f;
        h.pan = -0.35f;
        h.room = 0.08f;
    }

    // Ride: a bell (inharmonic partials), the stick's ping and a quiet wash.
    {
        auto& r = s[(size_t) DrumVoice::ride];
        r.toneHz = 705.0f;
        r.ratio = { 1.0f, 2.23f, 3.51f };
        r.level = { 0.10f, 0.08f, 0.05f };
        r.decay = { 0.9f, 0.6f, 0.35f };
        r.metalLevel = 0.30f;
        r.metalScale = 2.1f;
        r.metalDecay = 1.2f;
        r.metalBurst = 0.35f;
        r.metalBurstDecay = 0.03f;
        r.metalBand = 7800.0f;
        r.metalQ = 1.3f;
        r.metalHighPass = 4500.0f;
        r.noiseLevel = 0.12f;
        r.noiseDecay = 0.7f;
        r.noiseHighPass = 6000.0f;
        r.noiseLowPass = 13000.0f;
        r.clickLevel = 0.30f;
        r.clickHz = 6200.0f;
        r.clickDecay = 0.005f;
        r.gain = 0.40f;
        r.pan = 0.40f;
        r.room = 0.15f;
    }

    // Crash: a loud bright burst that settles into a long wash.
    {
        auto& c = s[(size_t) DrumVoice::crash];
        c.metalLevel = 0.38f;
        c.metalScale = 1.62f;
        c.metalDecay = 1.5f;
        c.metalBurst = 0.9f;
        c.metalBurstDecay = 0.06f;
        c.metalBand = 6500.0f;
        c.metalQ = 0.7f;
        c.metalHighPass = 3200.0f;
        c.noiseLevel = 0.50f;
        c.noiseDecay = 1.3f;
        c.noiseBurst = 0.7f;
        c.noiseBurstDecay = 0.05f;
        c.noiseHighPass = 3000.0f;
        c.noiseLowPass = 12500.0f;
        c.clickLevel = 0.15f;
        c.clickHz = 4000.0f;
        c.gain = 0.32f;
        c.pan = -0.45f;
        c.room = 0.25f;
    }

    // China: trashier and shorter (the metal is overdriven), lower band.
    {
        auto& c = s[(size_t) DrumVoice::china];
        c.metalLevel = 0.42f;
        c.metalScale = 1.27f;
        c.metalDecay = 0.85f;
        c.metalBurst = 0.9f;
        c.metalBurstDecay = 0.04f;
        c.metalBand = 4300.0f;
        c.metalQ = 1.2f;
        c.metalHighPass = 1900.0f;
        c.metalDrive = 3.0f;
        c.noiseLevel = 0.45f;
        c.noiseDecay = 0.7f;
        c.noiseBurst = 0.6f;
        c.noiseBurstDecay = 0.03f;
        c.noiseHighPass = 2400.0f;
        c.noiseLowPass = 9000.0f;
        c.drive = 1.5f;
        c.gain = 0.40f;
        c.pan = 0.52f;
        c.room = 0.22f;
    }

    // Toms: a membrane's first modes (1, 1.59, 2.14) dropping in pitch, a stick click.
    const std::array<std::pair<DrumVoice, float>, 3> toms { { { DrumVoice::highTom, 196.0f }, { DrumVoice::midTom, 147.0f },
                                                              { DrumVoice::floorTom, 98.0f } } };
    const std::array<float, 3> tomPans { -0.18f, 0.12f, 0.38f };

    for (size_t i = 0; i < toms.size(); ++i)
    {
        auto& t = s[(size_t) toms[i].first];
        const bool floor = toms[i].first == DrumVoice::floorTom;
        t.toneHz = toms[i].second;
        t.ratio = { 1.0f, 1.59f, 2.14f };
        t.level = { 1.0f, 0.22f, 0.10f };
        t.decay = { floor ? 0.55f : 0.42f, 0.14f, 0.09f };
        t.bend = 0.32f;
        t.bendDecay = 0.06f;
        t.noiseLevel = 0.10f;
        t.noiseDecay = 0.05f;
        t.noiseHighPass = 300.0f;
        t.noiseLowPass = 2500.0f;
        t.clickLevel = 0.25f;
        t.clickHz = 2200.0f;
        t.clickDecay = 0.004f;
        t.drive = 1.25f;
        t.gain = 0.70f;
        t.pan = tomPans[i];
        t.room = 0.30f;
    }

    return s;
}

const std::array<DrumKit::Shape, numDrumVoices>& shapes()
{
    static const auto all = makeShapes();
    return all;
}

inline float white(std::uint32_t& state) noexcept
{
    // xorshift32: fast, never zero.
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return (float) (std::int32_t) state * (1.0f / 2147483648.0f);
}

inline float shaped(float x, float drive) noexcept
{
    return drive > 1.0f ? std::tanh(x * drive) / std::tanh(drive) : x;
}
} // namespace

const DrumKit::Shape& DrumKit::shapeOf(DrumVoice voice) noexcept
{
    return shapes()[(size_t) voice];
}

void DrumKit::prepare(double newSampleRate)
{
    sampleRate = newSampleRate;

    for (size_t v = 0; v < lanes.size(); ++v)
    {
        auto& lane = lanes[v];
        const auto& shape = shapes()[v];
        const double angle = (shape.pan + 1.0) * std::numbers::pi * 0.25;
        lane.panLeft = (float) (std::cos(angle) * std::numbers::sqrt2);
        lane.panRight = (float) (std::sin(angle) * std::numbers::sqrt2);
        lane.toneScale = 2.0 * std::numbers::pi / sampleRate;

        for (size_t k = 0; k < metalFrequencies.size(); ++k)
            lane.metalIncrement[k] = std::min(0.45, metalFrequencies[k] * shape.metalScale / sampleRate);
    }

    room.prepare(sampleRate, { { 601, 691, 773, 853, 947, 1031, 1123, 1201 }, { 113, 157, 233, 307 }, 0.6f,
                               { 4.3f, 7.9f, 11.2f, 15.7f, 19.4f, 23.1f } });
    room.setDecay(roomDecaySeconds, 0.35);
    roomHighPass.setCutoff(sampleRate, 180.0);
    roomTailSamples = (int) (3.0 * roomDecaySeconds * sampleRate);
    reset();
}

void DrumKit::reset() noexcept
{
    for (auto& lane : lanes)
        for (auto& voice : lane.voices)
            voice.active = false;

    room.clear();
    roomHighPass.reset();
    activeVoices = 0;
    roomIdleSamples = roomTailSamples;
}

float DrumKit::decayStep(float seconds) const noexcept
{
    return (float) std::exp(-1.0 / (std::max(0.0005, (double) seconds) * sampleRate));
}

void DrumKit::start(Voice& voice, const Shape& shape, float velocity, std::uint32_t seed) noexcept
{
    voice.active = true;
    voice.releasing = false;
    voice.release = 1.0f;
    voice.age = 0;
    voice.noise = seed | 1u;

    // Softer hits are quieter and a little darker, as on a real drum.
    voice.amplitude = std::pow(std::clamp(velocity, 0.0f, 1.0f), 1.5f);
    const float brightness = 0.6f + 0.4f * velocity;

    for (size_t k = 0; k < 3; ++k)
    {
        voice.phase[k] = 0.0;
        voice.toneEnv[k] = shape.level[k];
        voice.toneStep[k] = decayStep(shape.decay[k]);
    }

    voice.bendEnv = 1.0f;
    voice.bendStep = decayStep(shape.bendDecay);

    voice.noiseEnv = shape.noiseLevel;
    voice.noiseStep = decayStep(shape.noiseDecay);
    voice.burstEnv = shape.noiseBurst;
    voice.burstStep = decayStep(shape.noiseBurstDecay);
    voice.noiseHighPass.setCutoff(sampleRate, shape.noiseHighPass);
    voice.noiseHighPass.reset();
    voice.noiseLowPass.setup(sampleRate, shape.noiseLowPass * brightness, 0.6);
    voice.noiseLowPass.reset();

    for (size_t k = 0; k < voice.metalPhase.size(); ++k)
        voice.metalPhase[k] = 0.13 * (double) k; // not all in step: the first edge would be one big click

    voice.metalEnv = shape.metalLevel;
    voice.metalStep = decayStep(shape.metalDecay);
    voice.metalBurstEnv = shape.metalBurst;
    voice.metalBurstStep = decayStep(shape.metalBurstDecay);
    voice.metalBand.setup(sampleRate, shape.metalBand * (0.8f + 0.2f * brightness), shape.metalQ);
    voice.metalBand.reset();
    voice.metalHighPass.setCutoff(sampleRate, shape.metalHighPass);
    voice.metalHighPass.reset();

    voice.clickEnv = shape.clickLevel;
    voice.clickStep = decayStep(shape.clickDecay);
    voice.clickBand.setup(sampleRate, shape.clickHz, 0.9);
    voice.clickBand.reset();
}

void DrumKit::trigger(DrumVoice which, float velocity) noexcept
{
    auto& lane = lanes[(size_t) which];

    // The hit still sounding fades out quickly (4 ms) under the new one: no click, no pile-up.
    for (auto& voice : lane.voices)
    {
        if (voice.active && ! voice.releasing)
        {
            voice.releasing = true;
            voice.releaseStep = decayStep(0.004f);
        }
    }

    // A closed hi-hat (the foot closing it) chokes the open one.
    if (which == DrumVoice::closedHat)
    {
        for (auto& voice : lanes[(size_t) DrumVoice::openHat].voices)
        {
            if (voice.active && ! voice.releasing)
            {
                voice.releasing = true;
                voice.releaseStep = decayStep(0.02f);
            }
        }
    }

    seedCounter = seedCounter * 1664525u + 1013904223u;
    ++activeVoices; // not silent any more (renderSample() counts them again)
    roomIdleSamples = 0;
    auto& voice = lane.voices[(size_t) lane.next];
    lane.next = 1 - lane.next;
    start(voice, shapes()[(size_t) which], velocity, seedCounter);
}

float DrumKit::render(Voice& voice, const Shape& shape, const Lane& lane) noexcept
{
    float out = 0.0f;
    float loudest = 0.0f;

    // Tone: the partials on a falling pitch.
    if (shape.toneHz > 0.0f)
    {
        const double frequency = shape.toneHz * (1.0 + shape.bend * voice.bendEnv);
        voice.bendEnv *= voice.bendStep;

        for (size_t k = 0; k < 3; ++k)
        {
            if (voice.toneEnv[k] < silentLevel * 0.1f)
                continue;

            out += (float) std::sin(voice.phase[k]) * voice.toneEnv[k];
            voice.phase[k] += frequency * shape.ratio[k] * lane.toneScale;

            if (voice.phase[k] > 2.0 * std::numbers::pi)
                voice.phase[k] -= 2.0 * std::numbers::pi;

            voice.toneEnv[k] *= voice.toneStep[k];
            loudest = std::max(loudest, voice.toneEnv[k]);
        }
    }

    // Noise: one white source for the noise and the click.
    const bool hasNoise = voice.noiseEnv + voice.burstEnv > silentLevel * 0.1f;
    const bool hasClick = voice.clickEnv > silentLevel * 0.1f;

    if (hasNoise || hasClick)
    {
        const float n = white(voice.noise);

        if (hasNoise)
        {
            const float filtered = voice.noiseLowPass.process(voice.noiseHighPass.highPass(n)).low;
            out += filtered * (voice.noiseEnv + voice.burstEnv);
            voice.noiseEnv *= voice.noiseStep;
            voice.burstEnv *= voice.burstStep;
            loudest = std::max(loudest, voice.noiseEnv + voice.burstEnv);
        }

        if (hasClick)
        {
            const auto band = voice.clickBand.process(n);
            out += voice.clickBand.bandUnity(band) * voice.clickEnv;
            voice.clickEnv *= voice.clickStep;
            loudest = std::max(loudest, voice.clickEnv);
        }
    }

    // Metal: six square waves through a band-pass.
    if (voice.metalEnv + voice.metalBurstEnv > silentLevel * 0.1f)
    {
        float sum = 0.0f;

        for (size_t k = 0; k < voice.metalPhase.size(); ++k)
        {
            sum += voice.metalPhase[k] < 0.5 ? 1.0f : -1.0f;
            voice.metalPhase[k] += lane.metalIncrement[k];

            if (voice.metalPhase[k] >= 1.0)
                voice.metalPhase[k] -= 1.0;
        }

        // The square waves have little energy up where the band sits: make it up (about +16 dB).
        float metal = voice.metalBand.bandUnity(voice.metalBand.process(sum * (1.0f / 6.0f)));
        metal = voice.metalHighPass.highPass(shaped(metal * 6.0f, shape.metalDrive));
        out += metal * (voice.metalEnv + voice.metalBurstEnv);
        voice.metalEnv *= voice.metalStep;
        voice.metalBurstEnv *= voice.metalBurstStep;
        loudest = std::max(loudest, voice.metalEnv + voice.metalBurstEnv);
    }

    // A 0.15 ms rise, so even the kick's start is not a hard step.
    const int rise = std::max(1, (int) (0.00015 * sampleRate));
    const float attack = voice.age < rise ? (float) (voice.age + 1) / (float) rise : 1.0f;
    ++voice.age;

    if (voice.releasing)
    {
        voice.release *= voice.releaseStep;
        loudest *= voice.release;
    }

    if (loudest < silentLevel && voice.age > rise)
        voice.active = false;

    return shaped(out, shape.drive) * voice.amplitude * shape.gain * attack * voice.release;
}

void DrumKit::renderSample(float& left, float& right) noexcept
{
    float l = 0.0f, r = 0.0f, send = 0.0f;
    int active = 0;

    for (size_t v = 0; v < lanes.size(); ++v)
    {
        auto& lane = lanes[v];
        const auto& shape = shapes()[v];

        for (auto& voice : lane.voices)
        {
            if (! voice.active)
                continue;

            const float x = render(voice, shape, lane);
            l += x * lane.panLeft;
            r += x * lane.panRight;
            send += x * shape.room;
            ++active;
        }
    }

    activeVoices = active;
    roomIdleSamples = active > 0 ? 0 : std::min(roomIdleSamples + 1, roomTailSamples);

    if (roomIdleSamples < roomTailSamples)
    {
        float roomLeft = 0.0f, roomRight = 0.0f;
        room.process(roomHighPass.highPass(send), roomLeft, roomRight);
        l += roomOutput * roomLeft;
        r += roomOutput * roomRight;
    }

    left = l;
    right = r;
}

} // namespace dark
