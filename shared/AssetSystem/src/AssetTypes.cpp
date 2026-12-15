#include "creation/assets/AssetTypes.h"

namespace creation::assets
{
juce::String toStorageToken(AssetKind kind)
{
    switch (kind)
    {
        case AssetKind::audio: return "audio";
        case AssetKind::video: return "video";
        case AssetKind::render: return "render";
        case AssetKind::patch: return "patch";
        case AssetKind::foleyPatch: return "foleyPatch";
        case AssetKind::trackerArrangement: return "trackerArrangement";
        case AssetKind::script: return "script";
        case AssetKind::metadata: return "metadata";
        case AssetKind::preset: return "preset";
        case AssetKind::samplePack: return "samplePack";
        case AssetKind::midi: return "midi";
        case AssetKind::binary: return "binary";
        case AssetKind::pod: return "pod";
        case AssetKind::objectDefinition: return "objectDefinition";
        case AssetKind::character: return "character";
    case AssetKind::material: return "material";
        case AssetKind::texture: return "texture";
        case AssetKind::game: return "game";
        case AssetKind::scene: return "scene";
        case AssetKind::instance: return "instance";
        case AssetKind::unknown: break;
    }

    return "unknown";
}

AssetKind assetKindFromStorageToken(const juce::String& token)
{
    auto normalized = token.trim().toLowerCase();
    if (normalized == "audio") return AssetKind::audio;
    if (normalized == "video") return AssetKind::video;
    if (normalized == "render") return AssetKind::render;
    if (normalized == "patch") return AssetKind::patch;
    if (normalized == "foleypatch") return AssetKind::foleyPatch;
    if (normalized == "trackerarrangement") return AssetKind::trackerArrangement;
    if (normalized == "script") return AssetKind::script;
    if (normalized == "metadata") return AssetKind::metadata;
    if (normalized == "preset") return AssetKind::preset;
    if (normalized == "samplepack") return AssetKind::samplePack;
    if (normalized == "midi") return AssetKind::midi;
    if (normalized == "binary") return AssetKind::binary;
    if (normalized == "pod") return AssetKind::pod;
    if (normalized == "objectdefinition") return AssetKind::objectDefinition;
    if (normalized == "character") return AssetKind::character;
    // material and texture were written (toStorageToken) but never read back, so a saved material or texture asset reloaded as
    // `unknown` and every query by kind missed it.
    if (normalized == "material") return AssetKind::material;
    if (normalized == "texture") return AssetKind::texture;
    if (normalized == "game") return AssetKind::game;
    if (normalized == "scene") return AssetKind::scene;
    if (normalized == "instance") return AssetKind::instance;
    return AssetKind::unknown;
}

juce::String toDisplayName(AssetKind kind)
{
    switch (kind)
    {
        case AssetKind::audio: return "Audio";
        case AssetKind::video: return "Video";
        case AssetKind::render: return "Render";
        case AssetKind::patch: return "Patch";
        case AssetKind::foleyPatch: return "Foley Patch";
        case AssetKind::trackerArrangement: return "Tracker Arrangement";
        case AssetKind::script: return "Script";
        case AssetKind::metadata: return "Metadata";
        case AssetKind::preset: return "Preset";
        case AssetKind::samplePack: return "Sample Pack";
        case AssetKind::midi: return "MIDI";
        case AssetKind::binary: return "Binary";
        case AssetKind::pod: return "Pod";
        case AssetKind::objectDefinition: return "Object Definition";
        case AssetKind::character: return "Character";
    case AssetKind::material: return "Material";
        case AssetKind::texture: return "Texture";
        case AssetKind::game: return "Game";
        case AssetKind::scene: return "Scene";
        case AssetKind::instance: return "Instance";
        case AssetKind::unknown: break;
    }

    return "Unknown";
}

juce::String toStorageToken(AssetReferenceMode mode)
{
    switch (mode)
    {
        case AssetReferenceMode::compatibleLatest: return "compatibleLatest";
        case AssetReferenceMode::latest: return "latest";
        case AssetReferenceMode::exact: break;
    }

    return "exact";
}

AssetReferenceMode assetReferenceModeFromStorageToken(const juce::String& token)
{
    auto normalized = token.trim().toLowerCase();
    if (normalized == "compatiblelatest") return AssetReferenceMode::compatibleLatest;
    if (normalized == "latest") return AssetReferenceMode::latest;
    return AssetReferenceMode::exact;
}

juce::String toStorageToken(AssetDerivationKind kind)
{
    switch (kind)
    {
        case AssetDerivationKind::computed: return "computed";
        case AssetDerivationKind::referential: return "referential";
        case AssetDerivationKind::root: break;
    }

    return "root";
}

AssetDerivationKind assetDerivationKindFromStorageToken(const juce::String& token)
{
    auto normalized = token.trim().toLowerCase();
    if (normalized == "computed") return AssetDerivationKind::computed;
    if (normalized == "referential") return AssetDerivationKind::referential;
    return AssetDerivationKind::root;
}
}
