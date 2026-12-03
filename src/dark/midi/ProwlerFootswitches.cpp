#include "dark/midi/ProwlerFootswitches.h"
#include "dark/util/SupportFolder.h"

namespace dark::prowler
{

namespace
{
constexpr std::array allTargets { Target::tapTempo, Target::looperRecord, Target::looperStop, Target::looperUndo,
                                  Target::looperClear, Target::drumsStartStop, Target::drumsFill };
} // namespace

const char* targetId(Target target) noexcept
{
    switch (target)
    {
        case Target::tapTempo: return "tapTempo";
        case Target::looperRecord: return "looperRecord";
        case Target::looperStop: return "looperStop";
        case Target::looperUndo: return "looperUndo";
        case Target::looperClear: return "looperClear";
        case Target::drumsStartStop: return "drumsStartStop";
        case Target::drumsFill: return "drumsFill";
    }

    return "tapTempo";
}

std::optional<Target> targetFromId(const juce::String& id) noexcept
{
    for (auto target : allTargets)
        if (id == targetId(target))
            return target;

    return std::nullopt;
}

juce::File settingsFile()
{
    return supportFolder("DarkProwler").getChildFile("Settings.json");
}

std::vector<Footswitch> readFootswitches(const juce::var& settings)
{
    std::vector<Footswitch> result;

    if (const auto* items = settings.getProperty("midi", {}).getProperty("mappings", {}).getArray())
    {
        for (const auto& item : *items)
        {
            const auto target = targetFromId(item.getProperty("target", {}).toString());

            if (! target)
                continue;

            Footswitch f;
            f.source = MidiSource::readFrom(item, MidiSource::Type::programChange); // Dark Prowler's own fallback
            f.target = *target;
            f.mode = switchModeFromId(item.getProperty("mode", {}).toString(), SwitchMode::anyMessage);
            f.invert = item.getProperty("invert", false);
            result.push_back(f);
        }
    }

    return result;
}

} // namespace dark::prowler
