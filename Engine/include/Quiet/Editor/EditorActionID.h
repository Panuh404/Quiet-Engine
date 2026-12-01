#pragma once

namespace Quiet::Editor
{
    enum class EditorActionID
    {
        NewScene,
        SaveScene,
        LoadScene,

        Undo,
        Redo,

        CreateEmptyActor,
        CreateNavigationBoundsVolume,
        BuildNavigation,
        DuplicateSelected,
        DeleteSelected,
        FocusSelected,

        ToggleSimulate,
        TogglePlay
    };
}