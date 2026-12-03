#include "Quiet/Core/Log.h"
#include "Quiet/Core/Application.h"
#include "Quiet/Platform/Window.h"
#include "Quiet/Scene/SceneDocument.h"

#include "Quiet/UI/Widgets/Label.h"
#include "Quiet/UI/Widgets/Panel.h"
#include "Quiet/UI/Widgets/Button.h"
#include "Quiet/UI/Layout/VerticalBox.h"
#include "Quiet/UI/Layout/HorizontalBox.h"

#include <span>
#include <stdexcept>
#include <utility>
#include <filesystem>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <optional>

#define GLM_FORCE_RADIANS
#define GLM_FORCE_DEPTH_ZERO_TO_ONE
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "imgui.h"
#include "Editor/Viewport/EditorViewportProjection.h"
#include "GLFW/glfw3.h"
#include "Quiet/Editor/EditorCommands.h"
#include "Quiet/Input/Input.h"
#include "Physics/PhysicsSubsystem.h"
#include "Audio/AudioSubsystem.h"
#include "Navigation/NavigationBaker.h"

#include "Quiet/Editor/EditorController.h"
#include "Quiet/Editor/EditorRuntimeController.h"
#include "Quiet/Editor/EditorSceneWorkflow.h"
#include "Quiet/Project/ProjectAssetLoader.h"
#include "Quiet/Project/ProjectWorkflow.h"
#include "Quiet/Renderer/RenderConventions.h"

#include "Quiet/Core/UUID.h"
#include "Quiet/Math/Geometry.h"
#include "Quiet/Project/AssetRecord.h"
#include "Quiet/Project/AssetRegistry.h"
#include "Quiet/Project/RuntimeAssetLoader.h"
#include "Quiet/Project/RuntimeManifest.h"
#include "Quiet/UI/UIDocument.h"

#include "Renderer/UI/ImGuiLayer.h"
#include "Renderer/UI/ImGuiTexturePreview.h"
#include "Renderer/UI/ImGuiTheme.h"
#include "Renderer/Vulkan/VulkanRenderer.h"
#include "Renderer/Vulkan/Mesh/StaticMesh.h"
#include "Renderer/Vulkan/Mesh/StaticMeshMaterialResources.h"
#include "Renderer/Vulkan/Mesh/MeshLibrary.h"
#include "Renderer/Vulkan/Mesh/MeshPrimitives.h"
#include "Renderer/Vulkan/Texture/TextureLibrary.h"

#include "Scene/Scene.h"
#include "Scene/Camera/FreeCamera.h"
#include "Scene/Camera/CameraController.h"
#include "Scene/Camera/CameraPilotUtils.h"

namespace
{
    const char* ToString(const Quiet::Core::AppMode mode)
    {
        switch (mode)
        {
            case Quiet::Core::AppMode::Sandbox: return "Sandbox";
            case Quiet::Core::AppMode::Editor:  return "Editor";
            default:                            return "Unknown";
        }
    }

    Quiet::Renderer::Vulkan::CameraUniformData BuildSceneCameraUniformData(const Quiet::Scene::Actor& cameraActor, float aspect)
    {
        using namespace Quiet;

        const auto& transform = cameraActor.GetComponent<Scene::TransformComponent>().WorldTransform;
        const auto& camera = cameraActor.GetComponent<Scene::CameraComponent>();

        const float safeAspect = (aspect > 0.0f) ? aspect : 1.0f;
        const float safeFov = std::clamp(camera.FieldOfViewDegrees, 1.0f, 179.0f);
        const float safeNear = std::max(camera.NearClip, 0.001f);
        const float safeFar = std::max(camera.FarClip, safeNear + 0.001f);

        glm::mat4 rotation(1.0f);
        rotation = glm::rotate(rotation, glm::radians(transform.RotationDegrees.z), glm::vec3(0.0f, 0.0f, 1.0f));
        rotation = glm::rotate(rotation, glm::radians(transform.RotationDegrees.y), glm::vec3(0.0f, 1.0f, 0.0f));
        rotation = glm::rotate(rotation, glm::radians(transform.RotationDegrees.x), glm::vec3(1.0f, 0.0f, 0.0f));

        const glm::vec3 position = transform.Position;
        const glm::vec3 forward = glm::normalize(glm::vec3(rotation * glm::vec4(0.0f, 0.0f, -1.0f, 0.0f)));
        const glm::vec3 up = glm::normalize(glm::vec3(rotation * glm::vec4(0.0f, 1.0f, 0.0f, 0.0f)));

        Renderer::Vulkan::CameraUniformData data{};
        data.View = glm::lookAt(position, position + forward, up);
        data.Projection = glm::perspective(glm::radians(safeFov), safeAspect, safeNear, safeFar);

        if (Renderer::UseRenderProjectionYFlip)
        {
            data.Projection[1][1] *= -1.0f;
        }
        return data;
    }

    bool IsViewportNavigationButtonDown(const Quiet::Editor::ViewportNavigationMode mode, const Quiet::Input::Input& input)
    {
        using Quiet::Editor::ViewportNavigationMode;
        using Quiet::Input::MouseCode;

        switch (mode)
        {
            case ViewportNavigationMode::Fly:
                return input.IsMouseButtonDown(MouseCode::ButtonRight);

            case ViewportNavigationMode::Orbit:
                return input.IsMouseButtonDown(MouseCode::ButtonLeft);

            case ViewportNavigationMode::Pan:
                return input.IsMouseButtonDown(MouseCode::ButtonMiddle);

            case ViewportNavigationMode::None:
            default:
                return false;
        }
    }

    glm::vec3 ResolveViewportNavigationPivot(const Quiet::Scene::Scene& scene, const Quiet::Editor::EditorState& editorState, const Quiet::Scene::FreeCamera& camera)
    {
        const auto selectedActorID = editorState.Selection.GetPrimaryActorID();
        const bool selectedActorIsPilotedCamera = selectedActorID && selectedActorID == editorState.Selection.PilotedCameraActorID;

        if (selectedActorID && !selectedActorIsPilotedCamera)
        {
            const Quiet::Scene::Actor* actor = scene.FindActorByID(*selectedActorID);
            if (actor)
            {
                const Quiet::Scene::TransformComponent& transform = actor->GetComponent<Quiet::Scene::TransformComponent>();
                glm::vec3 pivot = transform.WorldTransform.Position;

                const Quiet::Scene::StaticMeshComponent* staticMesh = actor->TryGetComponent<Quiet::Scene::StaticMeshComponent>();
                if (staticMesh && staticMesh->IsValid())
                {
                    const auto& mesh = staticMesh->Mesh;
                    const auto localBounds = mesh->GetLocalBounds();

                    const Quiet::Math::AABB worldBounds = Quiet::Math::TransformAABB(transform.WorldTransform.ToMatrix(), localBounds.Min, localBounds.Max);
                    pivot = (worldBounds.Min + worldBounds.Max) * 0.5f;
                }

                return pivot;
            }
        }

        const glm::vec3 cameraPosition = camera.GetPosition();
        const glm::vec3 cameraForward = camera.GetForwardVector();
        if (std::abs(cameraForward.y) > 0.00001f)
        {
            const float groundDistance = -cameraPosition.y / cameraForward.y;
            if (groundDistance >= 0.25f && groundDistance <= 1000.0f)
            {
                return cameraPosition + cameraForward * groundDistance;
            }
        }

        return cameraPosition + cameraForward * 10.0f;
    }
}

namespace Quiet::Core
{
    Application::Application(AppSpec spec) : m_Spec(std::move(spec))
    {
        Log::Init();
        QUIET_CORE_INFO("Configured application mode: {}", ToString(m_Spec.Mode));

        InitializeCommonStartup();

        if (m_Spec.IsEditor())
        {
            InitializeEditorStartup();
        }
        else
        {
            InitializeSandboxStartup();
        }
    }

    Application::~Application()
    {
        ShutdownCommon();
        Log::Shutdown();
    }

    int Application::Run()
    {
        QUIET_CORE_INFO("Starting application: {} [{}]", m_Spec.Name, ToString(m_Spec.Mode));
        double previousTime = glfwGetTime();

        while (m_Running && !m_Window->ShouldClose())
        {
            const FrameContext frame = BeginFrame(previousTime);
            const bool frameCompleted = m_Spec.IsEditor()
                ? RunEditorFrame(frame)
                : RunSandboxFrame(frame);

            FinalizePlatformWindows(frameCompleted);
        }

        QUIET_CORE_INFO("Shutting down.");
        return 0;
    }

    bool Application::SetRuntimeUIScale(float scale)
    {
        if (!std::isfinite(scale) || scale < 0.25f || scale > 4.0f) return false;
        if (m_RuntimeUIScale == scale) return true;

        m_RuntimeUIScale = scale;
        m_RuntimeUIRoot.Invalidate(UI::InvalidationReason::Layout);
        return true;
    }

    void Application::ToggleMouseCapture()
    {
        SetMouseCaptureEnabled(!m_MouseCaptureEnabled);
    }

    void Application::SetMouseCaptureEnabled(bool enabled)
    {
        m_MouseCaptureEnabled = enabled;

        m_Input->SetCursorDisabled(enabled);
        m_Input->EnableRawMouseMotionIfSupported(enabled);
        m_Input->ResetMouseDelta();

        QUIET_CORE_TRACE("Mouse capture: {}.", enabled ? "enabled" : "disabled");
    }

    void Application::BeginEditorViewportNavigationCapture(Scene::Scene& activeScene, Editor::EditorState& editorState, const Editor::ViewportNavigationMode mode)
    {
        if (m_ViewportNavigationMode != Editor::ViewportNavigationMode::None || mode == Editor::ViewportNavigationMode::None)
        {
            return;
        }

        const auto [cursorX, cursorY] = m_Input->GetMousePosition();
        m_ViewportNavigationCursorX = cursorX;
        m_ViewportNavigationCursorY = cursorY;

        m_MouseCaptureBeforeViewportNavigation = m_MouseCaptureEnabled;
        m_ViewportNavigationMode = mode;

        if (mode == Editor::ViewportNavigationMode::Orbit || mode == Editor::ViewportNavigationMode::Pan)
        {
            m_ViewportNavigationPivot = ResolveViewportNavigationPivot(activeScene, editorState, *m_FreeCamera);
        }

        editorState.Viewport.NavigationCaptureRequested = Editor::ViewportNavigationMode::None;
        editorState.Viewport.NavigationMode = mode;
        SetMouseCaptureEnabled(true);
    }

