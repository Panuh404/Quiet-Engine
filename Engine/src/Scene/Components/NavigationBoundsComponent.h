#pragma once

#include <cmath>
#include <glm/vec3.hpp>

namespace Quiet::Scene
{
    struct NavigationBoundsComponent
    {
        glm::vec3 Size{ 10.0f, 4.0f, 10.0f };

        [[nodiscard]] static bool IsValidSize(const glm::vec3& size)
        {
            return std::isfinite(size.x) && size.x > 0.0f &&
                   std::isfinite(size.y) && size.y > 0.0f &&
                   std::isfinite(size.z) && size.z > 0.0f;
        }
    };
}