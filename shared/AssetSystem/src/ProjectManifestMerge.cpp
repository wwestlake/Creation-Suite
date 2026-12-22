#include "creation/assets/ProjectManifest.h"
#include <map>
#include <set>
#include <functional>

namespace creation::assets
{
namespace
{
juce::String descriptorKey(const AssetDescriptor& asset)
{
    return asset.versionId.isNotEmpty() ? asset.versionId : asset.id + "|" + asset.logicalPath;
}
}

bool computeManifestDelta(const ProjectManifest& base, const ProjectManifest& edited, juce::var& delta, juce::String& error)
{
    error = {};
    if (base.projectId.isEmpty() || edited.projectId != base.projectId)
    {
        error = "Cannot compare different project identities.";
        return false;
    }
    std::map<juce::String, juce::String> before;
    for (const auto& asset : base.assetCatalog.assets) before[descriptorKey(asset)] = juce::JSON::toString(toVar(asset), true);
    juce::Array<juce::var> upsert, remove;
    std::set<juce::String> seen;
    for (const auto& asset : edited.assetCatalog.assets)
    {
        const auto key = descriptorKey(asset);
        if (asset.id.isEmpty() || !seen.insert(key).second)
        {
            error = "Project catalog contains an invalid or duplicate asset version.";
            return false;
        }
        const auto found = before.find(key);
        if (found == before.end() || found->second != juce::JSON::toString(toVar(asset), true)) upsert.add(toVar(asset));
    }
    for (const auto& entry : before) if (seen.find(entry.first) == seen.end()) remove.add(entry.first);
    auto* fields = new juce::DynamicObject();
    juce::var fieldsVar(fields);
    const auto a = toVar(base), b = toVar(edited);
    for (const auto& field : a.getDynamicObject()->getProperties())
    {
        const auto key = field.name;
        if (key == juce::Identifier("assetCatalog") || key == juce::Identifier("revision") || key == juce::Identifier("modifiedAtMs")) continue;
        if (juce::JSON::toString(a[key], true) != juce::JSON::toString(b[key], true)) fields->setProperty(key, b[key]);
    }
    const bool changed = !upsert.isEmpty() || !remove.isEmpty() || fields->getProperties().size() > 0;
    auto* object = new juce::DynamicObject();
    object->setProperty("upsert", upsert);
    object->setProperty("remove", remove);
    object->setProperty("fields", fieldsVar);
    delta = juce::var(object);
    return changed;
}

bool applyManifestDelta(const juce::var& delta, ProjectManifest& manifest, juce::String& error)
{
    if (!delta.isObject()) { error = "The manifest delta is not an object."; return false; }
    const auto removeKey = [&manifest](const juce::String& key)
    {
        for (int i = manifest.assetCatalog.assets.size(); --i >= 0;)
            if (descriptorKey(manifest.assetCatalog.assets.getReference(i)) == key) manifest.assetCatalog.assets.remove(i);
    };
    if (const auto* remove = delta["remove"].getArray())
        for (const auto& key : *remove) removeKey(key.toString());
    if (const auto* upsert = delta["upsert"].getArray())
        for (const auto& value : *upsert)
        {
            AssetDescriptor asset;
            if (!fromVar(value, asset) || asset.id.isEmpty()) { error = "The manifest delta holds an invalid asset descriptor."; return false; }
            removeKey(descriptorKey(asset));
            manifest.assetCatalog.assets.add(asset);
        }
    const auto* fields = delta["fields"].getDynamicObject();
    if (fields != nullptr && fields->getProperties().size() > 0)
    {
        auto whole = toVar(manifest);
        for (const auto& field : fields->getProperties()) whole.getDynamicObject()->setProperty(field.name, field.value);
        ProjectManifest candidate;
        if (!fromVar(whole, candidate)) { error = "The manifest delta produces an invalid manifest."; return false; }
        manifest = std::move(candidate);
    }
    return true;
}

bool mergeProjectManifest(const ProjectManifest& base, const ProjectManifest& edited,
                          const ProjectManifest& current, ProjectManifest& merged,
                          juce::String& error)
{
    if (base.projectId.isEmpty() || edited.projectId != base.projectId || current.projectId != base.projectId)
    {
        error = "Cannot merge different project identities.";
        return false;
    }
    std::function<bool(const juce::var&, const juce::var&)> same;
    same = [&same](const juce::var& a, const juce::var& b)
    {
        if (const auto* object = a.getDynamicObject())
        {
            const auto* other = b.getDynamicObject();
            if (other == nullptr || object->getProperties().size() != other->getProperties().size()) return false;
            for (const auto& property : object->getProperties())
                if (!other->hasProperty(property.name) || !same(property.value, other->getProperty(property.name))) return false;
            return true;
        }
        if (const auto* array = a.getArray())
        {
            const auto* other = b.getArray();
            if (other == nullptr || array->size() != other->size()) return false;
            for (int i = 0; i < array->size(); ++i) if (!same(array->getReference(i), other->getReference(i))) return false;
            return true;
        }
        return !b.isObject() && !b.isArray() && a == b;
    };
    auto result = toVar(current);
    const auto before = toVar(base), after = toVar(edited);
    for (const auto& field : before.getDynamicObject()->getProperties())
    {
        const auto key = field.name;
        if (key == juce::Identifier("assetCatalog") || key == juce::Identifier("revision")
            || key == juce::Identifier("modifiedAtMs") || same(before[key], after[key]))
            continue;
        if (!same(result[key], before[key]) && !same(result[key], after[key]))
        {
            error = "Project metadata changed in another application: " + key.toString() + ". Reopen before editing it again.";
            return false;
        }
        result.getDynamicObject()->setProperty(key, after[key]);
    }
    using Versions = std::map<juce::String, AssetDescriptor>;
    auto versions = [&error](const AssetCatalog& catalog, Versions& out)
    {
        for (const auto& asset : catalog.assets)
        {
            const auto key = asset.versionId.isNotEmpty() ? asset.versionId : asset.id + "|" + asset.logicalPath;
            if (asset.id.isEmpty() || !out.emplace(key, asset).second)
            {
                error = "Project catalog contains an invalid or duplicate asset version.";
                return false;
            }
        }
        return true;
    };
    Versions oldAssets, localAssets, remoteAssets;
    if (!versions(base.assetCatalog, oldAssets) || !versions(edited.assetCatalog, localAssets)
        || !versions(current.assetCatalog, remoteAssets)) return false;
    auto equal = [&same](const Versions& a, const Versions& b, const juce::String& key)
    {
        const auto x = a.find(key), y = b.find(key);
        return x == a.end() ? y == b.end() : y != b.end() && same(toVar(x->second), toVar(y->second));
    };
    std::set<juce::String> keys;
    for (const auto& [key, asset] : oldAssets) { juce::ignoreUnused(asset); keys.insert(key); }
    for (const auto& [key, asset] : localAssets) { juce::ignoreUnused(asset); keys.insert(key); }
    auto assets = current.assetCatalog;
    for (const auto& key : keys)
    {
        if (equal(oldAssets, localAssets, key)) continue;
        if (!equal(remoteAssets, oldAssets, key) && !equal(remoteAssets, localAssets, key))
        {
            error = "Asset version changed in another application: " + key + ". Reopen before editing it again.";
            return false;
        }
        for (int i = assets.assets.size(); --i >= 0;)
        {
            const auto& a = assets.assets.getReference(i);
            if ((a.versionId.isNotEmpty() ? a.versionId : a.id + "|" + a.logicalPath) == key)
                assets.assets.remove(i);
        }
        if (const auto found = localAssets.find(key); found != localAssets.end()) assets.assets.add(found->second);
    }
    result.getDynamicObject()->setProperty("assetCatalog", toVar(assets));
    ProjectManifest candidate;
    if (!fromVar(result, candidate)) { error = "Merged project metadata is invalid."; return false; }
    merged = std::move(candidate);
    return true;
}
}