    void Application::EndEditorViewportNavigationCapture(Editor::EditorState& editorState)
    {
        editorState.Viewport.NavigationCaptureRequested = Editor::ViewportNavigationMode::None;
        editorState.Viewport.NavigationMode = Editor::ViewportNavigationMode::None;
        editorState.Viewport.FlySpeedBoostActive = false;

        if (m_ViewportNavigationMode == Editor::ViewportNavigationMode::None)
        {
            return;
        }
        m_ViewportNavigationMode = Editor::ViewportNavigationMode::None;

        SetMouseCaptureEnabled(m_MouseCaptureBeforeViewportNavigation);
        if (!m_MouseCaptureBeforeViewportNavigation)
        {
            m_Input->SetMousePosition(m_ViewportNavigationCursorX, m_ViewportNavigationCursorY);
        }
    }

    void Application::UpdateEditorViewportNavigationCapture(Scene::Scene& activeScene, Editor::EditorState& editorState)
    {
        const bool navigationAllowed =
            editorState.Scene.Mode == Editor::SceneMode::Edit ||
            editorState.Scene.Mode == Editor::SceneMode::Simulate;

        const bool windowFocused = m_Window->IsFocused();

        const bool navigationActive = m_ViewportNavigationMode != Editor::ViewportNavigationMode::None;
        if (navigationActive)
        {
            if (!navigationAllowed || !windowFocused || !IsViewportNavigationButtonDown(m_ViewportNavigationMode, *m_Input))
            {
                EndEditorViewportNavigationCapture(editorState);
            }
        }
        else
        {
            const Editor::ViewportNavigationMode requestedMode = editorState.Viewport.NavigationCaptureRequested;

            if (navigationAllowed && windowFocused && requestedMode !=
                Editor::ViewportNavigationMode::None &&
                IsViewportNavigationButtonDown(requestedMode, *m_Input))
            {
                BeginEditorViewportNavigationCapture(activeScene, editorState, requestedMode);
            }
        }

        editorState.Viewport.NavigationCaptureRequested = Editor::ViewportNavigationMode::None;
        editorState.Viewport.NavigationMode = m_ViewportNavigationMode;

        const bool shiftDown = m_Input->IsKeyDown(Input::KeyCode::LeftShift) || m_Input->IsKeyDown(Input::KeyCode::RightShift);
        editorState.Viewport.FlySpeedBoostActive = m_ViewportNavigationMode == Editor::ViewportNavigationMode::Fly && shiftDown;
    }

    void Application::InitializeCommonStartup()
    {
        Platform::WindowDesc windowDesc{};
        windowDesc.Width = m_Spec.Width;
        windowDesc.Height = m_Spec.Height;
        windowDesc.Title = m_Spec.Name;
        windowDesc.IconPath = m_Spec.WindowIconPath;
        windowDesc.StartMaximized = m_Spec.StartMaximized;

        m_Window = std::make_unique<Platform::Window>(windowDesc);
        if (!m_Window->IsVulkanSupported())
        {
            QUIET_CORE_ERROR("GLFW reports that Vulkan is not available.");
            throw std::runtime_error("GLFW reports that Vulkan is not available. Check your Vulkan loader, drivers, or SDK.");
        }

        m_Input = std::make_unique<Input::Input>(*m_Window);
        SetMouseCaptureEnabled(m_Spec.IsSandbox());

        m_PhysicsSubsystem = std::make_unique<Physics::PhysicsSubsystem>();
        m_AudioSubsystem = std::make_unique<Audio::AudioSubsystem>();
        m_FreeCamera = std::make_unique<Scene::FreeCamera>();
        m_Scene = std::make_unique<Scene::Scene>();
        m_Renderer = std::make_unique<Renderer::Vulkan::VulkanRenderer>(m_Spec, *m_Window);

        SetRuntimeUIScale(1.25f);
        if (m_Spec.IsSandbox() && m_Spec.RuntimePackagePath.empty())
            InitializeRuntimeUIDemo();

        m_ProjectAssetLoader = std::make_unique<Project::ProjectAssetLoader>(
            m_ProjectContext,
            m_Renderer->GetMeshLibrary(),
            m_Renderer->GetTextureLibrary(),
            m_AudioSubsystem->GetLibrary(),
            m_Renderer->GetPhysicalDevice(),
            m_Renderer->GetLogicalDevice(),
            m_Renderer->GetGraphicsCommands()
        );

        m_ProjectWorkflow = std::make_unique<Project::ProjectWorkflow>(
            m_ProjectContext,
            m_ProjectRegistry,
            *m_ProjectAssetLoader,
            *m_Scene,
            m_Renderer->GetMeshLibrary()
        );

        if (m_Spec.IsEditor())
        {
            if (!m_ProjectWorkflow->InitializeProjectRegistry())
            {
                throw std::runtime_error("Failed to initialize the Quiet project registry.");
            }
        }
        else if (m_Spec.RuntimePackagePath.empty())
        {
            if (!m_ProjectWorkflow->InitializeLastOpenedOrDefaultProject())
            {
                throw std::runtime_error("Failed to initialize project workflow.");
            }
        }
    }

    void Application::InitializeEditorStartup()
    {
        m_EditorController = std::make_unique<Editor::EditorController>();
        m_EditorSceneWorkflow = std::make_unique<Editor::EditorSceneWorkflow>(
            *m_Scene,
            m_ProjectContext,
            m_Renderer->GetMeshLibrary(),
            *m_EditorController
        );
        m_EditorRuntimeController = std::make_unique<Editor::EditorRuntimeController>(
            *m_EditorController,
            *m_Scene,
            m_RuntimeScene,
            *m_PhysicsSubsystem,
            *m_AudioSubsystem,
            m_ProjectContext,
            *m_Input,
            [this](const bool enabled) { SetMouseCaptureEnabled(enabled); },
            [this]() { return m_MouseCaptureEnabled; }
        );

        auto& editorState = m_EditorController->GetState();
        editorState.Scene.Mode = Editor::SceneMode::Edit;

        if (!m_Spec.ProjectFilePath.empty())
        {
            m_EditorProjectFilePath = std::filesystem::absolute(m_Spec.ProjectFilePath).lexically_normal();
            std::error_code ec;

            if (!std::filesystem::exists(m_EditorProjectFilePath, ec) || ec)
            {
                m_EditorBootstrapStage = EditorBootstrapStage::Failed;
                m_EditorBootstrapError = "The selected Quiet project no longer exists.";
                return;
            }
        }
        else
        {
            m_EditorProjectFilePath = m_ProjectWorkflow->GetInitialProjectFilePath().lexically_normal();
        }

        if (m_EditorProjectFilePath.empty())
        {
            m_EditorBootstrapStage = EditorBootstrapStage::Failed;
            m_EditorBootstrapError = "No Quiet project was selected.";
            return;
        }

        m_EditorBootstrapStage = EditorBootstrapStage::WaitingForFirstFrame;
    }

    void Application::InitializeSandboxStartup()
    {
        Project::RuntimeManifest runtimeManifest{};
        Navigation::BakedNavigationTile navigationTile;
        const Navigation::BakedNavigationTile* startupNavigation = nullptr;

        if (!m_Spec.RuntimePackagePath.empty())
        {
            const std::filesystem::path packageRoot = std::filesystem::absolute(m_Spec.RuntimePackagePath).lexically_normal();

            std::error_code ec;
            if (!std::filesystem::is_directory(packageRoot, ec) || ec)
            {
                throw std::runtime_error("Runtime package directory does not exist: " + packageRoot.string());
            }

            const std::filesystem::path manifestPath = packageRoot / "RuntimeManifest.json";
            if (!Project::RuntimeManifestIO::LoadFromFile(manifestPath, runtimeManifest))
            {
                throw std::runtime_error("Failed to load runtime manifest: " + manifestPath.string());
            }

            if (!runtimeManifest.StartupNavigation.empty())
            {
                const auto navigationPath = (packageRoot / std::filesystem::path(runtimeManifest.StartupNavigation)).lexically_normal();
                std::string error;
                if (!Navigation::LoadCookedNavigationTile(navigationPath, navigationTile, error))
                {
                    throw std::runtime_error("Failed to load startup navigation '" + navigationPath.string() + "': " + error);
                }

                startupNavigation = &navigationTile;
                QUIET_CORE_INFO("Loaded cooked navigation tile '{}'.", navigationPath.string());
            }

            if (!m_ProjectContext.InitializeRuntimePackage(packageRoot, runtimeManifest))
            {
                throw std::runtime_error("Failed to initialize runtime project context from package.");
            }

            if (!m_ProjectAssetLoader->ReloadRuntimeSupportAssets())
            {
                throw std::runtime_error("Failed to initialize built-in runtime assets.");
            }

            Project::RuntimeAssetLoader runtimeAssetLoader(
                m_Renderer->GetMeshLibrary(),
                m_Renderer->GetTextureLibrary(),
                m_AudioSubsystem->GetLibrary(),
                m_Renderer->GetPhysicalDevice(),
                m_Renderer->GetLogicalDevice(),
                m_Renderer->GetGraphicsCommands());

            if (!runtimeAssetLoader.LoadMeshAssets(packageRoot, runtimeManifest))
            {
                throw std::runtime_error("Failed to load one or more cooked runtime meshes.");
            }

            if (!runtimeAssetLoader.LoadTextureAssets(packageRoot, runtimeManifest))
            {
                throw std::runtime_error("Failed to load one or more cooked runtime textures.");
            }

            if (!runtimeAssetLoader.LoadAudioAssets(packageRoot, runtimeManifest))
            {
                throw std::runtime_error("Failed to load one or more cooked runtime audio assets.");
            }

            const std::filesystem::path runtimeScenePath = (packageRoot / std::filesystem::path(runtimeManifest.StartupScene)).lexically_normal();
            if (!std::filesystem::is_regular_file(runtimeScenePath, ec) || ec)
            {
                throw std::runtime_error("Runtime startup scene does not exist: " + runtimeScenePath.string());
            }

            if (!Scene::SceneDocument::Load(*m_Scene, m_Renderer->GetMeshLibrary(), runtimeScenePath))
            {
                throw std::runtime_error("Failed to load runtime startup scene: " + runtimeScenePath.string());
            }

            QUIET_CORE_INFO("Loaded cooked assets from runtime package '{}'.", packageRoot.string());
            QUIET_CORE_INFO("Loaded runtime startup scene '{}'.", runtimeScenePath.string());
        }

        const VkExtent2D initialRuntimeExtent = m_Renderer->GetSwapchainExtent();

        if (initialRuntimeExtent.width > 0 && initialRuntimeExtent.height > 0)
        {
            m_Renderer->RequestViewportResize(initialRuntimeExtent.width, initialRuntimeExtent.height);
        }

        m_Scene->BeginRuntime(
            Scene::RuntimeMode::Play,
            *m_PhysicsSubsystem,
            *m_AudioSubsystem,
            m_ProjectContext,
            *m_Input,
            startupNavigation);

        if (!m_Spec.RuntimePackagePath.empty())
            MountRuntimeHUD(*m_Scene);

        QUIET_CORE_INFO("Sandbox bootstrap entered play runtime.");
    }

