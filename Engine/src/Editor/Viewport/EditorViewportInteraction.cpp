#include "Quiet/Editor/EditorController.h"

#include <optional>
#include <utility>

#include <glm/glm.hpp>
#include <glm/gtc/type_ptr.hpp>

#include "imgui.h"
#include "ImGuizmo.h"

#include "Quiet/Core/Log.h"
#include "Quiet/Input/Input.h"
#include "Quiet/Renderer/RenderConventions.h"

#include "Renderer/Vulkan/VulkanRenderer.h"
#include "Renderer/Vulkan/Mesh/MeshLibrary.h"
#include "Renderer/Vulkan/Mesh/StaticMesh.h"

#include "Scene/Actor.h"
#include "Scene/Scene.h"
#include "Scene/Camera/FreeCamera.h"

#include "Editor/Viewport/EditorViewportOverlay.h"
#include "Editor/Viewport/EditorViewportPicking.h"
#include "Editor/Viewport/EditorViewportProjection.h"
#include "Editor/Viewport/EditorViewportGizmo.h"

namespace
{
    std::optional<Quiet::Core::UUID> PickActorAtViewportPosition(const Quiet::Scene::Scene& scene,
                                                                 const Quiet::Scene::FreeCamera& camera,
                                                                 const Quiet::Renderer::Vulkan::VulkanRenderer& renderer,
                                                                 const Quiet::Editor::EditorViewportState& viewportState,
                                                                 const ImVec2& mousePosition)
    {
        const VkExtent2D sceneExtent = renderer.GetSceneViewportExtent();
        if (sceneExtent.width == 0 || sceneExtent.height == 0) return std::nullopt;

        const float aspect = static_cast<float>(sceneExtent.width) / static_cast<float>(sceneExtent.height);
        const auto cameraData = camera.BuildUniformData(aspect, Quiet::Renderer::UseEditorScreenProjectionYFlip);

        if (viewportState.ShowDebugIcons)
        {
            const auto debugIconHit = Quiet::Editor::PickViewportDebugIcon(scene, cameraData, viewportState, mousePosition);
            if (debugIconHit.has_value()) return debugIconHit;
        }

        Quiet::Math::Ray ray{};
        if (!Quiet::Editor::BuildViewportPickRay(mousePosition.x, mousePosition.y, viewportState, camera, renderer, ray))
        {
            return std::nullopt;
        }

        return Quiet::Editor::PickStaticMeshActor(scene, ray);
    }
}

namespace Quiet::Editor
{
    void EditorController::TrySelectActorFromViewport(const Input::Input& input, Scene::Scene& scene, const bool mouseCaptureEnabled)
    {
        if (mouseCaptureEnabled) return;
        if (m_State.Scene.Mode != SceneMode::Edit) return;
        if (m_State.Viewport.NavigationCaptureRequested != ViewportNavigationMode::None ||
            m_State.Viewport.NavigationMode != ViewportNavigationMode::None) return;

        const bool altDown = input.IsKeyDown(Input::KeyCode::LeftAlt) || input.IsKeyDown(Input::KeyCode::RightAlt);
        if (altDown) return;
        if (!m_State.Viewport.ImageHovered) return;
        if (ImGui::GetDragDropPayload()) return;
        if (!input.IsMouseButtonPressed(Input::MouseCode::ButtonLeft)) return;
        if (ImGuizmo::IsUsing() || ImGuizmo::IsOver()) return;

        const auto hoveredActorID = m_State.Selection.HoveredActorID;
        if (hoveredActorID.has_value() && scene.FindActorByID(hoveredActorID.value()))
        {
            m_State.Selection.SelectActor(hoveredActorID);
            QUIET_CORE_TRACE("Viewport selected hovered actor.");
        }
        else
        {
            m_State.Selection.SelectActor(std::nullopt);
        }
    }

    void EditorController::UpdateHoveredActorFromViewport(const Scene::Scene& scene,
                                                          const Scene::FreeCamera& camera,
                                                          const Renderer::Vulkan::VulkanRenderer& renderer,
                                                          const bool mouseCaptureEnabled)
    {
        auto& hoveredActorID = m_State.Selection.HoveredActorID;
        hoveredActorID.reset();

        if (mouseCaptureEnabled) return;
        if (m_State.Scene.Mode != SceneMode::Edit) return;
        if (!m_State.Viewport.ImageHovered) return;
        if (m_State.Viewport.NavigationCaptureRequested != ViewportNavigationMode::None ||
            m_State.Viewport.NavigationMode != ViewportNavigationMode::None) return;
        if (ImGui::GetDragDropPayload()) return;
        if (ImGuizmo::IsUsing() || ImGuizmo::IsOver()) return;

        hoveredActorID = PickActorAtViewportPosition(scene, camera, renderer, m_State.Viewport, ImGui::GetMousePos());
    }

