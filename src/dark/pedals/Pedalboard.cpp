#include "dark/pedals/Pedalboard.h"

#include <algorithm>

namespace dark
{

namespace
{
constexpr double bypassFadeSeconds = 0.01;
constexpr double layoutFadeSeconds = 0.005;
} // namespace

//==============================================================================
bool BoardLayout::contains(int unit) const noexcept
{
    return zoneOf(unit).has_value();
}

std::optional<BoardZone> BoardLayout::zoneOf(int unit) const noexcept
{
    const auto u = (std::int8_t) unit;

    for (int i = 0; i < numPre; ++i)
        if (pre[(size_t) i] == u)
            return BoardZone::pre;

    for (int i = 0; i < numPost; ++i)
        if (post[(size_t) i] == u)
            return BoardZone::post;

    return std::nullopt;
}

void BoardLayout::remove(int unit) noexcept
{
    const auto u = (std::int8_t) unit;
    const auto erase = [u](std::array<std::int8_t, maxBoardUnits>& list, int& count)
    {
        for (int i = 0; i < count; ++i)
        {
            if (list[(size_t) i] == u)
            {
                for (int j = i; j < count - 1; ++j)
                    list[(size_t) j] = list[(size_t) j + 1];

                --count;
                return;
            }
        }
    };

    erase(pre, numPre);
    erase(post, numPost);
}

void BoardLayout::place(int unit, BoardZone zone, int position) noexcept
{
    if (unit < 0 || unit >= maxBoardUnits)
        return;

    remove(unit);
    auto& list = zone == BoardZone::pre ? pre : post;
    auto& count = zone == BoardZone::pre ? numPre : numPost;
    position = std::clamp(position, 0, count);

    for (int j = count; j > position; --j)
        list[(size_t) j] = list[(size_t) j - 1];

    list[(size_t) position] = (std::int8_t) unit;
    ++count;
}

bool BoardLayout::operator==(const BoardLayout& other) const noexcept
{
    const auto same = [](std::span<const std::int8_t> a, std::span<const std::int8_t> b)
    { return std::equal(a.begin(), a.end(), b.begin(), b.end()); };

    return same(zone(BoardZone::pre), other.zone(BoardZone::pre)) && same(zone(BoardZone::post), other.zone(BoardZone::post));
}

//==============================================================================
Pedalboard::Pedalboard(int unitCount, const Factory& factory, const BoardLayout& initialLayout)
    : numUnits(std::clamp(unitCount, 0, maxBoardUnits))
{
    for (int u = 0; u < numUnits; ++u)
        pedals[(size_t) u] = factory(u);

    requestedLayout = active.layout = initialLayout;
}

Pedalboard::~Pedalboard() = default;

void Pedalboard::prepare(double newSampleRate, int maxBlockSize)
{
    sampleRate = newSampleRate;
    maxBlock = maxBlockSize;

    for (int u = 0; u < numUnits; ++u)
    {
        if (pedals[(size_t) u] == nullptr)
            continue;

        auto& p = *pedals[(size_t) u];
        p.prepare(sampleRate, maxBlock);

        auto& slot = slots[(size_t) u];
        slot.mix.prepare(sampleRate, bypassFadeSeconds);
        slot.running = false;

        for (auto& line : slot.dryDelay)
            line.prepare(std::max(1, p.getLatencySamples()) + 4);
    }

    for (auto& buffer : dry)
        buffer.assign((size_t) maxBlock, 0.0f);

    // Audio is stopped: take the latest layout directly.
    while (states.pop())
    {
    }

    pending.reset();
    active = { requestedLayout, requestedMask };
    preGain.prepare(sampleRate, layoutFadeSeconds);
    postGain.prepare(sampleRate, layoutFadeSeconds);
    preGain.setCurrentAndTarget(1.0f);
    postGain.setCurrentAndTarget(1.0f);
}

void Pedalboard::setLayout(const BoardLayout& layout)
{
    requestedLayout = layout;
    states.push({ requestedLayout, requestedMask }); // if full (audio stopped for long), prepare() picks it up
}

void Pedalboard::setLatencyCompensated(const UnitMask& mask)
{
    if (mask == requestedMask)
        return;

    requestedMask = mask;
    states.push({ requestedLayout, requestedMask });
}

int Pedalboard::getLatencySamples() const noexcept
{
    int total = 0;

    for (auto zone : { BoardZone::pre, BoardZone::post })
        for (auto u : requestedLayout.zone(zone))
            if (requestedMask[(size_t) u] && pedals[(size_t) u] != nullptr)
                total += pedals[(size_t) u]->getLatencySamples();

    return total;
}

double Pedalboard::getTailSeconds() const noexcept
{
    double tail = 0.0;

    for (auto zone : { BoardZone::pre, BoardZone::post })
        for (auto u : requestedLayout.zone(zone))
            if (pedals[(size_t) u] != nullptr)
                tail = std::max(tail, pedals[(size_t) u]->getTailSeconds());

    return tail;
}

void Pedalboard::reset() noexcept
{
    for (int u = 0; u < numUnits; ++u)
    {
        if (pedals[(size_t) u] != nullptr)
            pedals[(size_t) u]->reset();

        slots[(size_t) u].running = false;
    }
}

//==============================================================================
void Pedalboard::beginBlock() noexcept
{
    while (auto state = states.pop())
        pending = *state;

    if (! pending)
        return;

    preGain.setTarget(0.0f);
    postGain.setTarget(0.0f);

    // Both ends are silent: switch now, then fade back in. A zone the app never processes (an app with one
    // zone) has no fade to wait for.
    const auto silent = [](const pedal::LinearSmoother& gain, bool used)
    { return ! used || (! gain.isMoving() && gain.get() <= 0.0f); };

    if (silent(preGain, preUsed) && silent(postGain, postUsed))
    {
        applyState(*pending);
        pending.reset();
        preGain.setTarget(1.0f);
        postGain.setTarget(1.0f);
    }
}

void Pedalboard::applyState(const State& state) noexcept
{
    // Pedals that join the board, change zone or change compensation start from a clean state.
    for (int u = 0; u < numUnits; ++u)
    {
        const bool moved = state.layout.zoneOf(u) != active.layout.zoneOf(u);
        const bool compensationChanged = state.compensated[(size_t) u] != active.compensated[(size_t) u];

        if ((moved || compensationChanged) && state.layout.contains(u) && pedals[(size_t) u] != nullptr)
        {
            pedals[(size_t) u]->reset();
            slots[(size_t) u].running = false;

            for (auto& line : slots[(size_t) u].dryDelay)
                line.clear();
        }
    }

    active = state;
}

void Pedalboard::processZone(BoardZone zone, float* const* channels, int numChannels, int numSamples,
                             const Settings& settings, const PedalContext& context) noexcept
{
    numChannels = std::min(numChannels, Pedal::maxChannels);
    (zone == BoardZone::pre ? preUsed : postUsed) = true;

    for (auto u : active.layout.zone(zone))
        if (pedals[(size_t) u] != nullptr)
            runPedal(u, channels, numChannels, numSamples, settings, context);

    auto& gain = zone == BoardZone::pre ? preGain : postGain;

    if (gain.isMoving() || gain.get() < 1.0f)
    {
        for (int i = 0; i < numSamples; ++i)
        {
            const float g = gain.next();

            for (int c = 0; c < numChannels; ++c)
                channels[c][i] *= g;
        }
    }
}

void Pedalboard::runPedal(int unit, float* const* channels, int numChannels, int numSamples,
                          const Settings& settings, const PedalContext& context) noexcept
{
    auto& p = *pedals[(size_t) unit];
    auto& slot = slots[(size_t) unit];
    const bool on = settings.on[(size_t) unit];
    p.setParameters(settings.values[(size_t) unit].data());

    // Delays and reverb bypass themselves, so their tails ring on.
    if (p.hasTrails())
    {
        p.setActive(on);

        if (! p.isFinished())
            p.process(channels, numChannels, numSamples, context);

        return;
    }

    slot.mix.setTarget(on ? 1.0f : 0.0f);
    // An uncompensated pedal (not used by the preset, just switched on) plays without the dry delay
    // until the message thread compensates it, a few milliseconds later.
    const int latency = isCompensated(unit) ? p.getLatencySamples() : 0;

    if (! slot.mix.isMoving() && slot.mix.get() <= 0.0f)
    {
        // Fully bypassed: not processed, only delayed by the pedal's latency (constant latency).
        if (latency > 0)
        {
            for (int c = 0; c < numChannels; ++c)
            {
                auto& line = slot.dryDelay[c];

                for (int i = 0; i < numSamples; ++i)
                {
                    const float delayed = line.readInteger(latency);
                    line.push(channels[c][i]);
                    channels[c][i] = delayed;
                }
            }
        }

        slot.running = false;
        return;
    }

    if (! slot.running)
    {
        p.reset();
        slot.running = true;
    }

    const bool blending = slot.mix.isMoving() || slot.mix.get() < 1.0f;

    if (blending || latency > 0)
    {
        for (int c = 0; c < numChannels; ++c)
        {
            float* d = dry[(size_t) c].data();
            auto& line = slot.dryDelay[c];

            for (int i = 0; i < numSamples; ++i)
            {
                if (latency > 0)
                {
                    d[i] = line.readInteger(latency);
                    line.push(channels[c][i]);
                }
                else
                {
                    d[i] = channels[c][i];
                }
            }
        }
    }

    p.process(channels, numChannels, numSamples, context);

    if (blending)
    {
        for (int i = 0; i < numSamples; ++i)
        {
            const float m = slot.mix.next();

            for (int c = 0; c < numChannels; ++c)
                channels[c][i] = dry[(size_t) c][(size_t) i] * (1.0f - m) + channels[c][i] * m;
        }
    }
}

} // namespace dark