    void Application::InitializeRuntimeUIDemo()
    {
        auto panel = std::make_unique<UI::Panel>();
        panel->SetBounds({{24.0f, 24.0f}, {320.0f, 120.0f}});

        auto label = std::make_unique<UI::Label>();
        label->SetBounds({{16.0f, 24.0f}, {288.0f, 72.0f}});
        label->SetContent("Retained UI label");

        panel->AddChild(std::move(label));
        m_RuntimeUIRoot.AddChild(std::move(panel));

        auto actions = std::make_unique<UI::VerticalBox>();
        actions->SetBounds({{-24.0f, -24.0f}, {320.0f, 0.0f}});
        actions->SetAnchorAndPivot({1.0f, 1.0f}, {1.0f, 1.0f});
        actions->SetPadding({12.0f, 12.0f, 12.0f, 12.0f});
        actions->SetSpacing(12.0f);

        auto actionRow = std::make_unique<UI::HorizontalBox>();
        actionRow->SetSpacing(12.0f);
        UI::ButtonStyle actionStyle{};
        actionStyle.NormalColor = {0.12f, 0.06f, 0.24f, 0.9f};
        actionStyle.HoveredColor = {0.24f, 0.12f, 0.42f, 1.0f};
        actionStyle.PressedColor = {0.07f, 0.03f, 0.14f, 1.0f};
        actionStyle.FocusedColor = {0.32f, 0.18f, 0.5f, 1.0f};
        actionStyle.Padding = {24.0f, 16.0f, 24.0f, 16.0f};

        UI::TextStyle actionTextStyle{};
        actionTextStyle.PixelHeight = 28.0f;
        actionTextStyle.Color = {1.0f, 0.85f, 0.45f, 1.0f};

        UI::TextStyle headingTextStyle = actionTextStyle;
        headingTextStyle.PixelHeight = 24.0f;
        headingTextStyle.Color = {0.85f, 0.9f, 1.0f, 1.0f};

        auto firstButton = std::make_unique<UI::Button>();
        firstButton->SetStyle(actionStyle);
        firstButton->SetAlignment(UI::Alignment::Stretch, UI::Alignment::Center);
        firstButton->SetBounds({{0.0f, 0.0f}, {0.0f, 0.0f}});
        firstButton->SetOnClick([]()
        {
            QUIET_CORE_INFO("First retained action activated.");
        });

        auto firstLabel = std::make_unique<UI::Label>();
        firstLabel->SetContent("First action");
        firstLabel->SetStyle(actionTextStyle);
        firstLabel->SetAlignment(UI::Alignment::Center, UI::Alignment::Center);
        firstButton->AddChild(std::move(firstLabel));

        auto secondButton = std::make_unique<UI::Button>();
        secondButton->SetStyle(actionStyle);
        secondButton->SetEnabled(false);
        secondButton->SetBounds({{0.0f, 0.0f}, {0.0f, 0.0f}});
        secondButton->SetOnClick([]()
        {
            QUIET_CORE_INFO("Second retained action activated.");
        });

        auto secondLabel = std::make_unique<UI::Label>();
        secondLabel->SetContent("Second action\nMeasured text");
        secondLabel->SetStyle(actionTextStyle);
        secondLabel->SetAlignment(UI::Alignment::Center, UI::Alignment::Center);
        secondButton->AddChild(std::move(secondLabel));

        actionRow->AddChild(std::move(firstButton));
        actionRow->AddChild(std::move(secondButton));

        auto heading = std::make_unique<UI::Label>();
        heading->SetContent("Retained actions");
        heading->SetStyle(headingTextStyle);
        heading->SetAlignment(UI::Alignment::Center, UI::Alignment::Stretch);

        actions->AddChild(std::move(heading));
        actions->AddChild(std::move(actionRow));
        m_RuntimeUIRoot.AddChild(std::move(actions));

        auto clippingPanel = std::make_unique<UI::Panel>();
        clippingPanel->SetBounds(
        {
            {24.0f, 180.0f},
            {180.0f, 80.0f}
        });
        clippingPanel->SetClipToBounds(true);

        auto clippedButton = std::make_unique<UI::Button>();
        clippedButton->SetBounds(
        {
            {120.0f, 20.0f},
            {160.0f, 64.0f}
        });
        clippedButton->SetOnClick([]()
        {
            QUIET_CORE_INFO("Clipped retained action activated.");
        });

        auto clippedLabel = std::make_unique<UI::Label>();
        clippedLabel->SetContent("Clipped action");

        clippedButton->AddChild(std::move(clippedLabel));
        clippingPanel->AddChild(std::move(clippedButton));
        m_RuntimeUIRoot.AddChild(std::move(clippingPanel));
    }

    void Application::MountRuntimeHUD(const Scene::Scene& scene)
    {
        const auto& hud = scene.GetHUDSelection();
        if (!hud) return;

        const auto warn = [&](const std::string& reason)
        {
            QUIET_CORE_WARN(
                "{} HUD skipped for scene '{}' (document {}, stylesheet {}): {}",
                m_Spec.IsEditor() ? "Editor Play" : "Sandbox",
                m_ProjectContext.GetActiveScenePath().string(),
                UUIDToString(hud->DocumentAssetID),
                UUIDToString(hud->StyleSheetAssetID),
                reason);
        };

        if (!hud->DocumentAssetID.IsValid() || !hud->StyleSheetAssetID.IsValid())
        {
            warn("Set both document_asset_id and stylesheet_asset_id in the Scene's hud selection.");
            return;
        }

        const auto& registry = m_ProjectContext.GetAssetRegistry();
        const auto resolve = [&](UUID id, Project::AssetType expectedType) -> std::filesystem::path
        {
            const auto* record = Project::AssetRegistryIO::FindByID(registry, id);
            if (!record || record->Type != expectedType || record->BuiltIn || record->Path.empty())
            {
                const char* remedy = m_Spec.IsEditor()
                    ? "Check the project registry and source path."
                    : "Check RuntimeManifest.json and recook the package.";
                warn("Expected " + std::string(Project::ToString(expectedType)) +
                     " asset " + UUIDToString(id) + " with a file path. " + remedy);
                return {};
            }

            const std::filesystem::path path = record->Path;
            return (path.is_absolute() ? path : m_ProjectContext.GetRootPath() / path).lexically_normal();
        };

        const auto documentPath = resolve(hud->DocumentAssetID, Project::AssetType::UIDocument);
        if (documentPath.empty()) return;

        const auto sheetPath = resolve(hud->StyleSheetAssetID, Project::AssetType::UIStyleSheet);
        if (sheetPath.empty()) return;

        UI::UIDocument document;
        UI::UIStyleSheet sheet;
        std::string error;
        if (!UI::LoadUIDocumentFromFile(documentPath, document, error))
        {
            warn(documentPath.string() + ": " + error);
            return;
        }
        if (!UI::LoadUIStyleSheetFromFile(sheetPath, sheet, error))
        {
            warn(sheetPath.string() + ": " + error);
            return;
        }

        const auto& textures = m_Renderer->GetTextureLibrary();
        const auto validateImages = [&](const auto& visit, const UI::UIDocumentNode& node) -> bool
        {
            if (const auto* image = std::get_if<UI::UIDocumentImage>(&node.Properties);
                image && image->TextureID.IsValid())
            {
                const auto* record = Project::AssetRegistryIO::FindByID(registry, image->TextureID);
                if (!record || record->Type != Project::AssetType::Texture ||
                    !textures.TryGet(image->TextureID))
                {
                    warn(documentPath.string() + ": image node " + UUIDToString(node.ID) +
                         " requires registered, GPU-loaded texture " + UUIDToString(image->TextureID) +
                         ". Check its Texture record and project asset load diagnostics.");
                    return false;
                }
            }

            for (const auto& child : node.Children)
            {
                if (!visit(visit, child)) return false;
            }
            return true;
        };

        for (const auto& node : document.Roots)
        {
            if (!validateImages(validateImages, node)) return;
        }

        auto tree = UI::BuildUIDocument(document, sheet, error);
        if (!tree)
        {
            warn(documentPath.string() + " with " + sheetPath.string() + ": " + error);
            return;
        }

        if (m_Spec.BindRuntimeHUD && !m_Spec.BindRuntimeHUD(hud->DocumentAssetID, *tree, error))
        {
            warn("C++ binding failed for " + documentPath.string() + ": " + error);
            return;
        }

        m_RuntimeHUDRoot = &m_RuntimeUIRoot.AddChild(std::move(tree));
    }

    void Application::ClearRuntimeHUD()
    {
        if (!m_RuntimeHUDRoot) return;

        m_RuntimeUIRoot.ClearFocus();
        m_RuntimeUIRoot.UpdatePointerHover(nullptr);
        m_RuntimeUIRoot.UpdatePointerPress(nullptr, false, false);
        auto hud = m_RuntimeUIRoot.DetachChild(*m_RuntimeHUDRoot);
        m_RuntimeHUDRoot = nullptr;

        m_RuntimeUIPaintList.clear();
        m_RuntimeUIOwnsPrimaryPress = false;
        m_RuntimeUIOwnsTab = false;
        m_RuntimeUIOwnsActivationKeys.fill(false);
        m_RuntimeUIActivationKey.reset();
        m_RuntimeUIOwnsGamepadNavigation.fill(false);
        m_RuntimeUIOwnsGamepadConfirm = false;
        m_RuntimeUIOwnsGamepadCancel = false;
        m_RuntimeUIGamepadConfirmActive = false;
    }

    void Application::ShutdownCommon()
    {
        ClearRuntimeHUD();
        if (m_EditorRuntimeController) m_EditorRuntimeController->Shutdown();
        if (m_Scene && m_Scene->IsRuntimeActive()) m_Scene->EndRuntime();

        m_EditorRuntimeController.reset();
        m_EditorSceneWorkflow.reset();
        m_ProjectWorkflow.reset();
        m_ProjectAssetLoader.reset();

        m_EditorController.reset();
        m_RuntimeScene.reset();
        m_Scene.reset();
        m_AudioSubsystem.reset();
        m_PhysicsSubsystem.reset();
        m_FreeCamera.reset();
        m_Renderer.reset();
        m_Input.reset();
        m_Window.reset();
    }

