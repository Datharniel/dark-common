#pragma once

#include "dark/drums/DrumPattern.h"
#include "dark/pedals/PedalDsp.h"
#include "dark/pedals/ReverbBlocks.h"

#include <array>
#include <cstdint>

namespace dark
{

/**
    A synthesized drum kit: kick, snare, hi-hat (closed and open), ride, crash, china and three toms,
    each made of a few simple parts:
    - tone: up to three sine partials on a pitch that falls after the hit (drum heads, the ride's bell);
    - noise: filtered white noise with a short burst and a longer tail (snare wires, cymbal wash);
    - metal: six detuned square waves, band-passed (the classic analog cymbal), for hats and cymbals;
    - click: a very short band of noise (the beater on the kick, the stick on toms and the ride).
    Every piece sits somewhere in the stereo image and sends some of itself to a small room
    (the reverb pedal's Room network), which makes the kit sound less dry.

    It sounds like a drum machine, not a recorded kit: the player asked for that first (12 Nov 2026).

    Threads: prepare() with audio stopped (allocates the room); everything else on the audio thread.
*/
class DrumKit
{
public:
    void prepare(double sampleRate);
    void reset() noexcept;

    /** Starts a hit now. `velocity` 0..1. A closed hi-hat chokes the open one. */
    void trigger(DrumVoice voice, float velocity) noexcept;

    /** Renders one sample of the whole kit (with the room). */
    void renderSample(float& left, float& right) noexcept;

    /** True when nothing sounds (every hit and the room have died away): rendering can be skipped. */
    bool isSilent() const noexcept { return activeVoices == 0 && roomIdleSamples >= roomTailSamples; }

    /** The parts of a piece of the kit (times in seconds, frequencies in Hz). */
    struct Shape
    {
        // Tone
        float toneHz = 0.0f;
        std::array<float, 3> ratio { 1.0f, 0.0f, 0.0f }, level { 0.0f, 0.0f, 0.0f }, decay { 0.1f, 0.1f, 0.1f };
        float bend = 0.0f, bendDecay = 0.01f; // the pitch starts (1 + bend) times higher

        // Noise
        float noiseLevel = 0.0f, noiseDecay = 0.1f, noiseBurst = 0.0f, noiseBurstDecay = 0.01f;
        float noiseHighPass = 1000.0f, noiseLowPass = 8000.0f;

        // Metal
        float metalLevel = 0.0f, metalScale = 1.0f, metalDecay = 0.1f, metalBurst = 0.0f, metalBurstDecay = 0.01f;
        float metalBand = 8000.0f, metalQ = 1.0f, metalHighPass = 5000.0f, metalDrive = 1.0f;

        // Click
        float clickLevel = 0.0f, clickHz = 3000.0f, clickDecay = 0.004f;

        float drive = 1.0f; // soft saturation of the whole piece (1 = none)
        float gain = 1.0f, pan = 0.0f, room = 0.0f;
    };

    static const Shape& shapeOf(DrumVoice voice) noexcept;

private:
    struct Voice
    {
        bool active = false, releasing = false;
        int age = 0;
        float amplitude = 0.0f, release = 1.0f, releaseStep = 1.0f;

        std::array<double, 3> phase {};
        std::array<float, 3> toneEnv {}, toneStep {};
        float bendEnv = 0.0f, bendStep = 0.0f;

        float noiseEnv = 0.0f, noiseStep = 0.0f, burstEnv = 0.0f, burstStep = 0.0f;
        pedal::OnePole noiseHighPass;
        pedal::Svf noiseLowPass;

        std::array<double, 6> metalPhase {};
        float metalEnv = 0.0f, metalStep = 0.0f, metalBurstEnv = 0.0f, metalBurstStep = 0.0f;
        pedal::Svf metalBand;
        pedal::OnePole metalHighPass;

        float clickEnv = 0.0f, clickStep = 0.0f;
        pedal::Svf clickBand;

        std::uint32_t noise = 1;
    };

    struct Lane
    {
        std::array<Voice, 2> voices; // the new hit in one, the previous one fading out in the other
        int next = 0;
        float panLeft = 1.0f, panRight = 1.0f;
        std::array<double, 6> metalIncrement {};
        double toneScale = 0.0; // 2 pi / sample rate
    };

    void start(Voice& voice, const Shape& shape, float velocity, std::uint32_t seed) noexcept;
    float render(Voice& voice, const Shape& shape, const Lane& lane) noexcept;
    float decayStep(float seconds) const noexcept;

    double sampleRate = 48000.0;
    std::array<Lane, numDrumVoices> lanes;
    pedal::FeedbackDelayNetwork room;
    pedal::OnePole roomHighPass;
    int activeVoices = 0;
    int roomIdleSamples = 0, roomTailSamples = 0;
    std::uint32_t seedCounter = 0x9e3779b9u;
};

} // namespace dark