    void EditorController::BuildSelectedActorGizmo(Scene::Scene& scene,
                                                   Scene::FreeCamera& camera,
                                                   const Renderer::Vulkan::VulkanRenderer& renderer,
                                                   bool mouseCaptureEnabled)
    {
        if (m_State.Scene.Mode != SceneMode::Edit) return;
        if (m_State.Selection.HasMultipleActors())
        {
            if (m_WasUsingGizmo)
            {
                EndSceneMutation(scene);
                m_WasUsingGizmo = false;
            }
            return;
        }
        if (mouseCaptureEnabled) return;
        if (m_State.Viewport.NavigationCaptureRequested != ViewportNavigationMode::None || m_State.Viewport.NavigationMode != ViewportNavigationMode::None) return;
        if (!renderer.IsSceneViewportReady()) return;
        const auto selectedActorID = m_State.Selection.GetPrimaryActorID();
        if (!selectedActorID) return;
        if (m_State.Viewport.Width == 0 || m_State.Viewport.Height == 0) return;

        const VkExtent2D sceneExtent = renderer.GetSceneViewportExtent();
        const float aspect =
            static_cast<float>(sceneExtent.width) /
            static_cast<float>(sceneExtent.height);

        const auto cameraData = camera.BuildUniformData(aspect, Renderer::UseEditorScreenProjectionYFlip);
        Scene::Actor* actor = scene.FindActorByID(*selectedActorID);
        if (!actor)
        {
            m_State.Selection.RemoveActor(*selectedActorID);
            return;
        }

        auto& transform = actor->GetComponent<Scene::TransformComponent>().WorldTransform;
        const GizmoTransformComponents components = MakeGizmoTransformComponents(transform);
        glm::mat4 model = ComposeGizmoMatrix(components);

        ImGuizmo::SetOrthographic(false);
        ImGuizmo::SetDrawlist();
        ImGuizmo::SetRect(
            m_State.Viewport.ScreenX,
            m_State.Viewport.ScreenY,
            static_cast<float>(m_State.Viewport.Width),
            static_cast<float>(m_State.Viewport.Height)
        );

        const ImGuizmo::OPERATION operation = ToImGuizmoOperation(m_State.Gizmo.Operation);
        const ImGuizmo::MODE mode = ToImGuizmoMode(m_State.Gizmo.Mode);

        const GizmoSnapSettings snapSettings = BuildGizmoSnapSettings(m_State.Gizmo);

        const bool changed = ImGuizmo::Manipulate(
            glm::value_ptr(cameraData.View),
            glm::value_ptr(cameraData.Projection),
            operation,
            mode,
            glm::value_ptr(model),
            nullptr,
            snapSettings.GetPointer()
        );

        const bool isUsingGizmo = ImGuizmo::IsUsing();
        if ((changed || isUsingGizmo) && !m_WasUsingGizmo)
            BeginSceneMutation(scene);

        if (changed || isUsingGizmo)
            ApplyGizmoMatrixToTransform(model, transform);

        if (!isUsingGizmo && m_WasUsingGizmo)
            EndSceneMutation(scene);

        m_WasUsingGizmo = isUsingGizmo;
    }