    void Application::ProcessGlobalShortcuts()
    {
        const bool shiftDown = m_Input->IsKeyDown(Input::KeyCode::LeftShift) || m_Input->IsKeyDown(Input::KeyCode::RightShift);
        if (shiftDown && m_Input->IsKeyPressed(Input::KeyCode::F1) && m_ViewportNavigationMode == Editor::ViewportNavigationMode::None)
        {
            ToggleMouseCapture();
        }
    }

    void Application::ProcessSandboxViewportResize()
    {
        const VkExtent2D swapchainExtent = m_Renderer->GetSwapchainExtent();
        const VkExtent2D currentViewportExtent = m_Renderer->GetSceneViewportExtent();

        if (swapchainExtent.width == 0 || swapchainExtent.height == 0) return;
        if (currentViewportExtent.width == swapchainExtent.width && currentViewportExtent.height == swapchainExtent.height) return;

        m_Renderer->RequestViewportResize(swapchainExtent.width, swapchainExtent.height);
        m_Renderer->ApplyPendingViewportResize();
    }

    void Application::ProcessEditorViewportResize(const Editor::EditorState &editorState)
    {
        if (editorState.Viewport.Width == 0 || editorState.Viewport.Height == 0) return;

        const VkExtent2D currentViewportExtent = m_Renderer->GetSceneViewportExtent();
        if (currentViewportExtent.width == editorState.Viewport.Width && currentViewportExtent.height == editorState.Viewport.Height) return;

        m_Renderer->RequestViewportResize(editorState.Viewport.Width, editorState.Viewport.Height);
    }

    void Application::ProcessEditorViewportAssetDrop(Scene::Scene& activeScene, Editor::EditorState& editorState)
    {
        std::optional<Editor::EditorViewportAssetDropRequest> request = std::move(editorState.Viewport.PendingMeshAssetDrop);
        editorState.Viewport.PendingMeshAssetDrop.reset();

        if (!request.has_value() || !request->IsValid()) return;
        if (editorState.Scene.Mode != Editor::SceneMode::Edit)
        {
            editorState.AssetOperationFeedback.Set(Editor::EditorFeedbackSeverity::Warning,
                "Viewport drop rejected",
                "Mesh actors can only be created while the editor is in Edit mode.");
            return;
        }

        if (!m_EditorController || !m_FreeCamera || !m_Renderer)
        {
            editorState.AssetOperationFeedback.Set(Editor::EditorFeedbackSeverity::Error,
                "Viewport drop failed",
                "The editor viewport dependencies are not available.");
            return;
        }

        const std::string assetIDText = UUIDToString(request->AssetID);

        const Project::AssetRecord* record = Project::AssetRegistryIO::FindByID(m_ProjectContext.GetAssetRegistry(), request->AssetID);
        if (!record)
        {
            QUIET_CORE_WARN("Viewport asset drop rejected because '{}' is not registered.", assetIDText);
            editorState.AssetOperationFeedback.Set(Editor::EditorFeedbackSeverity::Error,
                "Viewport drop failed",
                "Asset '" + assetIDText + "' is no longer registered.");
            return;
        }

        if (record->Type != Project::AssetType::Mesh)
        {
            QUIET_CORE_WARN("Viewport asset drop rejected because '{}' is not a mesh.", assetIDText);
            editorState.AssetOperationFeedback.Set(Editor::EditorFeedbackSeverity::Error,
                "Viewport drop failed",
                "Asset '" + assetIDText + "' is not a Mesh asset.");
            return;
        }

        const auto mesh = m_Renderer->GetMeshLibrary().TryGet(record->ID);
        if (!mesh)
        {
            QUIET_CORE_WARN("Viewport asset drop rejected because mesh '{}' is not loaded.", assetIDText);
            editorState.AssetOperationFeedback.Set(Editor::EditorFeedbackSeverity::Error,
                "Viewport drop failed",
                "Mesh asset '" + assetIDText + "' is registered but not loaded.");
            return;
        }

        Math::Ray dropRay{};
        glm::vec3 actorPosition = m_FreeCamera->GetPosition() + m_FreeCamera->GetForwardVector() * 5.0f;
        if (Editor::BuildViewportPickRay(request->ScreenX, request->ScreenY, editorState.Viewport, *m_FreeCamera, *m_Renderer, dropRay))
        {
            actorPosition = Editor::CalculateViewportMeshPlacementPosition(dropRay, *mesh);
        }

        Editor::EditorCommands commands(*m_EditorController);
        if (!commands.CreateStaticMeshActor(activeScene, record->Name, record->ID, m_ProjectContext, m_Renderer->GetMeshLibrary(), actorPosition))
        {
            QUIET_CORE_WARN("Failed to create Static Mesh actor from dropped asset '{}'.", assetIDText);
            editorState.AssetOperationFeedback.Set(Editor::EditorFeedbackSeverity::Error,
                "Actor creation failed",
                "Quiet could not create a Static Mesh actor from asset '" + assetIDText + "'.");
            return;
        }

        editorState.AssetOperationFeedback.Set(Editor::EditorFeedbackSeverity::Success,
            "Mesh actor created",
            "Created and selected a Static Mesh actor using asset '" + assetIDText + "'.");
    }

    void Application::ProcessEditorRequests(Editor::EditorState &editorState)
    {
        RefreshProjectAssetLoaderRendererBindings();
        while (const std::optional<Editor::EditorRequest> request = editorState.PopNextRequest())
        {
            switch (request->Type)
            {
                case Editor::EditorRequestType::FocusSelected:
                    m_EditorController->FocusSelectedActor(GetActiveScene(), *m_FreeCamera);
                    break;

                case Editor::EditorRequestType::NewScene:
                    m_EditorSceneWorkflow->NewScene();
                    break;

                case Editor::EditorRequestType::SaveScene:
                    m_EditorSceneWorkflow->SaveScene();
                    break;

                case Editor::EditorRequestType::LoadScene:
                    m_EditorSceneWorkflow->LoadScene();
                    break;

                case Editor::EditorRequestType::BuildNavigation:
                    m_EditorController->BuildNavigation(*m_Scene, m_ProjectContext);
                    break;

                case Editor::EditorRequestType::EnterSimulate:
                    m_EditorRuntimeController->EnterSimulateMode();
                    break;

                case Editor::EditorRequestType::StopSimulate:
                    m_EditorRuntimeController->StopSimulateMode();
                    break;

                case Editor::EditorRequestType::EnterPlay:
                    if (editorState.Scene.Mode != Editor::SceneMode::Edit) break;
                    EndEditorViewportNavigationCapture(editorState);
                    m_EditorRuntimeController->EnterPlayMode();
                    MountRuntimeHUD(*m_RuntimeScene);
                    break;

                case Editor::EditorRequestType::StopPlay:
                    if (editorState.Scene.Mode != Editor::SceneMode::Play) break;
                    ClearRuntimeHUD();
                    m_EditorRuntimeController->StopPlayMode();
                    break;

                case Editor::EditorRequestType::Undo:
                    m_EditorController->Undo(*m_Scene);
                    break;

                case Editor::EditorRequestType::Redo:
                    m_EditorController->Redo(*m_Scene);
                    break;

                case Editor::EditorRequestType::OpenProject:
                    if (!request->Argument.empty() &&
                        m_EditorSceneWorkflow->EnsureEditMode("open project") &&
                        m_ProjectWorkflow->OpenOrCreateProject(request->Argument))
                        m_EditorSceneWorkflow->ResetSceneSession();
                    break;

                case Editor::EditorRequestType::CreateProject:
                    if (!request->Argument.empty() &&
                        m_EditorSceneWorkflow->EnsureEditMode("create project") &&
                        m_ProjectWorkflow->CreateProject(request->Argument))
                        m_EditorSceneWorkflow->ResetSceneSession();
                    break;

                case Editor::EditorRequestType::OpenProjectScene:
                    if (!request->Argument.empty())
                        m_EditorSceneWorkflow->OpenSceneInProject(request->Argument);
                    break;

                case Editor::EditorRequestType::SetStartupScene:
                    if (!request->Argument.empty())
                        m_ProjectWorkflow->SetStartupScene(request->Argument);
                    break;

                case Editor::EditorRequestType::CreatePrimitiveActor:
                {
                    const UUID primitiveID = request->AssetID;
                    if (editorState.Scene.Mode != Editor::SceneMode::Edit)
                    {
                        editorState.AssetOperationFeedback.Set(Editor::EditorFeedbackSeverity::Warning,
                            "Primitive creation rejected",
                            "Primitive actors can only be created in Edit mode.");
                        break;
                    }

                    auto primitiveIDText = Core::UUIDToString(primitiveID);

                    if (!primitiveID.IsValid() || !Renderer::Vulkan::MeshPrimitives::IsBuiltInAssetID(primitiveID))
                    {
                        QUIET_CORE_WARN("Cannot create primitive actor because '{}' is not a valid built-in primitive.", primitiveIDText);
                        editorState.AssetOperationFeedback.Set(Editor::EditorFeedbackSeverity::Error,
                            "Primitive creation failed",
                            "The requested built-in primitive is invalid.");
                        break;
                    }

                    if (!m_EditorController || !m_Renderer || !m_Scene)
                    {
                        QUIET_CORE_WARN("Cannot create primitive actor because the editor dependencies are unavailable.");
                        editorState.AssetOperationFeedback.Set(Editor::EditorFeedbackSeverity::Error,
                            "Primitive creation failed",
                            "The editor scene dependencies are not available.");
                        break;
                    }

                    const Project::AssetRecord* record = Project::AssetRegistryIO::FindByID(m_ProjectContext.GetAssetRegistry(), primitiveID);
                    if (!record || !record->BuiltIn || record->Type != Project::AssetType::Mesh)
                    {
                        QUIET_CORE_WARN("Cannot create primitive actor because '{}' is not registered as a built-in Mesh asset.", primitiveIDText);
                        editorState.AssetOperationFeedback.Set(Editor::EditorFeedbackSeverity::Error,
                            "Primitive creation failed",
                            "Primitive '" + primitiveIDText + "' is not registered as a built-in Mesh asset.");
                        break;
                    }

                    if (!m_Renderer->GetMeshLibrary().Has(primitiveID))
                    {
                        QUIET_CORE_WARN("Cannot create primitive actor because mesh '{}' is not loaded.", primitiveIDText);
                        editorState.AssetOperationFeedback.Set(Editor::EditorFeedbackSeverity::Error,
                            "Primitive creation failed",
                            "Primitive mesh '" + primitiveIDText + "' is registered but not loaded.");
                        break;
                    }

                    Editor::EditorCommands commands(*m_EditorController);

                    if (!commands.CreateStaticMeshActor(*m_Scene, record->Name, primitiveID, m_ProjectContext, m_Renderer->GetMeshLibrary()))
                    {
                        QUIET_CORE_WARN("Failed to create primitive actor '{}'.", primitiveIDText);
                        editorState.AssetOperationFeedback.Set(Editor::EditorFeedbackSeverity::Error,
                            "Primitive creation failed",
                            "Quiet could not create the '" + primitiveIDText + "' actor.");
                        break;
                    }

                    editorState.AssetOperationFeedback.Set(Editor::EditorFeedbackSeverity::Success,
                        "Primitive created",
                        "Created and selected a '" + primitiveIDText + "' actor at the world origin.");
                    break;
                }

                case Editor::EditorRequestType::ReloadAssets:
                {
                    if (!m_ProjectAssetLoader)
                    {
                        QUIET_CORE_WARN("Cannot reload assets because the project asset loader is not available.");
                        editorState.AssetOperationFeedback.Set(Editor::EditorFeedbackSeverity::Error,
                            "Reload failed",
                            "The project asset loader is not available.");
                        break;
                    }

                    m_EditorController->InvalidateNavigationBuild();
                    m_Renderer->WaitIdle();
                    Renderer::UI::ClearTexturePreviewCache(true);
                    m_Renderer->GetStaticMeshMaterialResources().ClearTextureDescriptorCache();

                    const bool allAssetsLoaded = m_ProjectAssetLoader->ReloadAssets(true);

                    if (!allAssetsLoaded)
                    {
                        QUIET_CORE_WARN("Some registered assets could not be loaded.");
                        editorState.AssetOperationFeedback.Set(Editor::EditorFeedbackSeverity::Warning,
                            "Assets reloaded with warnings",
                            "Some registered assets could not be loaded. Check the console for details.");
                    }
                    else
                    {
                        editorState.AssetOperationFeedback.Set(Editor::EditorFeedbackSeverity::Success,
                            "Assets reloaded",
                            "Project assets were reloaded successfully.");
                    }

                    RelinkSceneStaticMeshes(*m_Scene);
                    if (m_RuntimeScene)
                    {
                        RelinkSceneStaticMeshes(*m_RuntimeScene);
                    }
                    break;
                }

                case Editor::EditorRequestType::ReimportAsset:
                {
                    if (!m_ProjectAssetLoader)
                    {
                        QUIET_CORE_WARN("Cannot reimport asset because the project asset loader is not available.");
                        editorState.AssetOperationFeedback.Set(Editor::EditorFeedbackSeverity::Error,
                            "Reimport failed",
                            "The project asset loader is not available.");
                        break;
                    }

                    if (!request->AssetID.IsValid())
                    {
                        QUIET_CORE_WARN("Cannot reimport asset because no asset ID was provided.");
                        editorState.AssetOperationFeedback.Set(Editor::EditorFeedbackSeverity::Error,
                            "Reimport failed",
                            "No asset ID was provided.");
                        break;
                    }

                    m_EditorController->InvalidateNavigationBuild();
                    m_Renderer->WaitIdle();
                    Renderer::UI::ClearTexturePreviewCache(true);
                    m_Renderer->GetStaticMeshMaterialResources().ClearTextureDescriptorCache();
                    const std::string assetIDText = UUIDToString(request->AssetID);
                    const bool assetLoaded = m_ProjectAssetLoader->ReloadAssetByID(request->AssetID, true);

                    if (!assetLoaded)
                    {
                        QUIET_CORE_WARN("Asset '{}' could not be reimported.", assetIDText);
                        editorState.AssetOperationFeedback.Set(Editor::EditorFeedbackSeverity::Error,
                            "Reimport failed",
                            "Asset '" + assetIDText + "' could not be reimported. Check the console for details.");
                    }
                    else
                    {
                        editorState.AssetOperationFeedback.Set(Editor::EditorFeedbackSeverity::Success,
                            "Asset reimported",
                            "Asset '" + assetIDText + "' was reimported successfully.");
                    }

                    RelinkSceneStaticMeshes(*m_Scene);
                    if (m_RuntimeScene)
                    {
                        RelinkSceneStaticMeshes(*m_RuntimeScene);
                    }
                    break;
                }
            }
        }
    }

