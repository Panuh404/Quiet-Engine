#pragma once

#include <memory>
#include <string>
#include <vector>

#include <glm/vec3.hpp>

namespace Quiet::Navigation
{
    class BakedNavigationTile;

    enum class NavigationPathStatus
    {
        Unavailable,
        InvalidInput,
        StartPolygonMissing,
        GoalPolygonMissing,
        Unreachable,
        OutOfNodes,
        BufferTooSmall,
        QueryFailed,
        Reachable
    };

    struct NavigationPathResult
    {
        NavigationPathStatus Status = NavigationPathStatus::Unavailable;
        std::vector<glm::vec3> Points;
    };

    // Owns a mutable Detour tile and the query state for that tile.
    class NavigationQuery
    {
    public:
        NavigationQuery();
        ~NavigationQuery();

        NavigationQuery(const NavigationQuery&) = delete;
        NavigationQuery& operator=(const NavigationQuery&) = delete;
        NavigationQuery(NavigationQuery&&) = delete;
        NavigationQuery& operator=(NavigationQuery&&) = delete;

        // A rejected load preserves the previous query state.
        [[nodiscard]] bool LoadBakedTile(const BakedNavigationTile& tile, std::string& outError);

        // Calls on one instance must be serialized. Only reachable paths have points.
        [[nodiscard]] NavigationPathResult FindPath(const glm::vec3& start, const glm::vec3& goal, const glm::vec3& searchHalfExtents);

    private:
        struct State;
        std::unique_ptr<State> m_State;
    };
}