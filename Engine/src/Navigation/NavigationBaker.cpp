#include "Navigation/NavigationBaker.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <utility>
#include <bit>
#include <cstring>
#include <fstream>

#include <DetourAlloc.h>
#include <DetourNavMesh.h>
#include <DetourNavMeshBuilder.h>
#include <Recast.h>

#include "Quiet/Math/Geometry.h"

namespace Quiet::Navigation
{
    bool BakeNavigationTile(
        std::span<const glm::vec3> positions,
        std::span<const Assets::MeshIndex> indices,
        BakedNavigationTile& outTile,
        std::string& outError)
    {
        const auto fail = [&](const char* message)
        {
            outError = message;
            return false;
        };

        constexpr int maxInt = std::numeric_limits<int>::max();
        if (positions.empty() || indices.empty() || indices.size() % 3 != 0)
            return fail("Navigation bake requires indexed triangles.");

        if (positions.size() > maxInt / 3 || indices.size() > maxInt)
            return fail("Navigation geometry exceeds Recast's input index range.");

        // Recast expects packed XYZ floats and signed integer indices.
        std::vector<float> vertices;
        vertices.reserve(3 * positions.size());
        for (const glm::vec3& position : positions)
        {
            if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z))
            {
                return fail("Navigation geometry contains a non-finite position.");
            }