    void Application::RefreshProjectAssetLoaderRendererBindings()
    {
        if (!m_ProjectAssetLoader || !m_Renderer) return;
        m_ProjectAssetLoader->BindRendererResources(
            m_Renderer->GetPhysicalDevice(),
            m_Renderer->GetLogicalDevice(),
            m_Renderer->GetGraphicsCommands()
        );
    }

    Scene::Scene& Application::GetActiveScene()
    {
        if (!m_Spec.IsEditor() || !m_EditorRuntimeController) return *m_Scene;
        return m_EditorRuntimeController->GetActiveScene();
    }

    const Scene::Scene& Application::GetActiveScene() const
    {
        if (!m_Spec.IsEditor() || !m_EditorRuntimeController) return *m_Scene;
        return m_EditorRuntimeController->GetActiveScene();
    }

    const Scene::Actor * Application::GetPreferredRenderCameraActor(const Scene::Scene &scene) const
    {
        const Scene::Actor* cameraActor = scene.FindPrimaryCameraActor();
        if (!cameraActor || !cameraActor->HasComponent<Scene::CameraComponent>()) return nullptr;

        if (!m_Spec.IsEditor()) return cameraActor;
        if (!m_EditorController) return nullptr;

        const auto& editorState = m_EditorController->GetState();
        return (editorState.Scene.Mode == Editor::SceneMode::Play) ? cameraActor : nullptr;
    }

    float Application::CalculateDeltaTime(double &previousTime) const
    {
        const double currentTime = glfwGetTime();
        const float deltaTime = static_cast<float>(currentTime - previousTime);
        previousTime = currentTime;
        return deltaTime;
    }

    Application::FrameContext Application::BeginFrame(double &previousTime)
    {
        m_Window->PollEvents();
        m_Input->Update();

        ProcessGlobalShortcuts();

        const float deltaTime = CalculateDeltaTime(previousTime);
        const bool deferViewportResize = m_Spec.IsEditor() && m_Input->IsMouseButtonDown(Input::MouseCode::ButtonLeft);

        if (!deferViewportResize) m_Renderer->ApplyPendingViewportResize();
        auto& uiLayer = m_Renderer->GetImGuiLayer();

        FrameContext frame{};
        frame.DeltaTime = deltaTime;
        frame.UILayer = &uiLayer;
        return frame;
    }

    bool Application::RunEditorFrame(const FrameContext& frame)
    {
        if (!m_EditorController)
        {
            QUIET_CORE_ERROR("Editor frame requested without an editor controller.");
            return false;
        }

        if (!frame.UILayer)
        {
            QUIET_CORE_ERROR("Editor frame requested without a valid UI layer.");
            return false;
        }

        if (m_EditorBootstrapStage != EditorBootstrapStage::Ready)
        {
            return RunEditorBootstrapFrame(frame);
        }

        auto& uiLayer = *frame.UILayer;
        const float deltaTime = frame.DeltaTime;
        auto& editorState = m_EditorController->GetState();

        ProcessEditorRequests(editorState);

        Scene::Scene& activeScene = GetActiveScene();
        UpdateEditorCameraForFrame(activeScene, editorState, deltaTime);

        uiLayer.BeginFrame();
        {
            BuildAndProcessEditorUI(uiLayer, activeScene, editorState, deltaTime);
        }
        uiLayer.EndFrame();

        UpdateRuntimeUIPointer(uiLayer);
        const bool gamepadFocusHandled = UpdateRuntimeUIGamepadNavigation(uiLayer);
        UpdateRuntimeUIFocusInput(uiLayer, gamepadFocusHandled);

        Scene::Scene& renderScene = GetActiveScene();
        UpdateRuntimeSceneForFrame(renderScene, deltaTime);

        const auto activeCameraData = BuildActiveRenderCameraData(renderScene);
        const bool drawEditorGrid = editorState.Viewport.ShowGrid && editorState.Scene.Mode != Editor::SceneMode::Play;

        std::optional<UUID> selectedActorID;
        if (editorState.Viewport.ShowSelectionFeedback &&
            editorState.Scene.Mode != Editor::SceneMode::Play)
        {
            selectedActorID = editorState.Selection.GetPrimaryActorID();
        }

        BuildRuntimeUIPaintList();

        return m_Renderer->DrawFrame(
            renderScene,
            activeCameraData,
            uiLayer,
            drawEditorGrid,
            selectedActorID,
            std::span<const UI::PaintCommand>(m_RuntimeUIPaintList));
    }

    void Application::UpdateRuntimeUILayout()
    {
        const VkExtent2D extent = m_Renderer->GetSceneViewportExtent();

        const glm::vec2 logicalSize(
            static_cast<float>(extent.width) / m_RuntimeUIScale,
            static_cast<float>(extent.height) / m_RuntimeUIScale);

        m_RuntimeUIRoot.SetBounds({ {0.0f, 0.0f}, logicalSize });
        if (m_RuntimeHUDRoot)
            m_RuntimeHUDRoot->SetBounds({ {0.0f, 0.0f}, logicalSize });
        if (!m_RuntimeUIRoot.GetInvalidationState().Layout) return;

        const UI::LayoutContext context
        {
            &m_Renderer->GetDefaultFontAtlas()
        };

        m_RuntimeUIRoot.Measure(context);
        m_RuntimeUIRoot.ArrangeChildren();
        m_RuntimeUIRoot.ClearInvalidation(UI::InvalidationReason::Layout);
    }

    void Application::BuildRuntimeUIPaintList()
    {
        UpdateRuntimeUILayout();

        // Prune focus invalidated by layout or clipping changes.
        (void)m_RuntimeUIRoot.GetFocusedWidget();

        const VkExtent2D extent = m_Renderer->GetSceneViewportExtent();
        if (extent.width == 0 || extent.height == 0)
        {
            m_RuntimeUIPaintList.clear();
            return;
        }

        if (!m_RuntimeUIRoot.GetInvalidationState().Paint)
        {
            return;
        }

        m_RuntimeUIPaintList.clear();
        m_RuntimeUIRoot.Paint(m_RuntimeUIPaintList);
        UI::ScalePaintList(m_RuntimeUIPaintList, m_RuntimeUIScale);
        m_RuntimeUIRoot.ClearInvalidation(UI::InvalidationReason::Paint);
    }

