#include "Navigation/NavigationQuery.h"

#include <cmath>
#include <optional>
#include <utility>

#include <DetourNavMesh.h>
#include <DetourNavMeshQuery.h>
#include <DetourStatus.h>

#include "Navigation/NavigationBaker.h"

namespace Quiet::Navigation
{
    namespace
    {
        constexpr int NodeCapacity = 2048;
        constexpr int CorridorCapacity = 256;
        constexpr int StraightPathCapacity = CorridorCapacity + 2;
        constexpr unsigned short WalkFlag = 1;

        bool IsFinite(const glm::vec3& value)
        {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
        }

        std::optional<NavigationPathStatus> QueryError(dtStatus status)
        {
            if (dtStatusDetail(status, DT_OUT_OF_NODES))        return NavigationPathStatus::OutOfNodes;
            if (dtStatusDetail(status, DT_BUFFER_TOO_SMALL))    return NavigationPathStatus::BufferTooSmall;
            if (dtStatusFailed(status) || !dtStatusSucceed(status))  return NavigationPathStatus::QueryFailed;
            return std::nullopt;
        }
    }

    struct NavigationQuery::State
    {
        // Reverse destruction order releases the query, navmesh, then tile bytes.
        std::vector<unsigned char> TileBytes;
        dtNavMesh NavMesh;
        dtNavMeshQuery Query;
    };

    NavigationQuery::NavigationQuery() = default;
    NavigationQuery::~NavigationQuery() = default;

    bool NavigationQuery::LoadBakedTile(const BakedNavigationTile& tile, std::string& outError)
    {
        const auto bytes = tile.GetBytes();
        if (bytes.empty())
        {
            outError = "Cannot load an empty navigation tile.";
            return false;
        }

        auto candidate = std::make_unique<State>();
        candidate->TileBytes.assign(bytes.begin(), bytes.end());

        // Detour borrows this mutable copy. BakeNavigationTile supplies an int-sized payload.
        const dtStatus meshStatus = candidate->NavMesh.init(candidate->TileBytes.data(), static_cast<int>(candidate->TileBytes.size()), 0);
        if (QueryError(meshStatus))
        {
            outError = "Detour navmesh initialization failed with status " + std::to_string(meshStatus) + ".";
            return false;
        }

        const dtStatus queryStatus = candidate->Query.init(&candidate->NavMesh, NodeCapacity);
        if (QueryError(queryStatus))
        {
            outError = "Detour query initialization failed with status " + std::to_string(queryStatus) + ".";
            return false;
        }

        m_State = std::move(candidate);
        outError.clear();
        return true;
    }

    NavigationPathResult NavigationQuery::FindPath(const glm::vec3& start, const glm::vec3& goal, const glm::vec3& searchHalfExtents)
    {
        if (!m_State)
            return {NavigationPathStatus::Unavailable, {}};

        if (!IsFinite(searchHalfExtents) || searchHalfExtents.x < 0.0f ||
            searchHalfExtents.y < 0.0f || searchHalfExtents.z < 0.0f ||
            !IsFinite(start - searchHalfExtents) || !IsFinite(start + searchHalfExtents) ||
            !IsFinite(goal - searchHalfExtents) || !IsFinite(goal + searchHalfExtents))
        {
            return {NavigationPathStatus::InvalidInput, {}};
        }

        dtQueryFilter filter;
        filter.setIncludeFlags(WalkFlag);
        const float extents[] = {searchHalfExtents.x, searchHalfExtents.y, searchHalfExtents.z};

        const dtNavMesh& navMesh = m_State->NavMesh;
        const dtNavMeshParams& params = *navMesh.getParams();
        const dtMeshHeader& tile = *navMesh.getTile(0)->header;

        const auto fitsTileRange = [](float minimum, float maximum, float origin, float tileSize)
        {
            const float first = (minimum - origin) / tileSize;
            const float last = (maximum - origin) / tileSize;
            return first >= -1.0f && last < 2.0f;
        };

        const auto project = [&](const glm::vec3& point, dtPolyRef& ref, float* nearest) -> std::optional<NavigationPathStatus>
        {
            const glm::vec3 minimum = point - searchHalfExtents;
            const glm::vec3 maximum = point + searchHalfExtents;

            if (maximum.x < tile.bmin[0] || minimum.x > tile.bmax[0] ||
                maximum.z < tile.bmin[2] || minimum.z > tile.bmax[2])
            {
                ref = 0;
                return std::nullopt;
            }

            if (!fitsTileRange(minimum.x, maximum.x, params.orig[0], params.tileWidth) ||
                !fitsTileRange(minimum.z, maximum.z, params.orig[2], params.tileHeight))
            {
                return NavigationPathStatus::InvalidInput;
            }

            const float center[] = {point.x, point.y, point.z};
            return QueryError(m_State->Query.findNearestPoly(center, extents, &filter, &ref, nearest));
        };

        dtPolyRef startRef = 0;
        float projectedStart[3]{};
        if (const auto error = project(start, startRef, projectedStart))
            return {*error, {}};

        if (startRef == 0)
            return {NavigationPathStatus::StartPolygonMissing, {}};

        dtPolyRef goalRef = 0;
        float projectedGoal[3]{};
        if (const auto error = project(goal, goalRef, projectedGoal))
            return {*error, {}};

        if (goalRef == 0)
            return {NavigationPathStatus::GoalPolygonMissing, {}};

        dtPolyRef corridor[CorridorCapacity]{};
        int corridorCount = 0;
        const dtStatus pathStatus = m_State->Query.findPath(
            startRef, goalRef, projectedStart, projectedGoal, &filter,
            corridor, &corridorCount, CorridorCapacity);

        if (const auto error = QueryError(pathStatus))
            return {*error, {}};

        if (corridorCount == 0)
            return {NavigationPathStatus::QueryFailed, {}};

        if (dtStatusDetail(pathStatus, DT_PARTIAL_RESULT) || corridor[corridorCount - 1] != goalRef)
        {
            return {NavigationPathStatus::Unreachable, {}};
        }

        float points[StraightPathCapacity * 3]{};
        unsigned char flags[StraightPathCapacity]{};
        int pointCount = 0;
        const dtStatus straightStatus = m_State->Query.findStraightPath(
            projectedStart, projectedGoal, corridor, corridorCount, points,
            flags, nullptr, &pointCount, StraightPathCapacity);

        if (const auto error = QueryError(straightStatus))
            return {*error, {}};

        if (dtStatusDetail(straightStatus, DT_PARTIAL_RESULT) || pointCount == 0 || (flags[pointCount - 1] & DT_STRAIGHTPATH_END) == 0)
            return {NavigationPathStatus::QueryFailed, {}};

        NavigationPathResult result{NavigationPathStatus::Reachable, {}};
        result.Points.reserve(pointCount);
        for (int i = 0; i < pointCount; ++i)
        {
            const float* point = points + 3 * i;
            result.Points.emplace_back(point[0], point[1], point[2]);
        }
        return result;
    }
}