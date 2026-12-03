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
#include <glm/geometric.hpp>

#include "Quiet/Assets/MeshImporter.h"
#include "Quiet/Project/AssetRegistry.h"
#include "Quiet/Project/ProjectContext.h"
#include "Quiet/Math/Geometry.h"

#include "Navigation/NavigationBaker.h"
#include "Renderer/Vulkan/Mesh/MeshPrimitives.h"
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

            auto [sourceIt, needsSource] = sourceGeometry.try_emplace(assetID);
            SceneNavigationGeometry& source = sourceIt->second;
            if (needsSource)
            {
                const auto* record = Project::AssetRegistryIO::FindByID(project.GetAssetRegistry(), assetID);
                if (!record || record->Type != Project::AssetType::Mesh)
                    return failActor(actorID, assetID, "Asset is not registered as a mesh.");

                std::vector<Assets::MeshVertex> vertices;
                if (record->BuiltIn)
                {
                    auto primitive = Renderer::Vulkan::MeshPrimitives::Create(assetID);
                    if (!primitive || !primitive->IsValid())
                        return failActor(actorID, assetID, "Could not generate built-in mesh geometry.");

                    vertices = std::move(primitive->Vertices);
                    source.Indices = std::move(primitive->Indices);
                }
                else
                {
                    if (record->Path.empty())
                        return failActor(actorID, assetID, "Mesh asset has no source path.");

                    const std::filesystem::path rawPath = record->Path;
                    const std::filesystem::path sourcePath = rawPath.is_absolute()
                        ? rawPath.lexically_normal()
                        : (project.GetRootPath() / rawPath).lexically_normal();

                    Assets::MeshImportResult imported = Assets::MeshImporter::LoadFromFile(sourcePath);
                    if (!imported.Succeeded())
                    {
                        return failActor(actorID, assetID, "Could not import '" + sourcePath.string() + "': " + imported.Error);
                    }

                    vertices = std::move(imported.Vertices);
                    source.Indices = std::move(imported.Indices);
                }

                const std::size_t vertexCount = vertices.size();
                if (source.Indices.size() % 3 != 0 || std::any_of(source.Indices.begin(), source.Indices.end(),
                                [vertexCount](Assets::MeshIndex index) { return index >= vertexCount; }))
                {
                    return failActor(actorID, assetID, "Mesh has invalid triangle indices.");
                }

                if (record->BuiltIn)
                {
                    // Recast derives normals from winding. Match the primitive's
                    // authored normals in the navigation copy of the indices.
                    for (std::size_t i = 0; i < source.Indices.size(); i += 3)
                    {
                        const auto& a = vertices[source.Indices[i]];
                        const auto& b = vertices[source.Indices[i + 1]];
                        const auto& c = vertices[source.Indices[i + 2]];

                        const glm::vec3 faceNormal = glm::cross(b.Position - a.Position, c.Position - a.Position);
                        const glm::vec3 authoredNormal = a.Normal + b.Normal + c.Normal;

                        if (glm::dot(faceNormal, authoredNormal) < 0.0f)
                            std::swap(source.Indices[i + 1], source.Indices[i + 2]);
                    }
                }

                source.Positions.reserve(vertexCount);
                for (const Assets::MeshVertex& vertex : vertices)
                    source.Positions.push_back(vertex.Position);
            }

            if (source.Positions.size() > maxVertices - result.Positions.size())
                return failActor(actorID, assetID, "Combined geometry exceeds the mesh index range.");

            const auto vertexOffset = static_cast<Assets::MeshIndex>(result.Positions.size());
            for (const glm::vec3& localPosition : source.Positions)
            {
                const glm::vec3 worldPosition(model * glm::vec4(localPosition, 1.0f));
                if (!std::isfinite(worldPosition.x) || !std::isfinite(worldPosition.y) || !std::isfinite(worldPosition.z))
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

    SceneNavigationBakeStatus BakeSceneNavigation(
        const Scene::Scene& scene,
        const Project::ProjectContext& project,
        BakedNavigationTile& outTile,
        std::string& outError)
    {
        outError.clear();

        const Scene::Actor* volume = nullptr;
        std::vector<Core::UUID> meshActors;

        for (const Scene::Actor& actor : scene.GetActors())
        {
            if (actor.HasComponent<Scene::NavigationBoundsComponent>())
            {
                if (volume)
                {
                    outError = "A Scene can contain only one Navigation Bounds Volume.";
                    return SceneNavigationBakeStatus::Failed;
                }
                volume = &actor;
                continue;
            }

            const auto* mesh = actor.TryGetComponent<Scene::StaticMeshComponent>();
            if (!mesh || !mesh->Visible || !mesh->MeshResourceID.IsValid()) continue;

            const auto* body = actor.TryGetComponent<Scene::RigidBodyComponent>();
            if (body && body->MotionType != Scene::RigidBodyMotionType::Static) continue;

            const auto* rotator = actor.TryGetComponent<Scene::RotatorComponent>();
            if (rotator && rotator->RotationSpeedDegreesPerSecond != 0.0f) continue;

            meshActors.push_back(actor.GetID());
        }

        if (!volume)
            return SceneNavigationBakeStatus::NoBounds;

        if (meshActors.empty())
        {
            outError = "No eligible Static Mesh Actors were found.";
            return SceneNavigationBakeStatus::Failed;
        }

        const glm::vec3 center = volume->GetComponent<Scene::TransformComponent>().WorldTransform.Position;
        const glm::vec3 halfSize = volume->GetComponent<Scene::NavigationBoundsComponent>().Size * 0.5f;
        const Math::AABB bounds{center - halfSize, center + halfSize};

        SceneNavigationGeometry geometry;
        if (!CollectSceneNavigationGeometry(scene, project, meshActors, geometry, outError) ||
            !BakeNavigationTile(geometry.Positions, geometry.Indices, bounds, outTile, outError))
        {
            return SceneNavigationBakeStatus::Failed;
        }

        return SceneNavigationBakeStatus::Baked;
    }
}