    UI::Widget* Application::HitTestRuntimeUI(const Renderer::UI::ImGuiLayer& uiLayer)
    {
        if (m_MouseCaptureEnabled) return nullptr;

        const auto inputState = uiLayer.GetSceneViewportInputState();
        if (!inputState || !inputState->PositionValid || !inputState->ImageHovered) return nullptr;

        const VkExtent2D extent = m_Renderer->GetSceneViewportExtent();
        const glm::vec2 surfaceSize(static_cast<float>(extent.width), static_cast<float>(extent.height));

        UpdateRuntimeUILayout();

        const auto surfacePosition = UI::MapPointToSurface(inputState->DisplayPosition, inputState->DisplayBounds, surfaceSize);
        if (!surfacePosition) return nullptr;

        if (surfacePosition->x < 0.0f ||
            surfacePosition->y < 0.0f ||
            surfacePosition->x >= surfaceSize.x ||
            surfacePosition->y >= surfaceSize.y)
            return nullptr;

        const glm::vec2 logicalPosition = *surfacePosition / m_RuntimeUIScale;
        return m_RuntimeUIRoot.HitTest(logicalPosition);
    }

    void Application::UpdateRuntimeUIPointer(const Renderer::UI::ImGuiLayer& uiLayer)
    {
        constexpr Input::MouseCode primaryButton = Input::MouseCode::ButtonLeft;

        // Read before applying this frame's consumption mask.
        const bool physicalPrimaryDown = m_Input->IsMouseButtonDown(primaryButton);
        UI::Widget* hoveredWidget = HitTestRuntimeUI(uiLayer);
        m_RuntimeUIRoot.UpdatePointerHover(hoveredWidget);

        const auto inputState = uiLayer.GetSceneViewportInputState();
        if (m_MouseCaptureEnabled || !inputState || !inputState->PositionValid)
        {
            m_RuntimeUIRoot.UpdatePointerPress(nullptr, false, false);
            if (m_RuntimeUIOwnsPrimaryPress)
            {
                m_Input->ConsumeMouseButton(primaryButton);
                if (!physicalPrimaryDown)
                {
                    m_RuntimeUIOwnsPrimaryPress = false;
                }
            }
            return;
        }

        if (inputState->PrimaryPressed)
        {
            m_RuntimeUIOwnsPrimaryPress = hoveredWidget != nullptr;

            if (inputState->ImageHovered)
            {
                m_RuntimeUIRoot.SetFocus(hoveredWidget);
            }
            else
            {
                m_RuntimeUIRoot.ClearFocus();
            }
        }

        if (m_RuntimeUIOwnsPrimaryPress)
        {
            m_Input->ConsumeMouseButton(primaryButton);
            if (inputState->PrimaryReleased || !inputState->PrimaryDown)
            {
                m_RuntimeUIOwnsPrimaryPress = false;
            }
        }

        UI::Widget* activatedWidget = m_RuntimeUIRoot.UpdatePointerPress(
            hoveredWidget,
            inputState->PrimaryPressed,
            inputState->PrimaryDown,
            inputState->PrimaryReleased);

        if (activatedWidget)
        {
            activatedWidget->Activate();
        }
    }

    void Application::UpdateRuntimeUIFocusInput(const Renderer::UI::ImGuiLayer& uiLayer, const bool gamepadFocusHandled)
    {
        constexpr Input::KeyCode navigationKey = Input::KeyCode::Tab;

        const std::array presentationKeys
        {
            ImGuiKey_Enter,
            ImGuiKey_KeypadEnter,
            ImGuiKey_Space
        };

        const std::array gameplayKeys
        {
            Input::KeyCode::Enter,
            Input::KeyCode::KPEnter,
            Input::KeyCode::Space
        };

        const bool tabDown = ImGui::IsKeyDown(ImGuiKey_Tab);
        const bool tabPressed = ImGui::IsKeyPressed(ImGuiKey_Tab, false);
        const bool reverse = ImGui::GetIO().KeyShift;

        constexpr Input::GamepadCode confirmButton = Input::GamepadCode::South;

        // Read before applying the gamepad consumption mask.
        const bool confirmDown = m_Input->IsGamepadButtonDown(confirmButton);
        const bool confirmPressed = m_Input->IsGamepadButtonPressed(confirmButton);
        const bool confirmReleased = m_Input->IsGamepadButtonReleased(confirmButton);

        if (m_RuntimeUIOwnsGamepadConfirm)
        {
            m_Input->ConsumeGamepadButton(confirmButton);
            if (!confirmDown)
            {
                m_RuntimeUIOwnsGamepadConfirm = false;
            }
        }

        std::array<bool, 3> down{};
        std::array<bool, 3> pressed{};
        std::array<bool, 3> released{};

        for (std::size_t index = 0; index < presentationKeys.size(); ++index)
        {
            down[index] = ImGui::IsKeyDown(presentationKeys[index]);
            pressed[index] = ImGui::IsKeyPressed(presentationKeys[index], false);
            released[index] = ImGui::IsKeyReleased(presentationKeys[index]);

            if (m_RuntimeUIOwnsActivationKeys[index])
            {
                m_Input->ConsumeKey(gameplayKeys[index]);
                if (!down[index])
                {
                    m_RuntimeUIOwnsActivationKeys[index] = false;
                }
            }
        }

        if (m_RuntimeUIOwnsTab)
        {
            m_Input->ConsumeKey(navigationKey);
            if (!tabDown)
            {
                m_RuntimeUIOwnsTab = false;
            }
        }

        const auto inputState = uiLayer.GetSceneViewportInputState();

        if (m_MouseCaptureEnabled || !inputState || !inputState->KeyboardAvailable)
        {
            m_RuntimeUIRoot.ClearFocus();
            m_RuntimeUIActivationKey.reset();
            m_RuntimeUIGamepadConfirmActive = false;
            return;
        }

        UpdateRuntimeUILayout();

        bool focusHandled = gamepadFocusHandled;

        if (tabPressed && gamepadFocusHandled)
        {
            // A gamepad focus action already won this frame.
            m_Input->ConsumeKey(navigationKey);
            m_RuntimeUIOwnsTab = tabDown;
        }
        else if (tabPressed && m_RuntimeUIRoot.MoveFocus(reverse))
        {
            m_Input->ConsumeKey(navigationKey);
            m_RuntimeUIOwnsTab = tabDown;

            m_RuntimeUIRoot.UpdateFocusedPress(false, false);
            m_RuntimeUIActivationKey.reset();
            m_RuntimeUIGamepadConfirmActive = false;
            focusHandled = true;
        }

        UI::Widget* focused = m_RuntimeUIRoot.GetFocusedWidget();
        bool beginsActivation = false;

        for (std::size_t index = 0; index < presentationKeys.size(); ++index)
        {
            if ((!focused && !gamepadFocusHandled) || !pressed[index]) continue;

            m_Input->ConsumeKey(gameplayKeys[index]);
            m_RuntimeUIOwnsActivationKeys[index] = down[index];

            if (!m_RuntimeUIActivationKey &&
                !m_RuntimeUIGamepadConfirmActive &&
                !focusHandled)
            {
                m_RuntimeUIActivationKey = index;
                beginsActivation = true;
            }
        }

        bool beginsGamepadActivation = false;

        if ((focused || gamepadFocusHandled) && confirmPressed)
        {
            m_Input->ConsumeGamepadButton(confirmButton);
            m_RuntimeUIOwnsGamepadConfirm = confirmDown;

            if (!m_RuntimeUIActivationKey &&
                !m_RuntimeUIGamepadConfirmActive &&
                !focusHandled)
            {
                m_RuntimeUIGamepadConfirmActive = true;
                beginsGamepadActivation = true;
            }
        }

        UI::Widget* activated = nullptr;

        if (m_RuntimeUIActivationKey)
        {
            const std::size_t index = *m_RuntimeUIActivationKey;

            activated = m_RuntimeUIRoot.UpdateFocusedPress(beginsActivation, down[index], released[index]);
            if (released[index] || !down[index])
            {
                m_RuntimeUIActivationKey.reset();
            }
        }
        else if (m_RuntimeUIGamepadConfirmActive)
        {
            activated = m_RuntimeUIRoot.UpdateFocusedPress(beginsGamepadActivation, confirmDown, confirmReleased);
            if (confirmReleased || !confirmDown)
            {
                m_RuntimeUIGamepadConfirmActive = false;
            }
        }
        else
        {
            m_RuntimeUIRoot.UpdateFocusedPress(false, false);
        }

        if (activated)
        {
            activated->Activate();
        }
    }

    bool Application::UpdateRuntimeUIGamepadNavigation(const Renderer::UI::ImGuiLayer& uiLayer)
    {
        const std::array buttons
        {
            Input::GamepadCode::DpadUp,
            Input::GamepadCode::DpadDown
        };

        constexpr Input::GamepadCode cancelButton = Input::GamepadCode::East;

        const std::uint64_t generation = m_Input->GetGamepadGeneration();
        if (generation != m_RuntimeUIGamepadGeneration)
        {
            m_RuntimeUIGamepadGeneration = generation;
            m_RuntimeUIOwnsGamepadNavigation.fill(false);
            m_RuntimeUIOwnsGamepadConfirm = false;
            m_RuntimeUIOwnsGamepadCancel = false;

            if (m_RuntimeUIGamepadConfirmActive)
            {
                m_RuntimeUIRoot.UpdateFocusedPress(false, false);
                m_RuntimeUIGamepadConfirmActive = false;
            }
        }

        std::array<bool, 2> down{};
        std::array<bool, 2> pressed{};

        for (std::size_t index = 0; index < buttons.size(); ++index)
        {
            down[index] = m_Input->IsGamepadButtonDown(buttons[index]);
            pressed[index] = m_Input->IsGamepadButtonPressed(buttons[index]);

            if (m_RuntimeUIOwnsGamepadNavigation[index])
            {
                m_Input->ConsumeGamepadButton(buttons[index]);
                if (!down[index])
                {
                    m_RuntimeUIOwnsGamepadNavigation[index] = false;
                }
            }
        }

        // Sample before applying this frame's consumption mask.
        const bool cancelDown = m_Input->IsGamepadButtonDown(cancelButton);
        const bool cancelPressed = m_Input->IsGamepadButtonPressed(cancelButton);

        if (m_RuntimeUIOwnsGamepadCancel)
        {
            m_Input->ConsumeGamepadButton(cancelButton);
            if (!cancelDown)
            {
                m_RuntimeUIOwnsGamepadCancel = false;
            }
        }

        const auto inputState = uiLayer.GetSceneViewportInputState();
        if (m_MouseCaptureEnabled ||
            !inputState ||
            !inputState->KeyboardAvailable ||
            !m_Input->IsGamepadConnected())
            return false;

        const bool directionPressed = pressed[0] != pressed[1];
        if (!cancelPressed && !directionPressed) return false;

        UpdateRuntimeUILayout();

        if (cancelPressed && m_RuntimeUIRoot.GetFocusedWidget())
        {
            m_Input->ConsumeGamepadButton(cancelButton);
            m_RuntimeUIOwnsGamepadCancel = cancelDown;

            // Cancel wins over direction presses in the same sample.
            for (std::size_t index = 0; index < buttons.size(); ++index)
            {
                if (pressed[index])
                {
                    m_Input->ConsumeGamepadButton(buttons[index]);
                    m_RuntimeUIOwnsGamepadNavigation[index] = down[index];
                }
            }

            m_RuntimeUIRoot.ClearFocus();
            m_RuntimeUIActivationKey.reset();
            m_RuntimeUIGamepadConfirmActive = false;
            return true;
        }

        // No direction, or simultaneous opposing press transitions.
        if (!directionPressed)
        {
            return false;
        }

        const std::size_t index = pressed[0] ? 0 : 1;
        const bool reverse = index == 0;

        if (!m_RuntimeUIRoot.MoveFocus(reverse))
        {
            return false;
        }

        m_Input->ConsumeGamepadButton(buttons[index]);
        m_RuntimeUIOwnsGamepadNavigation[index] = down[index];

        m_RuntimeUIRoot.UpdateFocusedPress(false, false);
        m_RuntimeUIActivationKey.reset();
        m_RuntimeUIGamepadConfirmActive = false;
        return true;
    }

