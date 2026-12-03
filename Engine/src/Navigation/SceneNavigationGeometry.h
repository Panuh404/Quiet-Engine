#pragma once

#include <span>
#include <string>
#include <vector>

#include <glm/vec3.hpp>

#include "Quiet/Assets/MeshData.h"
#include "Quiet/Core/UUID.h"

namespace Quiet::Project
{
    class ProjectContext;
}

namespace Quiet::Scene
{
    class Scene;
}

namespace Quiet::Navigation
{
    struct SceneNavigationGeometry
    {
        std::vector<glm::vec3> Positions;
        std::vector<Assets::MeshIndex> Indices;
    };

    // Collects imported and built-in mesh geometry from explicit Actors in an editable Scene.
    // Repeated Actor IDs are ignored. A failed collection leaves outGeometry unchanged.
    [[nodiscard]] bool CollectSceneNavigationGeometry(
        const Scene::Scene& scene,
        const Project::ProjectContext& project,
        std::span<const Core::UUID> actorIDs,
        SceneNavigationGeometry& outGeometry,
        std::string& outError);

    class BakedNavigationTile;

    enum class SceneNavigationBakeStatus
    {
        NoBounds,
        Failed,
        Baked
    };

    // Only Baked replaces outTile. NoBounds is valid for a Scene without navigation.
    [[nodiscard]] SceneNavigationBakeStatus BakeSceneNavigation(
        const Scene::Scene& scene,
        const Project::ProjectContext& project,
        BakedNavigationTile& outTile,
        std::string& outError);
}