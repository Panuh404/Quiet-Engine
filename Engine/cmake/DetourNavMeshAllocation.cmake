get_target_property(detour_source_dir Detour SOURCE_DIR)
get_target_property(detour_sources Detour SOURCES)
set(detour_original "${detour_source_dir}/Source/DetourNavMesh.cpp")

if(NOT "${detour_original}" IN_LIST detour_sources)
    message(FATAL_ERROR "Expected pinned DetourNavMesh.cpp in the Detour target")
endif()

file(READ "${detour_original}" detour_source)
string(REPLACE "\r\n" "\n" detour_source "${detour_source}")

string(CONCAT detour_old_init
    "\tm_tiles = (dtMeshTile*)dtAlloc(sizeof(dtMeshTile)*m_maxTiles, DT_ALLOC_PERM);\n"
    "\tif (!m_tiles)\n"
    "\t\treturn DT_FAILURE | DT_OUT_OF_MEMORY;\n"
    "\tm_posLookup = (dtMeshTile**)dtAlloc(sizeof(dtMeshTile*)*m_tileLutSize, DT_ALLOC_PERM);\n"
    "\tif (!m_posLookup)\n"
    "\t\treturn DT_FAILURE | DT_OUT_OF_MEMORY;\n"
    "\tmemset(m_tiles, 0, sizeof(dtMeshTile)*m_maxTiles);\n"
)

string(CONCAT detour_fixed_init
    "\tm_tiles = (dtMeshTile*)dtAlloc(sizeof(dtMeshTile)*m_maxTiles, DT_ALLOC_PERM);\n"
    "\tif (!m_tiles)\n"
    "\t{\n"
    "\t\tm_maxTiles = 0;\n"
    "\t\treturn DT_FAILURE | DT_OUT_OF_MEMORY;\n"
    "\t}\n"
    "\tmemset(m_tiles, 0, sizeof(dtMeshTile)*m_maxTiles);\n"
    "\tm_posLookup = (dtMeshTile**)dtAlloc(sizeof(dtMeshTile*)*m_tileLutSize, DT_ALLOC_PERM);\n"
    "\tif (!m_posLookup)\n"
    "\t\treturn DT_FAILURE | DT_OUT_OF_MEMORY;\n"
)

string(FIND "${detour_source}" "${detour_old_init}" detour_init_offset)
if(detour_init_offset EQUAL -1)
    message(FATAL_ERROR "Recheck the Detour allocation fix against the selected Recast pin")
endif()

string(REPLACE "${detour_old_init}" "${detour_fixed_init}"
    detour_fixed_source "${detour_source}")

set(detour_generated_dir "${CMAKE_CURRENT_BINARY_DIR}/QuietGenerated/Detour")
set(detour_generated "${detour_generated_dir}/DetourNavMesh.cpp")
file(MAKE_DIRECTORY "${detour_generated_dir}")
file(CONFIGURE OUTPUT "${detour_generated}"
    CONTENT "// Quiet Engine change: make failed navmesh initialization safe to destroy.\n${detour_fixed_source}"
    @ONLY NEWLINE_STYLE UNIX
)

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${detour_original}")
list(REMOVE_ITEM detour_sources "${detour_original}")
list(APPEND detour_sources "${detour_generated}")
set_property(TARGET Detour PROPERTY SOURCES "${detour_sources}")
