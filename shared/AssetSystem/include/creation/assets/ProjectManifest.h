#pragma once

#include <juce_core/juce_core.h>

#include "creation/assets/AssetCatalog.h"

namespace creation::assets
{
enum class SuiteAppDomain
{
    unknown,
    station,
    engine,
    movie,
    live,
    texture,
    modeler,
    developer,
    engineer,
    // Reserved for the suite's own root data (AI settings, auth session, etc.), stored
    // directly under the VFS root's "suite/" folder by services/VfsService::VfsProjectStore
    // -- not a project folder at all, so this domain value exists only to keep
    // SuiteAppDomain exhaustive elsewhere; it's never stamped onto a real project's manifest.
    suite
};

struct ProjectManifest
{
    juce::String projectId;
    juce::String projectName;
    SuiteAppDomain appDomain = SuiteAppDomain::unknown;
    int schemaVersion = 1;
    int revision = 0;
    juce::String createdWithSuiteVersion;
    juce::String createdByAppVersion;
    juce::Time createdAt;
    juce::Time modifiedAt;
    AssetCatalog assetCatalog;
    juce::StringArray tags;
};

struct ProjectContainerPaths
{
    static constexpr const char* manifestPath = "Project/project-manifest.json";
    static constexpr const char* assetRoot = "Assets/";
    static constexpr const char* sourceAssetRoot = "Assets/Source/";
    static constexpr const char* derivedAssetRoot = "Assets/Derived/";
    static constexpr const char* metadataRoot = "Metadata/";
    static constexpr const char* exportsRoot = "Exports/";
    // Djehuti Bridge engine-side handoff: an external tool (a Blender add-on)
    // drops a file here via VfsService's existing PUT /project/entry; the
    // engine's DjehutiImportWatcher picks it up. ".results/" beneath this
    // is where the watcher writes back {ok, assetId, error} JSON, keyed by
    // the original dropped file's name.
    static constexpr const char* importsRoot = "Imports/";
};

juce::String toStorageToken(SuiteAppDomain domain);
SuiteAppDomain suiteAppDomainFromStorageToken(const juce::String& token);
juce::String toDisplayName(SuiteAppDomain domain);

juce::var toVar(const ProjectManifest& manifest);
bool fromVar(const juce::var& value, ProjectManifest& outManifest);
juce::String serializeManifest(const ProjectManifest& manifest, bool prettyPrint = true);
bool deserializeManifest(const juce::String& jsonText, ProjectManifest& outManifest, juce::String& errorMessage);
// Merge only this client's edits onto the service's current manifest. Conflicting
// edits to the same metadata/asset version fail without changing the output.
// A manifest save that carries only what changed since `base`: the descriptors that were added or changed, the keys of those
// removed (versionId, or "id|logicalPath" when a descriptor has none) and the changed top-level fields other than the catalog,
// revision and modification time. The VFS service applies it to the manifest it holds when the revision still matches, so a
// 1 MB catalog is neither sent nor parsed twice for a one-asset change. Returns false when nothing changed.
bool computeManifestDelta(const ProjectManifest& base, const ProjectManifest& edited, juce::var& delta, juce::String& error);
// Applies a delta (as computed above) to `manifest`; false with `error` when it is malformed.
bool applyManifestDelta(const juce::var& delta, ProjectManifest& manifest, juce::String& error);

bool mergeProjectManifest(const ProjectManifest& base, const ProjectManifest& edited,
                          const ProjectManifest& current, ProjectManifest& merged,
                          juce::String& errorMessage);
}
