#include "creation/assets/ProjectSession.h"
#include "creation/services/SuiteVfsServiceClient.h"
#include "creation/assets/VfsEntryInputStream.h"

namespace
{
juce::String normalizeLogicalPath(const juce::String& logicalPath)
{
    auto normalized = logicalPath.replaceCharacter('\\', '/').trim();
    while (normalized.startsWithChar('/'))
        normalized = normalized.substring(1);
    return normalized;
}
}

namespace creation::assets
{
bool ProjectSession::createNew(const creation::suite::SuiteSettings&,
                               SuiteAppDomain appDomain,
                               const juce::String& projectName,
                               const juce::String& suiteVersion,
                               const juce::String& appVersion,
                               ProjectSession& outSession,
                               juce::String& errorMessage)
{
    creation::services::SuiteVfsServiceClient client;
    if (! client.discover())
    {
        errorMessage = "Could not reach the suite VFS service.";
        return false;
    }

    if (!client.createProject(appDomain, projectName, suiteVersion, appVersion,
                              outSession.projectId, outSession.manifest, errorMessage)) return false;
    outSession.baseManifest = outSession.manifest;
    return true;
}

bool ProjectSession::open(const creation::suite::SuiteSettings&,
                          const juce::String& projectIdToOpen,
                          ProjectSession& outSession,
                          juce::String& errorMessage)
{
    creation::services::SuiteVfsServiceClient client;
    if (! client.discover())
    {
        errorMessage = "Could not reach the suite VFS service.";
        return false;
    }

    ProjectManifest loadedManifest;
    if (! client.readManifest(projectIdToOpen, loadedManifest))
    {
        errorMessage = "The requested suite project could not be found.";
        return false;
    }

    outSession.projectId = projectIdToOpen;
    outSession.manifest = std::move(loadedManifest);
    outSession.baseManifest = outSession.manifest;
    return true;
}

bool ProjectSession::peekManifest(const creation::suite::SuiteSettings&,
                                  const juce::String& projectIdToPeek,
                                  ProjectManifest& outManifest,
                                  juce::String& errorMessage)
{
    creation::services::SuiteVfsServiceClient client;
    if (! client.discover())
    {
        errorMessage = "Could not reach the suite VFS service.";
        return false;
    }

    if (! client.readManifest(projectIdToPeek, outManifest))
    {
        errorMessage = "The requested suite project could not be found.";
        return false;
    }

    return true;
}

void ProjectSession::close()
{
    // No mount to release -- every operation is already a discrete HTTP round-trip. Kept so
    // existing call sites that pair open()/close() don't need to change.
}

bool ProjectSession::isValid() const noexcept
{
    return projectId.isNotEmpty() && manifest.projectId.isNotEmpty();
}

const juce::String& ProjectSession::getProjectId() const noexcept
{
    return projectId;
}

const ProjectManifest& ProjectSession::getManifest() const noexcept
{
    return manifest;
}

ProjectManifest& ProjectSession::getManifest() noexcept
{
    return manifest;
}

juce::StringArray ProjectSession::listEntryPaths() const
{
    creation::services::SuiteVfsServiceClient client;
    juce::StringArray paths;
    if (client.discover())
        client.listProjectEntries(projectId, paths);
    return paths;
}

bool ProjectSession::readOptionalEntry(const juce::String& logicalPath, juce::MemoryBlock& outData,
                                       bool& found, juce::String& errorMessage) const
{
    found = false;
    outData.reset();
    creation::services::SuiteVfsServiceClient client;
    juce::StringArray paths;
    if (!isValid() || !client.discover() || !client.listProjectEntries(projectId, paths))
    {
        errorMessage = "Could not inspect the shared project's entries.";
        return false;
    }
    found = paths.contains(normalizeLogicalPath(logicalPath));
    if (!found) return true;
    if (readEntry(logicalPath, outData)) return true;
    errorMessage = "Could not read project entry: " + logicalPath;
    return false;
}

bool ProjectSession::containsEntry(const juce::String& logicalPath) const
{
    return listEntryPaths().contains(normalizeLogicalPath(logicalPath));
}

std::unique_ptr<juce::InputStream> ProjectSession::openEntryStream(const juce::String& logicalPath) const
{
    creation::services::SuiteVfsServiceClient client;
    if (! client.discover())
        return nullptr;

    auto stream = std::make_unique<VfsEntryInputStream>(client, projectId, normalizeLogicalPath(logicalPath));
    if (! stream->isValid())
        return nullptr;

    return stream;
}

bool ProjectSession::readEntry(const juce::String& logicalPath, juce::MemoryBlock& outData) const
{
    creation::services::SuiteVfsServiceClient client;
    if (! client.discover())
        return false;
    return client.readProjectEntry(projectId, normalizeLogicalPath(logicalPath), outData);
}

bool ProjectSession::writeEntry(const juce::String& logicalPath,
                                const juce::MemoryBlock& data,
                                juce::Time modifiedAt,
                                int compressionLevel)
{
    juce::ignoreUnused(modifiedAt, compressionLevel);
    lastWriteError = {};

    const auto normalized = normalizeLogicalPath(logicalPath);
    if (normalized.isEmpty() || normalized == ProjectContainerPaths::manifestPath)
    {
        lastWriteError = "that path is not allowed in a project";
        return false;
    }

    creation::services::SuiteVfsServiceClient client;
    if (! client.discover())
    {
        lastWriteError = "the project service could not be reached";
        return false;
    }

    if (! client.writeProjectEntry(projectId, normalized, data))
    {
        lastWriteError = client.getLastWriteError();
        return false;
    }

    manifest.modifiedAt = juce::Time::getCurrentTime();
    ++manifest.revision;
    return true;
}

bool ProjectSession::writeEntryFromFile(const juce::String& logicalPath,
                                        const juce::File& sourceFile,
                                        juce::String& errorMessage,
                                        int compressionLevel,
                                        const std::function<bool(double)>& progress)
{
    juce::ignoreUnused(compressionLevel);
    lastWriteError = {};
    lastWriteCancelled = false;

    if (! sourceFile.existsAsFile())
    {
        errorMessage = "The source file for the project entry does not exist.";
        return false;
    }

    const auto normalized = normalizeLogicalPath(logicalPath);
    if (normalized.isEmpty() || normalized == ProjectContainerPaths::manifestPath)
    {
        lastWriteError = "that path is not allowed in a project";
        errorMessage = "Could not write the entry into the project: " + lastWriteError + ".";
        return false;
    }

    creation::services::SuiteVfsServiceClient client;
    if (! client.discover())
    {
        lastWriteError = "the project service could not be reached";
        errorMessage = "Could not write the entry into the project: " + lastWriteError + ".";
        return false;
    }

    // Streamed in pieces straight from the file: nothing here holds the whole file in memory.
    if (! client.writeProjectEntryFromFile(projectId, normalized, sourceFile, progress))
    {
        lastWriteCancelled = client.lastWriteWasCancelled();
        lastWriteError = client.getLastWriteError();
        errorMessage = lastWriteCancelled ? juce::String("Cancelled.")
                                          : "Could not write the entry into the project: " + lastWriteError + ".";
        return false;
    }

    manifest.modifiedAt = juce::Time::getCurrentTime();
    ++manifest.revision;
    return true;
}

bool ProjectSession::removeEntry(const juce::String& logicalPath)
{
    const auto normalized = normalizeLogicalPath(logicalPath);

    creation::services::SuiteVfsServiceClient client;
    if (! client.discover())
        return false;
    if (! client.removeProjectEntry(projectId, normalized))
        return false;

    manifest.modifiedAt = juce::Time::getCurrentTime();
    ++manifest.revision;
    return true;
}

void ProjectSession::upsertAssetDescriptor(const AssetDescriptor& descriptor)
{
    for (auto& asset : manifest.assetCatalog.assets)
    {
        if (asset.versionId == descriptor.versionId || (! descriptor.id.isEmpty() && asset.id == descriptor.id && asset.logicalPath == descriptor.logicalPath))
        {
            asset = descriptor;
            manifest.modifiedAt = juce::Time::getCurrentTime();
            return;
        }
    }

    manifest.assetCatalog.assets.add(descriptor);
    manifest.modifiedAt = juce::Time::getCurrentTime();
}

bool ProjectSession::adoptCommitted(const ProjectManifest& before, const ProjectSession& committed, juce::String& errorMessage)
{
    if (!isValid() || !committed.isValid() || committed.projectId != projectId || before.projectId != projectId)
    {
        errorMessage = "The committed session belongs to another project.";
        return false;
    }
    juce::var delta;
    if (!computeManifestDelta(before, committed.manifest, delta, errorMessage)) return errorMessage.isEmpty();
    if (!applyManifestDelta(delta, manifest, errorMessage)) return false;
    if (baseManifest.revision == before.revision)
    {
        if (!applyManifestDelta(delta, baseManifest, errorMessage)) return false;
        baseManifest.revision = manifest.revision = committed.manifest.revision;
        baseManifest.modifiedAt = committed.manifest.modifiedAt;
    }
    return true;
}

bool ProjectSession::removeAssetDescriptorByVersionId(const AssetVersionId& versionId)
{
    for (int index = 0; index < manifest.assetCatalog.assets.size(); ++index)
    {
        if (manifest.assetCatalog.assets.getReference(index).versionId == versionId)
        {
            manifest.assetCatalog.assets.remove(index);
            manifest.modifiedAt = juce::Time::getCurrentTime();
            return true;
        }
    }

    return false;
}

bool ProjectSession::materializeEntry(const creation::suite::SuiteSettings& settings,
                                      const juce::String& logicalPath,
                                      MaterializationAccess access,
                                      MaterializedAssetLease& outLease,
                                      juce::String& errorMessage,
                                      const std::function<bool(double)>& progress) const
{
    if (! isValid())
    {
        errorMessage = "The project session is not valid.";
        return false;
    }

    return AssetMaterializer::materializeEntry(settings,
                                               projectId,
                                               logicalPath,
                                               access,
                                               outLease,
                                               errorMessage,
                                               progress);
}

bool ProjectSession::reconcileMaterializedEntry(const creation::suite::SuiteSettings& settings,
                                                MaterializedAssetLease& lease,
                                                juce::String& errorMessage,
                                                bool releaseLeaseAfterCommit)
{
    juce::ignoreUnused(settings);

    if (! lease.isValid())
    {
        errorMessage = "The materialized asset lease is not valid.";
        return false;
    }

    if (lease.projectId != manifest.projectId)
    {
        errorMessage = "The materialized lease belongs to a different project session.";
        return false;
    }

    if (lease.access != MaterializationAccess::writable)
    {
        errorMessage = "This materialized lease was opened as read-only and cannot be reconciled.";
        return false;
    }

    if (! AssetMaterializer::hasLocalChanges(lease))
    {
        if (releaseLeaseAfterCommit)
            return AssetMaterializer::releaseLease(lease, errorMessage);
        return true;
    }

    if (! writeEntryFromFile(lease.logicalPath, lease.materializedFile, errorMessage))
        return false;

    for (auto& descriptor : manifest.assetCatalog.assets)
    {
        if (normalizeLogicalPath(descriptor.logicalPath) == normalizeLogicalPath(lease.logicalPath))
        {
            descriptor.fileSizeBytes = static_cast<std::uint64_t>(lease.materializedFile.getSize());
            descriptor.modifiedAt = juce::Time::getCurrentTime();
            ++descriptor.revision;
            if (descriptor.version.isEmpty())
                descriptor.version = "1";
            break;
        }
    }

    if (! commit(errorMessage))
        return false;

    if (releaseLeaseAfterCommit)
        return AssetMaterializer::releaseLease(lease, errorMessage);

    return true;
}

bool ProjectSession::refreshManifest(juce::String& errorMessage)
{
    creation::services::SuiteVfsServiceClient client;
    ProjectManifest current, merged;
    if (!isValid() || !client.discover() || !client.readManifest(projectId, current))
    {
        errorMessage = "Could not refresh the shared project catalog.";
        return false;
    }
    if (!mergeProjectManifest(baseManifest, manifest, current, merged, errorMessage)) return false;
    manifest = std::move(merged);
    baseManifest = std::move(current);
    return true;
}

bool ProjectSession::commit(juce::String& errorMessage)
{
    if (! isValid())
    {
        errorMessage = "The project session is not valid.";
        return false;
    }

    creation::services::SuiteVfsServiceClient client;
    if (! client.discover())
    {
        errorMessage = "Could not reach the suite VFS service.";
        return false;
    }

    // Usual case: nobody else changed the project since this session last read or wrote its manifest. The write is
    // conditional on that revision, so the service refuses it (409) if that is not true, and nothing needs reading or merging
    // first. On a 1 MB manifest the read, the merge and the second parse of the answer cost more than the write itself.
    // Anything else (a conflict, an older service) falls through to the read-merge-write loop below.
    if (baseManifest.revision > 0 && baseManifest.projectId == projectId)
    {
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        // Preferred: send only the difference. A service without the endpoint, a conflict or any failure falls through.
        juce::var delta;
        juce::String deltaError;
        const bool changed = computeManifestDelta(baseManifest, manifest, delta, deltaError);
        const auto tDiff = juce::Time::getMillisecondCounterHiRes();
        if (deltaError.isEmpty())
        {
            int newRevision = 0;
            const auto outcome = changed ? client.commitManifestDelta(projectId, delta, baseManifest.revision, newRevision)
                                         : creation::services::SuiteVfsServiceClient::ManifestDeltaResult::saved;
            if (outcome == creation::services::SuiteVfsServiceClient::ManifestDeltaResult::saved)
            {
                if (changed) { manifest.revision = newRevision; manifest.modifiedAt = juce::Time::getCurrentTime(); }
                baseManifest = manifest;
                const auto took = juce::Time::getMillisecondCounterHiRes() - t0;
                if (took > 500.0) juce::Logger::writeToLog("[project] manifest commit (delta) took " + juce::String(took, 0) + " ms (diff " + juce::String(tDiff - t0, 0) + ", service " + juce::String(took - (tDiff - t0), 0) + ").");
                return true;
            }
        }
        auto direct = manifest;
        direct.modifiedAt = juce::Time::getCurrentTime();
        ProjectManifest saved;
        const auto result = client.compareAndWriteManifest(projectId, direct, baseManifest.revision, saved);
        if (result == creation::services::SuiteVfsServiceClient::ManifestWriteResult::saved)
        {
            manifest = std::move(saved);
            baseManifest = manifest;
            const auto took = juce::Time::getMillisecondCounterHiRes() - t0;
            if (took > 500.0) juce::Logger::writeToLog("[project] manifest commit (direct) took " + juce::String(took, 0) + " ms.");
            return true;
        }
    }

    for (int attempt = 0; attempt < 4; ++attempt)
    {
        ProjectManifest current, merged, saved;
        bool conditionalWrites = false;
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        if (!client.readManifest(projectId, current, &conditionalWrites)) break;
        const auto t1 = juce::Time::getMillisecondCounterHiRes();
        if (!conditionalWrites)
        {
            errorMessage = "The VFS service needs an update before it can safely save shared projects.";
            return false;
        }
        if (!mergeProjectManifest(baseManifest, manifest, current, merged, errorMessage)) return false;
        merged.modifiedAt = juce::Time::getCurrentTime();
        const auto t2 = juce::Time::getMillisecondCounterHiRes();
        const auto result = client.compareAndWriteManifest(projectId, merged, current.revision, saved);
        const auto t3 = juce::Time::getMillisecondCounterHiRes();
        if (t3 - t0 > 500.0)
            juce::Logger::writeToLog("[project] manifest commit took " + juce::String(t3 - t0, 0) + " ms (read " + juce::String(t1 - t0, 0)
                + ", merge " + juce::String(t2 - t1, 0) + ", write " + juce::String(t3 - t2, 0) + ").");
        if (result == creation::services::SuiteVfsServiceClient::ManifestWriteResult::saved)
        {
            manifest = std::move(saved);
            baseManifest = manifest;
            return true;
        }
        if (result != creation::services::SuiteVfsServiceClient::ManifestWriteResult::conflict) break;
    }
    errorMessage = "Could not commit the shared project manifest. Retry the save; local edits are retained.";
    return false;
}
}