    void EditorController::DrawViewportDebugIcons(const Scene::Scene &scene,
                                                  const Scene::FreeCamera &camera,
                                                  const Renderer::Vulkan::VulkanRenderer &renderer) const
    {
        if (m_State.Scene.Mode == SceneMode::Play) return;
        if (!renderer.IsSceneViewportReady()) return;
        if (m_State.Viewport.Width == 0 || m_State.Viewport.Height == 0) return;

        const VkExtent2D sceneExtent = renderer.GetSceneViewportExtent();
        if (sceneExtent.width == 0 || sceneExtent.height == 0) return;

        const float aspect = static_cast<float>(sceneExtent.width) / static_cast<float>(sceneExtent.height);
        const auto cameraData = camera.BuildUniformData(aspect, Renderer::UseEditorScreenProjectionYFlip);

        ImDrawList* drawList = ImGui::GetWindowDrawList();

        const ImVec2 viewportMin(
            m_State.Viewport.ScreenX,
            m_State.Viewport.ScreenY
        );

        const ImVec2 viewportMax(
            m_State.Viewport.ScreenX + static_cast<float>(m_State.Viewport.Width),
            m_State.Viewport.ScreenY + static_cast<float>(m_State.Viewport.Height)
        );

        drawList->PushClipRect(viewportMin, viewportMax, true);

        const auto preview = GetNavigationPreview();
        for (std::size_t i = 0; i + 2 < preview.size(); i += 3)
        {
            ImVec2 points[3]{};
            if (!ProjectWorldToViewport(preview[i], cameraData, m_State.Viewport, points[0]) ||
                !ProjectWorldToViewport(preview[i + 1], cameraData, m_State.Viewport, points[1]) ||
                !ProjectWorldToViewport(preview[i + 2], cameraData, m_State.Viewport, points[2]))
            {
                continue;
            }

            const float area =
                (points[1].x - points[0].x) * (points[2].y - points[0].y) -
                (points[1].y - points[0].y) * (points[2].x - points[0].x);
            if (area == 0.0f) continue;
            if (area < 0.0f) std::swap(points[1], points[2]);

            drawList->AddTriangleFilled(points[0], points[1], points[2], IM_COL32(64, 205, 111, 100));
        }

        const auto selectedActorID = m_State.Selection.GetPrimaryActorID();

        if (m_State.Viewport.ShowPhysicsColliders)
        {
            for (const Scene::Actor& actor : scene.GetActors())
            {
                const bool selected = selectedActorID == actor.GetID();

                DrawPhysicsColliderOverlay(actor, cameraData, m_State.Viewport, drawList, selected);
            }
        }

        if (m_State.Viewport.ShowDebugIcons)
        {
            for (const Scene::Actor& actor : scene.GetActors())
            {
                const Scene::CameraComponent* camera = actor.TryGetComponent<Scene::CameraComponent>();
                const Scene::DirectionalLightComponent* directionalLight = actor.TryGetComponent<Scene::DirectionalLightComponent>();
                if (!camera && !directionalLight) continue;

                const Scene::TransformComponent& transform = actor.GetComponent<Scene::TransformComponent>();

                ImVec2 screenPosition{};

                if (!ProjectWorldToViewport(transform.WorldTransform.Position, cameraData, m_State.Viewport, screenPosition))
                {
                    continue;
                }

                const Core::UUID actorID = actor.GetID();
                const bool actorSelected = selectedActorID == actorID;

                const bool actorHovered =
                    !actorSelected &&
                    m_State.Selection.HoveredActorID.has_value() &&
                    m_State.Selection.HoveredActorID.value() == actorID;

                const bool selected = m_State.Viewport.ShowSelectionFeedback && actorSelected;
                const bool hovered = m_State.Viewport.ShowHoverFeedback && actorHovered;

                if (camera)
                {
                    DrawCameraFrustumOverlay(drawList, actor, *camera, cameraData, m_State.Viewport, selected, hovered);
                }

                if (directionalLight)
                {
                    DrawDirectionalLightDirectionOverlay(drawList, actor, *directionalLight, cameraData, m_State.Viewport, selected, hovered);
                }

                float verticalOffset = 0.0f;

                if (camera)
                {
                    const ImVec2 iconPosition(screenPosition.x, screenPosition.y + verticalOffset);
                    DrawCameraDebugIcon(drawList, iconPosition, selected, hovered);
                    DrawDebugLabel(drawList, iconPosition, "Camera", selected, hovered);

                    verticalOffset += 22.0f;
                }

                if (directionalLight)
                {
                    const ImVec2 iconPosition(screenPosition.x, screenPosition.y + verticalOffset);
                    DrawDirectionalLightDebugIcon(drawList, iconPosition, selected, hovered);
                    DrawDebugLabel(drawList, iconPosition, "Light", selected, hovered);
                }
            }
        }

        if (m_State.Viewport.ActiveMeshAssetDrop.has_value())
        {
            const EditorViewportAssetDropRequest& previewRequest = m_State.Viewport.ActiveMeshAssetDrop.value();
            const auto previewMesh = renderer.GetMeshLibrary() .TryGet(previewRequest.AssetID);
            Math::Ray previewRay{};

            if (previewMesh && BuildViewportPickRay(previewRequest.ScreenX, previewRequest.ScreenY, m_State.Viewport, camera, renderer, previewRay))
            {
                const glm::vec3 previewPosition = CalculateViewportMeshPlacementPosition(previewRay, *previewMesh);
                DrawViewportMeshDropPreview(*previewMesh, previewPosition, cameraData, m_State.Viewport, drawList);
            }
        }

        if (m_State.Viewport.ShowHoverFeedback && m_State.Selection.HoveredActorID.has_value())
        {
            const Core::UUID hoveredActorID = m_State.Selection.HoveredActorID.value();

            if (selectedActorID != hoveredActorID)
            {
                const Scene::Actor* hoveredActor = scene.FindActorByID(hoveredActorID);
                if (hoveredActor)
                {
                    DrawHoveredActorViewportOverlay(*hoveredActor, cameraData, m_State.Viewport, drawList);
                }
            }
        }

        if (m_State.Viewport.ShowSelectionFeedback && selectedActorID)
        {
            const Scene::Actor* selectedActor = scene.FindActorByID(*selectedActorID);
            if (selectedActor)
            {
                DrawSelectedActorViewportOverlay(*selectedActor, cameraData, m_State.Viewport, drawList);
            }
        }

        drawList->PopClipRect();
    }
}
