#pragma once

#include <span>
#include <string>
#include <vector>

#include <glm/vec3.hpp>

#include "Quiet/Assets/MeshData.h"

namespace Quiet::Navigation
{
    // Bakes one static tile from Y-up, world-space indexed triangles.
    // A failed bake leaves outTile unchanged.
    [[nodiscard]] bool BakeNavigationTile(
        std::span<const glm::vec3> positions,
        std::span<const Assets::MeshIndex> indices,
        std::vector<unsigned char>& outTile,
        std::string& outError);
}