            vertices.push_back(position.x);
            vertices.push_back(position.y);
            vertices.push_back(position.z);
        }

        constexpr float infinity = std::numeric_limits<float>::infinity();
        float boundsMin[] = {infinity, infinity, infinity};
        float boundsMax[] = {-infinity, -infinity, -infinity};

        std::vector<int> triangles;
        triangles.reserve(indices.size());
        for (const Assets::MeshIndex index : indices)
        {
            if (index >= positions.size())
                return fail("Navigation geometry contains an out-of-range vertex index.");

            triangles.push_back(static_cast<int>(index));
            const float* position = vertices.data() + 3 * static_cast<std::size_t>(index);
            for (int axis = 0; axis < 3; ++axis)
            {
                boundsMin[axis] = std::min(boundsMin[axis], position[axis]);
                boundsMax[axis] = std::max(boundsMax[axis], position[axis]);
            }
        }

        constexpr float agentHeight = 1.75f;
        constexpr float agentRadius = 0.50f;
        constexpr float agentClimb = 0.25f;
        constexpr float cellSize = 0.25f;
        constexpr float cellHeight = 0.125f;
        constexpr int maxTileCoordinate = std::numeric_limits<unsigned short>::max();
        constexpr std::int64_t maxGridCells = 4 * 1024 * 1024;

        rcConfig config{};
        config.cs = cellSize;
        config.ch = cellHeight;
        config.walkableSlopeAngle = 45.0f;
        config.walkableHeight = static_cast<int>(std::ceil(agentHeight / cellHeight));
        config.walkableClimb = static_cast<int>(std::floor(agentClimb / cellHeight));
        config.walkableRadius = static_cast<int>(std::ceil(agentRadius / cellSize));
        config.maxVertsPerPoly = DT_VERTS_PER_POLYGON;
        config.maxSimplificationError = 0.5f;
        config.detailSampleDist = 6.0f * cellSize;
        config.detailSampleMaxError = cellHeight;

        const int vertexCount = static_cast<int>(positions.size());
        const int triangleCount = static_cast<int>(indices.size() / 3);
        std::copy_n(boundsMin, 3, config.bmin);
        std::copy_n(boundsMax, 3, config.bmax);

        config.bmin[0] -= cellSize;
        config.bmin[1] -= cellHeight;
        config.bmin[2] -= cellSize;
        config.bmax[0] += cellSize;
        config.bmax[1] += agentHeight + 2.0f * cellHeight;
        config.bmax[2] += cellSize;

        const float widthCells = (config.bmax[0] - config.bmin[0]) / cellSize;
        const float depthCells = (config.bmax[2] - config.bmin[2]) / cellSize;
        const float heightCells = (config.bmax[1] - config.bmin[1]) / cellHeight;
        if (!(widthCells >= 1.0f && widthCells < maxTileCoordinate &&
              depthCells >= 1.0f && depthCells < maxTileCoordinate &&
              heightCells >= config.walkableHeight && heightCells <= RC_SPAN_MAX_HEIGHT))
        {
            return fail("Navigation geometry exceeds the single-tile coordinate range.");
        }

        rcCalcGridSize(config.bmin, config.bmax, config.cs, &config.width, &config.height);
        if (static_cast<std::int64_t>(config.width) * config.height > maxGridCells)
            return fail("Navigation bake exceeds the single-tile grid limit.");

        rcContext context(false);
        std::unique_ptr<rcHeightfield, decltype(&rcFreeHeightField)> heightfield{rcAllocHeightfield(), rcFreeHeightField};
        if (!heightfield || !rcCreateHeightfield(&context, *heightfield, config.width, config.height, config.bmin, config.bmax, config.cs, config.ch))
        {
            return fail("Recast could not create the navigation heightfield.");
        }

        std::vector<unsigned char> areas(triangleCount, RC_NULL_AREA);
        rcMarkWalkableTriangles(&context, config.walkableSlopeAngle, vertices.data(), vertexCount, triangles.data(), triangleCount, areas.data());
        if (!rcRasterizeTriangles(&context, vertices.data(), vertexCount, triangles.data(), areas.data(), triangleCount, *heightfield, config.walkableClimb))
        {
            return fail("Recast could not rasterize the navigation triangles.");
        }

        rcFilterLowHangingWalkableObstacles(&context, config.walkableClimb, *heightfield);
        rcFilterLedgeSpans(&context, config.walkableHeight, config.walkableClimb, *heightfield);
        rcFilterWalkableLowHeightSpans(&context, config.walkableHeight, *heightfield);

        constexpr int maxCompactSpanOffset = (1 << 24) - 1;
        int walkableSpanCount = 0;

        const int columnCount = config.width * config.height;
        for (int column = 0; column < columnCount; ++column)
        {
            int columnSpanCount = 0;
            for (const rcSpan* span = heightfield->spans[column]; span; span = span->next)
            {
                if (span->area != RC_NULL_AREA)
                    ++columnSpanCount;
            }

            if (columnSpanCount > RC_NOT_CONNECTED)
                return fail("Navigation geometry exceeds Recast's walkable layers per column.");

            walkableSpanCount += columnSpanCount;
            if (walkableSpanCount > maxCompactSpanOffset)
                return fail("Navigation geometry exceeds Recast's compact span offset range.");
        }

        if (walkableSpanCount == 0)
            return fail("Navigation geometry has no walkable spans.");

        std::unique_ptr<rcCompactHeightfield, decltype(&rcFreeCompactHeightfield)> compact{rcAllocCompactHeightfield(), rcFreeCompactHeightfield};
        if (!compact || !rcBuildCompactHeightfield(&context, config.walkableHeight, config.walkableClimb, *heightfield, *compact))
        {
            return fail("Recast could not build the compact navigation heightfield.");
        }
        heightfield.reset();

        if (!rcErodeWalkableArea(&context, config.walkableRadius, *compact))
            return fail("Recast could not apply navigation agent clearance.");

        // This single tile uses borderSize == 0, so every row is swept.
        constexpr int leftDirection = 0;
        const int sweepCapacity = std::max(compact->width, compact->height);
        int possibleRegionCount = 0;

        for (int z = 0; z < compact->height; ++z)
        {
            int rowSweepCount = 0;
            for (int x = 0; x < compact->width; ++x)
            {
                const int column = x + z * compact->width;
                const rcCompactCell& cell = compact->cells[column];
                for (unsigned int i = cell.index; i < cell.index + cell.count; ++i)
                {
                    const unsigned char area = compact->areas[i];
                    if (area == RC_NULL_AREA)
                        continue;

                    const int left = rcGetCon(compact->spans[i], leftDirection);
                    if (x > 0 && left != RC_NOT_CONNECTED &&
                        compact->areas[compact->cells[column - 1].index + left] == area)
                    {
                        continue;
                    }

                    ++rowSweepCount;
                    if (rowSweepCount >= sweepCapacity)
                        return fail("Navigation geometry exceeds Recast's monotone row sweep capacity.");

                    ++possibleRegionCount;
                    if (possibleRegionCount >= RC_BORDER_REG)
                        return fail("Navigation geometry exceeds the single-tile region budget.");
                }
            }
        }

        if (!rcBuildRegionsMonotone(&context, *compact, config.borderSize, config.minRegionArea, config.mergeRegionArea))
        {
            return fail("Recast could not build the navigation regions.");
        }

        std::unique_ptr<rcContourSet, decltype(&rcFreeContourSet)> contours{rcAllocContourSet(), rcFreeContourSet};
        if (!contours || !rcBuildContours(&context, *compact, config.maxSimplificationError, config.maxEdgeLen, *contours))
        {
            return fail("Recast could not build the navigation contours.");
        }
        if (contours->nconts == 0)
            return fail("Navigation geometry has no contours after agent clearance.");

        std::unique_ptr<rcPolyMesh, decltype(&rcFreePolyMesh)> polygons{rcAllocPolyMesh(), rcFreePolyMesh};
        if (!polygons || !rcBuildPolyMesh(&context, *contours, config.maxVertsPerPoly, *polygons))
        {
            return fail("Recast could not build the navigation polygon mesh.");
        }
        contours.reset();
        if (polygons->npolys == 0)
            return fail("Navigation bake produced no polygons.");

        if (polygons->npolys >= DT_EXT_LINK)
            return fail("Navigation polygon count exceeds Detour's internal link range.");

        std::unique_ptr<rcPolyMeshDetail, decltype(&rcFreePolyMeshDetail)> detail{rcAllocPolyMeshDetail(), rcFreePolyMeshDetail};
        if (!detail || !rcBuildPolyMeshDetail(&context, *polygons, *compact, config.detailSampleDist, config.detailSampleMaxError, *detail))
        {
            return fail("Recast could not build the navigation height detail.");
        }

        constexpr auto maxDetailVertexOffset = std::numeric_limits<unsigned short>::max();
        unsigned int extraDetailVertexCount = 0;

        for (int i = 0; i < polygons->npolys; ++i)
        {
            const unsigned short* polygon = polygons->polys + i * 2 * polygons->nvp;
            const auto baseVertexCount = static_cast<unsigned int>(std::find(polygon, polygon + polygons->nvp, RC_MESH_NULL_IDX) - polygon);
            const unsigned int detailVertexCount = detail->meshes[i * 4 + 1];

            if (detailVertexCount < baseVertexCount)
                return fail("Recast height detail has fewer vertices than its polygon.");

            extraDetailVertexCount += detailVertexCount - baseVertexCount;
            if (extraDetailVertexCount > maxDetailVertexOffset)
                return fail("Navigation height detail exceeds Detour's vertex offset range.");
        }

        std::fill_n(polygons->flags, polygons->npolys, 1);
        std::fill_n(polygons->areas, polygons->npolys, 0);

        dtNavMeshCreateParams params{};
        params.verts = polygons->verts;
        params.vertCount = polygons->nverts;
        params.polys = polygons->polys;
        params.polyFlags = polygons->flags;
        params.polyAreas = polygons->areas;
        params.polyCount = polygons->npolys;
        params.nvp = polygons->nvp;
        params.detailMeshes = detail->meshes;
        params.detailVerts = detail->verts;
        params.detailVertsCount = detail->nverts;
        params.detailTris = detail->tris;
        params.detailTriCount = detail->ntris;
        params.walkableHeight = agentHeight;
        params.walkableRadius = agentRadius;
        params.walkableClimb = agentClimb;
        params.cs = polygons->cs;
        params.ch = polygons->ch;
        std::copy_n(polygons->bmin, 3, params.bmin);
        std::copy_n(polygons->bmax, 3, params.bmax);

        unsigned char* rawTile = nullptr;
        int tileSize = 0;
        const bool created = dtCreateNavMeshData(&params, &rawTile, &tileSize);
        std::unique_ptr<unsigned char, decltype(&dtFree)> tile{rawTile, dtFree};

        if (!created || !tile || tileSize <= 0)
            return fail("Detour could not create the navigation tile data.");

        outTile.m_Bytes.assign(tile.get(), tile.get() + tileSize);
        outError.clear();
        return true;
    }

    bool BakeNavigationTile(
        std::span<const glm::vec3> positions,
        std::span<const Assets::MeshIndex> indices,
        const Math::AABB& bounds,
        BakedNavigationTile& outTile,
        std::string& outError)
    {
        const auto fail = [&](const char* message)
        {
            outError = message;
            return false;
        };

        for (int axis = 0; axis < 3; ++axis)
        {
            if (!std::isfinite(bounds.Min[axis]) ||
                !std::isfinite(bounds.Max[axis]) ||
                bounds.Min[axis] >= bounds.Max[axis])
            {
                return fail("Navigation bake bounds must be finite with a positive size on every axis.");
            }
        }

        if (positions.empty() || indices.empty() || indices.size() % 3 != 0)
            return fail("Navigation bake requires indexed triangles.");

        constexpr auto maxPositions = static_cast<std::size_t>(std::numeric_limits<int>::max() / 3);
        if (positions.size() > maxPositions || indices.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()))
        {
            return fail("Navigation geometry exceeds Recast's input index range.");
        }

        for (const glm::vec3& position : positions)
        {
            if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z))
                return fail("Navigation geometry contains a non-finite position.");
        }

        for (const Assets::MeshIndex index : indices)
        {
            if (index >= positions.size())
                return fail("Navigation geometry contains an out-of-range vertex index.");
        }

        std::vector<glm::vec3> clippedPositions;
        std::vector<Assets::MeshIndex> clippedIndices;
        std::vector<glm::dvec3> polygon;
        std::vector<glm::dvec3> nextPolygon;
        polygon.reserve(9);
        nextPolygon.reserve(9);

        const auto clipAgainstPlane = [&](int axis, double plane, double inward)
        {
            if (polygon.empty()) return;

            nextPolygon.clear();
            glm::dvec3 previous = polygon.back();
            double previousDistance = inward * (previous[axis] - plane);

            for (const glm::dvec3& current : polygon)
            {
                const double currentDistance = inward * (current[axis] - plane);
                const bool crossesPlane = (previousDistance < 0.0 && currentDistance > 0.0) || (previousDistance > 0.0 && currentDistance < 0.0);
                if (crossesPlane)
                {
                    const double t = previousDistance / (previousDistance - currentDistance);
                    glm::dvec3 intersection = glm::mix(previous, current, t);
                    intersection[axis] = plane;
                    nextPolygon.push_back(intersection);
                }

                if (currentDistance >= 0.0)
                    nextPolygon.push_back(current);

                previous = current;
                previousDistance = currentDistance;
            }

            polygon.swap(nextPolygon);
        };

        for (std::size_t triangle = 0; triangle < indices.size(); triangle += 3)
        {
            polygon.clear();
            for (std::size_t corner = 0; corner < 3; ++corner)
                polygon.emplace_back(positions[indices[triangle + corner]]);

            for (int axis = 0; axis < 3 && polygon.size() >= 3; ++axis)
            {
                clipAgainstPlane(axis, bounds.Min[axis], 1.0);
                clipAgainstPlane(axis, bounds.Max[axis], -1.0);
            }

            if (polygon.size() < 3) continue;

            const glm::vec3 a(polygon.front());
            for (std::size_t corner = 1; corner + 1 < polygon.size(); ++corner)
            {
                const glm::vec3 b(polygon[corner]);
                const glm::vec3 c(polygon[corner + 1]);

                const glm::dvec3 normal = glm::cross(glm::dvec3(b) - glm::dvec3(a), glm::dvec3(c) - glm::dvec3(a));
                if (glm::dot(normal, normal) == 0.0) continue;

                if (clippedPositions.size() > maxPositions - 3)
                    return fail("Clipped navigation geometry exceeds Recast's input index range.");

                const auto first = static_cast<Assets::MeshIndex>(clippedPositions.size());
                clippedPositions.insert(clippedPositions.end(), {a, b, c});
                clippedIndices.insert(clippedIndices.end(), {first, first + 1, first + 2});
            }
        }

        if (clippedIndices.empty())
            return fail("No navigation triangles intersect the bounds volume.");

        return BakeNavigationTile(clippedPositions, clippedIndices, outTile, outError);
    }

    bool LoadCookedNavigationTile(
        const std::filesystem::path& path,
        BakedNavigationTile& outTile,
        std::string& outError)
    {
        const auto fail = [&](const char* message)
        {
            outError = message;
            return false;
        };

        if constexpr (std::endian::native != std::endian::little)
            return fail("QNAV v1 requires a little-endian runtime.");

        std::ifstream input(path, std::ios::binary | std::ios::ate);
        if (!input)
            return fail("Could not open the navigation file.");

        constexpr auto fileHeaderSize = static_cast<std::streamoff>(sizeof(CookedNavigationHeader));
        const std::streamoff fileSize = input.tellg();
        if (fileSize < fileHeaderSize + static_cast<std::streamoff>(sizeof(dtMeshHeader)) || fileSize - fileHeaderSize > std::numeric_limits<int>::max())
        {
            return fail("Invalid navigation file size.");
        }

        input.seekg(0);
        char fileHeader[sizeof(CookedNavigationHeader)]{};
        dtMeshHeader header{};
        if (!input.read(fileHeader, sizeof(fileHeader)) || std::memcmp(fileHeader, CookedNavigationHeader, sizeof(fileHeader)) != 0)
        {
            return fail("Invalid QNAV signature or unsupported file version.");
        }

        if (!input.read(reinterpret_cast<char*>(&header), sizeof(header)) || header.magic != DT_NAVMESH_MAGIC || header.version != DT_NAVMESH_VERSION)
        {
            return fail("Invalid Detour tile signature or version.");
        }

        constexpr int maxVertexCount = std::numeric_limits<unsigned short>::max();
        if (header.x != 0 || header.y != 0 || header.layer != 0 ||
            header.offMeshConCount != 0 || header.offMeshBase != header.polyCount ||
            header.bvNodeCount != 0 ||
            header.polyCount <= 0 || header.polyCount >= DT_EXT_LINK ||
            header.vertCount < 3 || header.vertCount >= maxVertexCount ||
            header.maxLinkCount <= 0 ||
            header.maxLinkCount > header.polyCount * DT_VERTS_PER_POLYGON * 3 ||
            header.detailMeshCount != header.polyCount ||
            header.detailVertCount < 0 || header.detailVertCount > maxVertexCount ||
            header.detailTriCount <= 0 || header.detailTriCount > header.polyCount * 255)
        {
            return fail("Unsupported or invalid Detour tile counts.");
        }

        for (int axis = 0; axis < 3; ++axis)
        {
            const float extent = header.bmax[axis] - header.bmin[axis];
            if (!std::isfinite(header.bmin[axis]) || !std::isfinite(header.bmax[axis]) ||
                !std::isfinite(extent) || extent <= 0.0f)
            {
                return fail("Invalid Detour tile bounds.");
            }
        }

        if (!std::isfinite(header.walkableHeight) || header.walkableHeight <= 0.0f ||
            !std::isfinite(header.walkableRadius) || header.walkableRadius < 0.0f ||
            !std::isfinite(header.walkableClimb) || header.walkableClimb < 0.0f)
        {
            return fail("Invalid Detour agent settings.");
        }

        // Detour lays out each section on a four-byte boundary.
        const auto align4 = [](std::size_t size) { return (size + 3) & ~std::size_t{3}; };
        const auto polygonCount = static_cast<std::size_t>(header.polyCount);
        const auto vertexCount = static_cast<std::size_t>(header.vertCount);
        const auto detailVertexCount = static_cast<std::size_t>(header.detailVertCount);
        const auto detailTriangleCount = static_cast<std::size_t>(header.detailTriCount);

        const auto verticesOffset = align4(sizeof(dtMeshHeader));
        const auto polygonsOffset = verticesOffset + align4(sizeof(float) * 3 * vertexCount);
        const auto linksOffset = polygonsOffset + align4(sizeof(dtPoly) * polygonCount);
        const auto detailsOffset = linksOffset + align4(sizeof(dtLink) * static_cast<std::size_t>(header.maxLinkCount));
        const auto detailVerticesOffset = detailsOffset + align4(sizeof(dtPolyDetail) * polygonCount);
        const auto detailTrianglesOffset = detailVerticesOffset + align4(sizeof(float) * 3 * detailVertexCount);
        const auto payloadSize = detailTrianglesOffset + align4(4 * detailTriangleCount);

        if (payloadSize != static_cast<std::size_t>(fileSize - fileHeaderSize))
            return fail("Detour tile sections do not match the file size.");

        std::vector<unsigned char> bytes(payloadSize);
        input.seekg(fileHeaderSize);
        if (!input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())))
        {
            return fail("Could not read the complete Detour tile.");
        }

        const auto readValue = [&](std::size_t offset, auto& value)
        {
            std::memcpy(&value, bytes.data() + offset, sizeof(value));
        };

        const auto finiteVertices = [&](std::size_t offset, std::size_t count)
        {
            for (std::size_t i = 0; i < count * 3; ++i)
            {
                float value{};
                readValue(offset + i * sizeof(float), value);
                if (!std::isfinite(value)) return false;
            }
            return true;
        };

        if (!finiteVertices(verticesOffset, vertexCount) ||
            !finiteVertices(detailVerticesOffset, detailVertexCount))
        {
            return fail("Detour tile contains a non-finite vertex.");
        }

        for (std::size_t i = 0; i < polygonCount; ++i)
        {
            dtPoly polygon{};
            dtPolyDetail detail{};
            readValue(polygonsOffset + i * sizeof(polygon), polygon);
            readValue(detailsOffset + i * sizeof(detail), detail);

            if (polygon.getType() != DT_POLYTYPE_GROUND ||
                polygon.vertCount < 3 || polygon.vertCount > DT_VERTS_PER_POLYGON)
            {
                return fail("Invalid Detour ground polygon.");
            }

            for (unsigned int corner = 0; corner < polygon.vertCount; ++corner)
            {
                if (polygon.verts[corner] >= vertexCount || polygon.neis[corner] > polygonCount)
                    return fail("Invalid Detour polygon vertex or neighbour index.");
            }

            if (detail.vertBase > detailVertexCount ||
                detail.vertCount > detailVertexCount - detail.vertBase ||
                detail.triBase > detailTriangleCount ||
                detail.triCount == 0 || detail.triCount > detailTriangleCount - detail.triBase)
            {
                return fail("Invalid Detour polygon detail range.");
            }

            const unsigned int localVertexCount = polygon.vertCount + detail.vertCount;
            for (std::size_t triangle = 0; triangle < detail.triCount; ++triangle)
            {
                const std::size_t offset = detailTrianglesOffset + (detail.triBase + triangle) * 4;
                for (std::size_t corner = 0; corner < 3; ++corner)
                {
                    if (bytes[offset + corner] >= localVertexCount)
                        return fail("Invalid Detour detail triangle index.");
                }
            }
        }

        outTile.m_Bytes = std::move(bytes);
        outError.clear();
        return true;
    }

    bool ExtractNavigationSurfaceTriangles(
        const BakedNavigationTile& tile,
        std::vector<glm::vec3>& outVertices,
        std::string& outError)
    {
        const auto bytes = tile.GetBytes();
        if (bytes.empty())
        {
            outError = "Cannot preview an empty navigation tile.";
            return false;
        }

        // Detour modifies and borrows this copy. The navmesh is destroyed first.
        std::vector<unsigned char> scratch(bytes.begin(), bytes.end());
        dtNavMesh navMesh;
        const dtStatus status = navMesh.init(scratch.data(), static_cast<int>(scratch.size()), 0);
        if (dtStatusFailed(status) || !dtStatusSucceed(status))
        {
            outError = "Detour could not initialize the preview tile.";
            return false;
        }

        const dtNavMesh& readOnlyMesh = navMesh;
        const dtMeshTile* meshTile = readOnlyMesh.getTile(0);
        if (!meshTile || !meshTile->header || meshTile->header->detailTriCount <= 0)
        {
            outError = "The navigation tile has no preview triangles.";
            return false;
        }

        std::vector<glm::vec3> vertices;
        vertices.reserve(static_cast<std::size_t>(meshTile->header->detailTriCount) * 3);

        for (int polygonIndex = 0; polygonIndex < meshTile->header->detailMeshCount; ++polygonIndex)
        {
            const dtPoly& polygon = meshTile->polys[polygonIndex];
            const dtPolyDetail& detail = meshTile->detailMeshes[polygonIndex];

            for (unsigned int i = 0; i < detail.triCount; ++i)
            {
                const auto* triangle = meshTile->detailTris + (detail.triBase + i) * 4;
                for (int corner = 0; corner < 3; ++corner)
                {
                    const unsigned int index = triangle[corner];
                    const float* vertex = index < polygon.vertCount
                        ? meshTile->verts + polygon.verts[index] * 3
                        : meshTile->detailVerts + (detail.vertBase + index - polygon.vertCount) * 3;
                    vertices.emplace_back(vertex[0], vertex[1], vertex[2]);
                }
            }
        }

        outVertices = std::move(vertices);
        outError.clear();
        return true;
    }
}
