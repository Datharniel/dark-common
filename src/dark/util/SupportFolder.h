#pragma once

#include <juce_core/juce_core.h>

namespace dark
{

/**
    An app's own folder for what the user keeps (presets, settings, libraries): ~/Library/Application Support/<name>
    on macOS, %APPDATA%\<name> on Windows, ~/.config/<name> on Linux. Each app passes its folder name ("DarkProwler",
    "DarkPride", "DarkGrowl": no space or apostrophe). Nothing is created.
*/
inline juce::File supportFolder(const juce::String& appFolderName)
{
    const auto base = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory);
#if JUCE_MAC
    return base.getChildFile("Application Support").getChildFile(appFolderName);
#else
    return base.getChildFile(appFolderName);
#endif
}

} // namespace dark
