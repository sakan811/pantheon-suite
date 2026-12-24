// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include <juce_data_structures/juce_data_structures.h>

#include <cmath>
#include <map>
#include <optional>
#include <utility>

namespace ui
{
// The files of the user's own presets of one plugin, by the plugin's product name: where they are, what they are called and what a file holds. The plugin itself writes
// them (UserPresets.h); this part needs no processor, so an application that hosts the plugin reads the same files the same way.
class PresetFiles
{
public:
    explicit PresetFiles (juce::String productName) : product (std::move (productName)) {}

    // Where a check keeps its presets instead of the user's folder: set it before any preset is used.
    static juce::File& rootForChecks()
    {
        static juce::File root;
        return root;
    }

    juce::File folder() const
    {
        const auto root = rootForChecks() != juce::File() ? rootForChecks() : juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Pantheon");
        return root.getChildFile (product).getChildFile ("Presets");
    }

    juce::String tag() const { return product.upToFirstOccurrenceOf (" ", false, false) + "Preset"; }

    juce::Array<juce::File> files() const { return folder().findChildFiles (juce::File::findFiles, false, "*.xml"); }

    // Names, sorted, as the user typed them. A file that is not a preset of this plugin is not listed.
    juce::StringArray names() const
    {
        juce::StringArray list;
        for (auto& f : files())
            if (const auto name = nameIn (f); name.isNotEmpty())
                list.addIfNotAlreadyThere (name);
        list.sortNatural();
        return list;
    }

    // The name a preset file holds; empty when it is not one.
    juce::String nameIn (const juce::File& file) const
    {
        const auto xml = juce::XmlDocument::parse (file);
        return xml != nullptr && xml->hasTagName (tag()) ? xml->getStringAttribute ("name").trim() : juce::String(); // an old one may end in a space, where a long name was cut
    }

    // The file that holds the preset called `name`, whatever the file is called; none when there is no such preset.
    juce::File fileOf (const juce::String& name) const
    {
        if (name.isNotEmpty())
            for (auto& f : files())
                if (nameIn (f) == name)
                    return f;
        return {};
    }

    // The 0..1 values the preset called `name` holds, by parameter id; nothing when its file is gone or damaged.
    std::optional<std::map<juce::String, float>> valuesOf (const juce::String& name) const
    {
        const auto xml = juce::XmlDocument::parse (fileOf (name));
        if (xml == nullptr || ! xml->hasTagName (tag()))
            return {};
        std::map<juce::String, float> values;
        for (auto* p : xml->getChildWithTagNameIterator ("P"))
            if (const auto v = p->getDoubleAttribute ("v", -1.0); std::isfinite (v) && v >= 0.0)
                values[p->getStringAttribute ("id")] = (float) juce::jmin (1.0, v);
        return values;
    }

private:
    juce::String product;
};
} // namespace ui
