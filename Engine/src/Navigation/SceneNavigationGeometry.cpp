#include "Navigation/SceneNavigationGeometry.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <limits>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include <glm/mat3x3.hpp>
#include <glm/matrix.hpp>
#include <glm/vec4.hpp>

#include "Quiet/Assets/MeshImporter.h"
#include "Quiet/Project/AssetRegistry.h"
#include "Quiet/Project/ProjectContext.h"
#include "Scene/Components/StaticMeshComponent.h"
#include "Scene/Components/TransformComponent.h"
#include "Scene/Scene.h"

namespace Quiet::Navigation
{
    bool CollectSceneNavigationGeometry(
        const Scene::Scene& scene,
        const Project::ProjectContext& project,
        std::span<const Core::UUID> actorIDs,
        SceneNavigationGeometry& outGeometry,
        std::string& outError)
    {
        if (actorIDs.empty())
        {
            outError = "Select at least one Actor for navigation geometry.";
            return false;
        }

        const auto failActor = [&](Core::UUID actorID, Core::UUID assetID, std::string_view reason)
        {
            outError = "Navigation Actor " + Core::UUIDToString(actorID);
            if (assetID.IsValid())
                outError += ", mesh " + Core::UUIDToString(assetID);
            outError += ": ";
            outError += reason;
            return false;
        };

        SceneNavigationGeometry result;
        std::unordered_set<Core::UUID> collectedActors;
        std::unordered_map<Core::UUID, SceneNavigationGeometry> sourceGeometry;
        constexpr auto maxVertices = std::numeric_limits<Assets::MeshIndex>::max();

        for (const Core::UUID actorID : actorIDs)
        {
            if (!collectedActors.insert(actorID).second)
                continue;

            const Scene::Actor* actor = scene.FindActorByID(actorID);
            if (!actor)
                return failActor(actorID, {}, "Actor was not found in the Scene.");

            const auto* mesh = actor->TryGetComponent<Scene::StaticMeshComponent>();
            if (!mesh)
                return failActor(actorID, {}, "Actor has no Static Mesh component.");

            const Core::UUID assetID = mesh->MeshResourceID;
            const auto* transform = actor->TryGetComponent<Scene::TransformComponent>();
            if (!transform)
                return failActor(actorID, assetID, "Actor has no Transform component.");

            const glm::mat4 model = transform->WorldTransform.ToMatrix();
            const float determinant = glm::determinant(glm::mat3(model));
            if (!std::isfinite(determinant) || determinant == 0.0f)
                return failActor(actorID, assetID, "Actor transform is singular or non-finite.");

            auto [sourceIt, needsImport] = sourceGeometry.try_emplace(assetID);
            SceneNavigationGeometry& source = sourceIt->second;
            if (needsImport)
            {
                const auto* record = Project::AssetRegistryIO::FindByID(project.GetAssetRegistry(), assetID);
                if (!record || record->Type != Project::AssetType::Mesh)
                    return failActor(actorID, assetID, "Asset is not registered as a mesh.");
                if (record->BuiltIn)
                    return failActor(actorID, assetID, "Built-in mesh geometry is not supported yet.");
                if (record->Path.empty())
                    return failActor(actorID, assetID, "Mesh asset has no source path.");

                const std::filesystem::path rawPath = record->Path;
                const std::filesystem::path sourcePath = rawPath.is_absolute()
                    ? rawPath.lexically_normal()
                    : (project.GetRootPath() / rawPath).lexically_normal();

                Assets::MeshImportResult imported = Assets::MeshImporter::LoadFromFile(sourcePath);
                if (!imported.Succeeded())
                    return failActor(actorID, assetID,
                                     "Could not import '" + sourcePath.string() + "': " + imported.Error);

                const std::size_t vertexCount = imported.Vertices.size();
                if (imported.Indices.size() % 3 != 0 ||
                    std::any_of(imported.Indices.begin(), imported.Indices.end(),
                                [vertexCount](Assets::MeshIndex index) { return index >= vertexCount; }))
                {
                    return failActor(actorID, assetID, "Imported mesh has invalid triangle indices.");
                }

                source.Positions.reserve(vertexCount);
                for (const Assets::MeshVertex& vertex : imported.Vertices)
                    source.Positions.push_back(vertex.Position);
                source.Indices = std::move(imported.Indices);
            }

            if (source.Positions.size() > maxVertices - result.Positions.size())
                return failActor(actorID, assetID, "Combined geometry exceeds the mesh index range.");

            const auto vertexOffset = static_cast<Assets::MeshIndex>(result.Positions.size());
            for (const glm::vec3& localPosition : source.Positions)
            {
                const glm::vec3 worldPosition(model * glm::vec4(localPosition, 1.0f));
                if (!std::isfinite(worldPosition.x) || !std::isfinite(worldPosition.y) ||
                    !std::isfinite(worldPosition.z))
                {
                    return failActor(actorID, assetID, "Actor produced a non-finite world-space position.");
                }

                result.Positions.push_back(worldPosition);
            }

            // A mirrored Actor transform reverses the source triangle orientation.
            const bool mirrored = determinant < 0.0f;
            const std::size_t second = mirrored ? 2 : 1;
            const std::size_t third = mirrored ? 1 : 2;
            for (std::size_t triangle = 0; triangle < source.Indices.size(); triangle += 3)
            {
                result.Indices.push_back(vertexOffset + source.Indices[triangle]);
                result.Indices.push_back(vertexOffset + source.Indices[triangle + second]);
                result.Indices.push_back(vertexOffset + source.Indices[triangle + third]);
            }
        }

        outGeometry = std::move(result);
        outError.clear();
        return true;
    }
}