    bool Application::RunEditorBootstrapFrame(const FrameContext &frame)
    {
        if (!frame.UILayer) return false;

        auto& uiLayer = *frame.UILayer;
        uiLayer.BeginFrame();
        BuildEditorBootstrapUI(uiLayer);
        uiLayer.EndFrame();

        const auto cameraData = BuildActiveRenderCameraData(*m_Scene);
        const bool frameCompleted = m_Renderer->DrawFrame(*m_Scene, cameraData, uiLayer, false, std::nullopt);

        if (frameCompleted)
        {
            AdvanceEditorBootstrap();
        }
        return frameCompleted;
    }

    void Application::AdvanceEditorBootstrap()
    {
        switch (m_EditorBootstrapStage)
        {
            case EditorBootstrapStage::WaitingForFirstFrame:
            {
                m_EditorBootstrapStage = EditorBootstrapStage::PreparingProject;
                break;
            }

            case EditorBootstrapStage::PreparingProject:
            {
                if (!m_ProjectWorkflow->BeginStagedOpenProject(m_EditorProjectFilePath))
                {
                    m_EditorBootstrapStage = EditorBootstrapStage::Failed;
                    m_EditorBootstrapError = "Quiet could not prepare the selected project.";
                    break;
                }

                m_EditorBootstrapStage = EditorBootstrapStage::LoadingAssets;
                break;
            }

            case EditorBootstrapStage::LoadingAssets:
            {
                if (!m_ProjectAssetLoader->IsIncrementalReloadComplete())
                {
                    m_ProjectAssetLoader->AdvanceIncrementalReload();
                }

                if (m_ProjectAssetLoader->IsIncrementalReloadComplete())
                {
                    m_EditorBootstrapStage = EditorBootstrapStage::LoadingScene;
                }
                break;
            }

            case EditorBootstrapStage::LoadingScene:
            {
                m_ProjectWorkflow->FinishStagedOpenProject();
                m_EditorSceneWorkflow->ResetSceneSession();
                m_EditorBootstrapStage = EditorBootstrapStage::Ready;

                QUIET_CORE_INFO("Editor project bootstrap completed for '{}'.", m_EditorProjectFilePath.string());
                break;
            }

            case EditorBootstrapStage::Ready:
            case EditorBootstrapStage::Failed:
            default:
                break;
        }
    }

    void Application::BuildEditorBootstrapUI(Renderer::UI::ImGuiLayer &uiLayer)
    {
        namespace QUI = Renderer::UI;

        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        if (!viewport) return;

        ImGui::SetNextWindowPos(viewport->WorkPos, ImGuiCond_Always);
        ImGui::SetNextWindowSize(viewport->WorkSize, ImGuiCond_Always);

        constexpr ImGuiWindowFlags flags =
            ImGuiWindowFlags_NoTitleBar |
            ImGuiWindowFlags_NoResize |
            ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoCollapse |
            ImGuiWindowFlags_NoSavedSettings |
            ImGuiWindowFlags_NoDocking;

        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);

        ImGui::PushStyleColor(ImGuiCol_WindowBg, QUI::EditorColor::Background0);

