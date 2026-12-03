#pragma once

#include <span>
#include <string>
#include <vector>
#include <filesystem>

#include <glm/vec3.hpp>

#include "Quiet/Assets/MeshData.h"

namespace Quiet::Math
{
    struct AABB;
}

namespace Quiet::Navigation
{
    inline constexpr char CookedNavigationHeader[] = {'Q', 'N', 'A', 'V', 1, 0, 0, 0};

    class BakedNavigationTile
    {
    public:
        [[nodiscard]] std::span<const unsigned char> GetBytes() const
        {
            return m_Bytes;
        }

    private:
        friend bool BakeNavigationTile(
            std::span<const glm::vec3> positions,
            std::span<const Assets::MeshIndex> indices,
            BakedNavigationTile& outTile,
            std::string& outError);

        friend bool LoadCookedNavigationTile(
            const std::filesystem::path& path,
            BakedNavigationTile& outTile,
            std::string& outError);

        std::vector<unsigned char> m_Bytes;
    };

    // Bakes one static tile from Y-up, world-space indexed triangles.
    // A failed bake leaves outTile unchanged.
    [[nodiscard]] bool BakeNavigationTile(
        std::span<const glm::vec3> positions,
        std::span<const Assets::MeshIndex> indices,
        BakedNavigationTile& outTile,
        std::string& outError);

    // Clips world-space triangles to the bounds before baking.
    // A failed bake leaves outTile unchanged.
    [[nodiscard]] bool BakeNavigationTile(
        std::span<const glm::vec3> positions,
        std::span<const Assets::MeshIndex> indices,
        const Math::AABB& bounds,
        BakedNavigationTile& outTile,
        std::string& outError);

    // Validates a cooked single tile. Failure leaves outTile unchanged.
    [[nodiscard]] bool LoadCookedNavigationTile(
        const std::filesystem::path& path,
        BakedNavigationTile& outTile,
        std::string& outError);

    // Each consecutive group of three vertices is a world-space surface triangle.
    [[nodiscard]] bool ExtractNavigationSurfaceTriangles(
        const BakedNavigationTile& tile,
        std::vector<glm::vec3>& outVertices,
        std::string& outError);
}