        if (ImGui::Begin("##QuietEditorBootstrap", nullptr, flags))
        {
            const ImVec2 cardSize = uiLayer.Scale(ImVec2(520.0f, 215.0f));
            const ImVec2 available = ImGui::GetContentRegionAvail();

            ImGui::SetCursorPos(ImVec2(
                std::max(0.0f, (available.x - cardSize.x) * 0.5f),
                std::max(0.0f,(available.y - cardSize.y) * 0.5f))
            );

            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, uiLayer.Scale(ImVec2(24.0f, 22.0f)));
            ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, uiLayer.Scale(8.0f));

            ImGui::PushStyleColor(ImGuiCol_ChildBg, QUI::EditorColor::Background1);
            ImGui::PushStyleColor(ImGuiCol_Border, QUI::EditorColor::BorderSoft);

            ImGui::BeginChild("##BootstrapCard", cardSize, ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding);

            ImGui::PushStyleColor( ImGuiCol_Text, QUI::EditorColor::AccentHover);
            ImGui::TextUnformatted("QUIET");
            ImGui::PopStyleColor();

            ImGui::Spacing();

            const std::string projectName = m_EditorProjectFilePath.empty() ? "Project" : m_EditorProjectFilePath.stem().string();

            if (m_EditorBootstrapStage == EditorBootstrapStage::Failed)
            {
                ImGui::PushStyleColor(ImGuiCol_Text, QUI::EditorColor::Error);
                ImGui::TextUnformatted("Project loading failed");
                ImGui::PopStyleColor();

                ImGui::Spacing();

                ImGui::PushStyleColor(ImGuiCol_Text, QUI::EditorColor::TextMuted);
                ImGui::TextWrapped("%s", m_EditorBootstrapError.c_str());
                ImGui::PopStyleColor();

                ImGui::Spacing();

                if (QUI::EditorButton("Close Editor", ImVec2(uiLayer.Scale(130.0f), 0.0f)))
                {
                    m_Running = false;
                }
            }
            else
            {
                ImGui::PushStyleColor(ImGuiCol_Text, QUI::EditorColor::Text);
                ImGui::Text("Opening %s", projectName.c_str());
                ImGui::PopStyleColor();

                ImGui::Spacing();

                std::string statusText;
                float progress = 0.05f;

                switch (m_EditorBootstrapStage)
                {
                    case EditorBootstrapStage::WaitingForFirstFrame:
                    {
                        statusText = "Preparing editor...";
                        progress = 0.05f;
                        break;
                    }

                    case EditorBootstrapStage::PreparingProject:
                    {
                        statusText = "Reading project data...";
                        progress = 0.12f;
                        break;
                    }

                    case EditorBootstrapStage::LoadingAssets:
                    {
                        const Project::AssetReloadProgress& assetProgress = m_ProjectAssetLoader->GetIncrementalReloadProgress();
                        const auto* currentAsset = Project::AssetRegistryIO::FindByID(m_ProjectContext.GetAssetRegistry(), assetProgress.CurrentAssetID);
                        const std::string currentAssetLabel = currentAsset ? currentAsset->Name : UUIDToString(assetProgress.CurrentAssetID);

                        const float stageProgress = assetProgress.Total > 0 ? static_cast<float>(assetProgress.Completed) / static_cast<float>(assetProgress.Total) : 1.0f;
                        if (assetProgress.Stage == Project::AssetReloadStage::Meshes)
                        {
                            statusText = !assetProgress.CurrentAssetID.IsValid() ? "Loading meshes..." : "Loading mesh: " + currentAssetLabel;
                            progress = 0.15f + stageProgress * 0.35f;
                        }
                        else if (assetProgress.Stage == Project::AssetReloadStage::Textures)
                        {
                            statusText = !assetProgress.CurrentAssetID.IsValid() ? "Loading textures..." : "Loading texture: " + currentAssetLabel;
                            progress = 0.50f + stageProgress * 0.30f;
                        }
                        else if (assetProgress.Stage == Project::AssetReloadStage::Audio)
                        {
                            statusText = !assetProgress.CurrentAssetID.IsValid() ? "Loading audio..." : "Loading audio: " + currentAssetLabel;
                            progress = 0.80f + stageProgress * 0.10f;
                        }
                        else
                        {
                            statusText = "Finalizing assets...";
                            progress = 0.90f;
                        }
                        break;
                    }

                    case EditorBootstrapStage::LoadingScene:
                    {
                        statusText = "Loading startup scene...";
                        progress = 0.95f;
                        break;
                    }

                    case EditorBootstrapStage::Ready:
                    {
                        progress = 1.0f;
                        break;
                    }

                    case EditorBootstrapStage::Failed:
                    default:
                        break;
                }

                ImGui::PushStyleColor(ImGuiCol_Text, QUI::EditorColor::TextMuted);
                ImGui::TextUnformatted(statusText.c_str());
                ImGui::PopStyleColor();

                ImGui::Spacing();

                ImGui::PushStyleColor(ImGuiCol_PlotHistogram, QUI::EditorColor::Accent);
                ImGui::ProgressBar(progress, ImVec2(-1.0f, uiLayer.Scale(6.0f)), "");
                ImGui::PopStyleColor();

                ImGui::Spacing();

                ImGui::PushStyleColor(ImGuiCol_Text, QUI::EditorColor::TextDim);
                ImGui::TextWrapped("%s", m_EditorProjectFilePath.string().c_str());
                ImGui::PopStyleColor();
            }

            ImGui::EndChild();

            ImGui::PopStyleColor(2);
            ImGui::PopStyleVar(2);
        }

        ImGui::End();

        ImGui::PopStyleColor();
        ImGui::PopStyleVar(2);
    }

    bool Application::RunSandboxFrame(const FrameContext& frame)
    {
        if (!frame.UILayer)
        {
            QUIET_CORE_ERROR("Sandbox frame requested without a valid UI layer.");
            return false;
        }

        auto& uiLayer = *frame.UILayer;
        const float deltaTime = frame.DeltaTime;

        ProcessSandboxViewportResize();

        uiLayer.BeginFrame();
        {
            BuildSandboxUI(uiLayer);
        }
        uiLayer.EndFrame();

        UpdateRuntimeUIPointer(uiLayer);
        const bool gamepadFocusHandled = UpdateRuntimeUIGamepadNavigation(uiLayer);
        UpdateRuntimeUIFocusInput(uiLayer, gamepadFocusHandled);

        Scene::Scene& activeScene = *m_Scene;
        UpdateRuntimeSceneForFrame(activeScene, deltaTime);

        const auto activeCameraData = BuildActiveRenderCameraData(activeScene);

        BuildRuntimeUIPaintList();

        return m_Renderer->DrawFrame(
            activeScene,
            activeCameraData,
            uiLayer,
            false,
            std::nullopt,
            std::span<const UI::PaintCommand>(m_RuntimeUIPaintList));
    }

    void Application::FinalizePlatformWindows(const bool frameCompleted) const
    {
        if (frameCompleted && (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable))
        {
            ImGui::UpdatePlatformWindows();
            ImGui::RenderPlatformWindowsDefault();
        }
    }

    std::function<void()> Application::BuildEditorViewportOverlayCallback()
    {
        return [this]()
        {
            auto& overlayScene = GetActiveScene();

            m_EditorController->UpdateHoveredActorFromViewport(
                overlayScene,
                *m_FreeCamera,
                *m_Renderer,
                m_MouseCaptureEnabled);

            if (!HitTestRuntimeUI(m_Renderer->GetImGuiLayer()))
            {
                m_EditorController->TrySelectActorFromViewport(
                    *m_Input,
                    overlayScene,
                    m_MouseCaptureEnabled);
            }

            m_EditorController->HandleShortcuts(
                *m_Input,
                m_MouseCaptureEnabled);

            m_EditorController->DrawViewportDebugIcons(
                overlayScene,
                *m_FreeCamera,
                *m_Renderer);

            m_EditorController->BuildSelectedActorGizmo(
                overlayScene,
                *m_FreeCamera,
                *m_Renderer,
                m_MouseCaptureEnabled);
        };
    }

    Renderer::UI::ImGuiStats Application::BuildEditorStats(float deltaTime, const Scene::Scene &scene) const
    {
        Renderer::UI::ImGuiStats stats{};
        stats.FrameTimeMs = deltaTime * 1000.0f;
        stats.FPS = (deltaTime > 0.0f) ? (1.0f / deltaTime) : 0.0f;
        stats.ActorCount = static_cast<std::uint32_t>(scene.GetActors().size());
        stats.MeshCount = static_cast<std::uint32_t>(m_Renderer->GetMeshLibrary().GetCount());
        stats.SwapchainExtent = m_Renderer->GetSwapchainExtent();
        stats.MouseCaptured = m_MouseCaptureEnabled;
        stats.CameraPosition = GetActiveRenderCameraPosition(scene);
        return stats;
    }

    Renderer::Vulkan::CameraUniformData Application::BuildActiveRenderCameraData(const Scene::Scene &scene) const
    {
        const VkExtent2D sceneExtent = m_Renderer->GetSceneViewportExtent();

        const float safeWidth = (sceneExtent.width > 0) ? static_cast<float>(sceneExtent.width) : 1.0f;
        const float safeHeight = (sceneExtent.height > 0) ? static_cast<float>(sceneExtent.height) : 1.0f;
        const float aspect = safeWidth / safeHeight;

        if (const Scene::Actor* cameraActor = GetPreferredRenderCameraActor(scene))
        {
            return BuildSceneCameraUniformData(*cameraActor, aspect);
        }

        return m_FreeCamera->BuildUniformData(aspect, Renderer::UseRenderProjectionYFlip);
    }

    glm::vec3 Application::GetActiveRenderCameraPosition(const Scene::Scene &scene) const
    {
        if (const Scene::Actor* cameraActor = GetPreferredRenderCameraActor(scene))
        {
            return cameraActor->GetComponent<Scene::TransformComponent>().WorldTransform.Position;
        }

        return m_FreeCamera->GetPosition();
    }

    void Application::BuildAndProcessEditorUI(Renderer::UI::ImGuiLayer &uiLayer, Scene::Scene &activeScene, Editor::EditorState &editorState, float deltaTime)
    {
        const Renderer::UI::ImGuiStats stats = BuildEditorStats(deltaTime, activeScene);
        uiLayer.BuildEditorUI(
            stats,
            *m_Input,
            activeScene,
            *m_EditorController,
            editorState,
            m_ProjectContext,
            m_ProjectRegistry,
            m_Renderer->GetMeshLibrary(),
            m_Renderer->GetTextureLibrary(),
            *m_AudioSubsystem,
            m_Renderer->GetSceneViewportTextureID(),
            BuildEditorViewportOverlayCallback()
        );

        ProcessEditorViewportAssetDrop(activeScene, editorState);
        ProcessEditorViewportResize(editorState);
    }

    void Application::UpdateEditorCameraForFrame(Scene::Scene& activeScene, Editor::EditorState& editorState, const float deltaTime)
    {
        const bool isEditMode = editorState.Scene.Mode == Editor::SceneMode::Edit;
        const bool isSimulateMode = editorState.Scene.Mode == Editor::SceneMode::Simulate;

        UpdateEditorViewportNavigationCapture(activeScene, editorState);
        m_FreeCamera->SetMoveSpeed(editorState.Viewport.CameraMoveSpeed);

        const bool isPilotingEditCamera = isEditMode && UpdatePilotedEditorCamera(deltaTime);
        if (!isPilotingEditCamera && (isEditMode || isSimulateMode))
        {
            switch (m_ViewportNavigationMode)
            {
                case Editor::ViewportNavigationMode::Fly:
                {
                    m_FreeCamera->Update(*m_Input, deltaTime);
                    break;
                }

                case Editor::ViewportNavigationMode::Orbit:
                case Editor::ViewportNavigationMode::Pan:
                {
                    Scene::CameraPilotState state = m_FreeCamera->BuildPilotState();
                    const auto [deltaX, deltaY] = m_Input->GetMouseDelta();

                    if (m_ViewportNavigationMode == Editor::ViewportNavigationMode::Orbit)
                    {
                        Scene::CameraController::OrbitAround(state, m_ViewportNavigationPivot, deltaX, deltaY);
                    }
                    else
                    {
                        Scene::CameraController::Pan(
                            state,
                            m_ViewportNavigationPivot,
                            deltaX,
                            deltaY,
                            static_cast<float>(editorState.Viewport.Height),
                            m_FreeCamera->GetFovDegrees());
                    }

                    m_FreeCamera->ApplyPilotState(state);
                    break;
                }

                case Editor::ViewportNavigationMode::None:
                default:
                    break;
            }
        }
    }

    void Application::UpdateRuntimeSceneForFrame(Scene::Scene& activeScene, const float deltaTime)
    {
        if (activeScene.IsRuntimeActive())
        {
            activeScene.HandleRuntimeInput(*m_Input, deltaTime);
        }

        activeScene.Update(deltaTime);
    }

    void Application::BuildSandboxUI(Renderer::UI::ImGuiLayer &uiLayer)
    {
        std::uint32_t runtimeViewportWidth = 0;
        std::uint32_t runtimeViewportHeight = 0;

        uiLayer.BuildRuntimeUI(runtimeViewportWidth, runtimeViewportHeight, m_Renderer->GetSceneViewportTextureID());
    }

    bool Application::UpdatePilotedEditorCamera(float deltaTime)
    {
        if (!m_Spec.IsEditor() || !m_EditorController)
        {
            return false;
        }

        auto& editorState = m_EditorController->GetState();
        if (editorState.Scene.Mode != Editor::SceneMode::Edit || !editorState.Selection.PilotedCameraActorID.has_value())
        {
            return false;
        }

        Scene::Actor* actor = m_Scene->FindActorByID(editorState.Selection.PilotedCameraActorID.value());
        if (!actor)
        {
            editorState.Selection.PilotedCameraActorID.reset();
            return false;
        }

        Scene::CameraComponent* camera = actor->TryGetComponent<Scene::CameraComponent>();
        if (!camera)
        {
            editorState.Selection.PilotedCameraActorID.reset();
            return false;
        }

        auto& transform = actor->GetComponent<Scene::TransformComponent>().WorldTransform;

        Scene::CameraPilotState state = Scene::BuildPilotStateFromCameraTransform(transform);
        state.MoveSpeed = m_FreeCamera->GetMoveSpeed();
        state.LookSensitivity = m_FreeCamera->GetLookSensitivity();

        bool cameraChanged = false;

        switch (m_ViewportNavigationMode)
        {
            case Editor::ViewportNavigationMode::Fly:
            {
                Scene::CameraController::UpdateFromInput(state, *m_Input, deltaTime);
                cameraChanged = true;
                break;
            }

            case Editor::ViewportNavigationMode::Orbit:
            {
                const auto [deltaX, deltaY] = m_Input->GetMouseDelta();
                Scene::CameraController::OrbitAround(state, m_ViewportNavigationPivot, deltaX, deltaY);
                cameraChanged = true;
                break;
            }

            case Editor::ViewportNavigationMode::Pan:
            {
                const auto [deltaX, deltaY] = m_Input->GetMouseDelta();
                Scene::CameraController::Pan(state, m_ViewportNavigationPivot, deltaX, deltaY, static_cast<float>(editorState.Viewport.Height), camera->FieldOfViewDegrees);
                cameraChanged = true;
                break;
            }

            case Editor::ViewportNavigationMode::None:
            default:
                break;
        }

        if (cameraChanged)
        {
            Scene::ApplyPilotStateToCameraTransform(state, transform);
        }

        m_FreeCamera->ApplyPilotState(state );
        return true;
    }

    void Application::RelinkSceneStaticMeshes(Scene::Scene& scene)
    {
        auto& meshLibrary = m_Renderer->GetMeshLibrary();

        for (Scene::Actor& actor : scene.GetActors())
        {
            Scene::StaticMeshComponent* staticMesh = actor.TryGetComponent<Scene::StaticMeshComponent>();
            if (!staticMesh) continue;

            const UUID meshID = staticMesh->MeshResourceID;
            if (auto mesh = meshLibrary.TryGet(meshID))
            {
                staticMesh->Mesh = mesh;
            }
            else
            {
                QUIET_CORE_WARN("Could not relink actor '{}' to missing mesh resource '{}'.", actor.GetName(), UUIDToString(meshID));
            }
        }
    }
}
