#include "Scene.h"

#include <optional>
#include <algorithm>
#include <stdexcept>
#include <unordered_set>
#include <utility>

#include "Audio/AudioWorld.h"
#include "Physics/PhysicsWorld.h"
#include "Scripting/ScriptWorld.h"
#include "Navigation/NavigationQuery.h"
#include "Scene/Camera/CameraPilotUtils.h"
#include "Camera/CameraController.h"

#include "Quiet/Core/Log.h"


namespace Quiet::Scene
{
    Scene::Scene()
    {
        QUIET_CORE_INFO("Initialized scene");
    }

    Scene::Scene(const Scene& other) : Scene()
    {
        *this = other;
    }

    Scene& Scene::operator=(const Scene& other)
    {
        if (this == &other) return *this;

        Clear();

        m_AudioSettings = other.m_AudioSettings;
        m_PhysicsSettings = other.m_PhysicsSettings;
        m_RenderSettings = other.m_RenderSettings;
        m_HUDSelection = other.m_HUDSelection;
        for (const Actor& source : other.m_Actors)
        {
            Actor& target = CreateActorWithID(source.GetID(), source.GetName());
            target.GetComponent<TransformComponent>() = source.GetComponent<TransformComponent>();

            if (const auto* component = source.TryGetComponent<TextComponent>())
                target.AddComponent<TextComponent>(*component);

            if (const auto* component = source.TryGetComponent<UIRectComponent>())
                target.AddComponent<UIRectComponent>(*component);

            if (const auto* component = source.TryGetComponent<StaticMeshComponent>())
                target.AddComponent<StaticMeshComponent>(*component);

            if (const auto* component = source.TryGetComponent<MaterialComponent>())
                target.AddComponent<MaterialComponent>(*component);

            if (const auto* component = source.TryGetComponent<DirectionalLightComponent>())
                target.AddComponent<DirectionalLightComponent>(*component);

            if (const auto* component = source.TryGetComponent<RotatorComponent>())
                target.AddComponent<RotatorComponent>(*component);

            if (const auto* component = source.TryGetComponent<CameraComponent>())
                target.AddComponent<CameraComponent>(*component);

            if (const auto* component = source.TryGetComponent<AudioSourceComponent>())
                target.AddComponent<AudioSourceComponent>(*component);

            if (const auto* component = source.TryGetComponent<AudioListenerComponent>())
                target.AddComponent<AudioListenerComponent>(*component);

            if (const auto* component = source.TryGetComponent<ScriptComponent>())
                target.AddComponent<ScriptComponent>(*component);

            if (const auto* component = source.TryGetComponent<RigidBodyComponent>())
                target.AddComponent<RigidBodyComponent>(*component);

            if (const auto* component = source.TryGetComponent<BoxColliderComponent>())
                target.AddComponent<BoxColliderComponent>(*component);

            if (const auto* component = source.TryGetComponent<NavigationBoundsComponent>())
                target.AddComponent<NavigationBoundsComponent>(*component);

            if (const auto* component = source.TryGetComponent<SphereColliderComponent>())
                target.AddComponent<SphereColliderComponent>(*component);

            if (const auto* component = source.TryGetComponent<CapsuleColliderComponent>())
                target.AddComponent<CapsuleColliderComponent>(*component);
        }

        m_Hierarchy = other.m_Hierarchy;
        m_RuntimeMode = RuntimeMode::None;
        return *this;
    }

    Scene::~Scene() = default;

    Actor& Scene::CreateActor(const std::string& name)
    {
        return CreateActorWithID(Core::UUIDGenerator::New(), name);
    }

    Actor& Scene::CreateActorWithID(Core::UUID id, const std::string& name)
    {
        const entt::entity entity = m_Registry.create();

        m_Registry.emplace<ActorIdentityComponent>(entity, ActorIdentityComponent{ id, name });
        m_Registry.emplace<TransformComponent>(entity);

        Actor actor(m_Registry, entity);
        m_Actors.push_back(std::move(actor));

        AddActorToHierarchyRoot(id);
        return m_Actors.back();
    }

    Actor& Scene::DuplicateActor(Core::UUID sourceID)
    {
        Actor* duplicate = TryDuplicateActor(sourceID);
        if (!duplicate)
        {
            QUIET_CORE_ERROR("Failed to duplicate actor.");
            throw std::runtime_error("Scene::DuplicateActor failed.");
        }

        return *duplicate;
    }

    Actor* Scene::TryDuplicateActor(Core::UUID sourceID)
    {
        return TryDuplicateActorWithID(sourceID, Core::UUIDGenerator::New());
    }

    bool Scene::DestroyActorByID(Core::UUID id)
    {
        const auto it =
            std::find_if(
                m_Actors.begin(),
                m_Actors.end(),
                [id](const Actor& actor)
                {
                    return actor.GetID() == id;
                }
            );

        if (it == m_Actors.end()) return false;

        const entt::entity entity = it->m_Entity;
        if (m_Registry.valid(entity))
        {
            m_Registry.destroy(entity);
        }

        m_Actors.erase(it);
        RemoveActorFromHierarchy(id);
        return true;
    }

    void Scene::Clear()
    {
        m_ScriptWorld.reset();
        m_NavigationQuery.reset();
        m_AudioWorld.reset();
        m_PhysicsWorld.reset();
        m_PhysicsContactEvents.clear();
        m_PendingRuntimeActorCreations.clear();
        m_PendingRuntimeActorDestructions.clear();
        m_AudioSettings = SceneAudioSettings{};
        m_PhysicsSettings = ScenePhysicsSettings{};
        m_RenderSettings = SceneRenderSettings{};
        m_HUDSelection.reset();
        m_Hierarchy = SceneHierarchyState{};
        m_Registry.clear();
        m_Actors.clear();
        m_RuntimeMode = RuntimeMode::None;
    }

    void Scene::ResetHierarchyFromActors()
    {
        m_Hierarchy.RootNodes.clear();
        m_Hierarchy.RootNodes.reserve(m_Actors.size());
        m_Hierarchy.Folders.clear();

        for (const Actor& actor : m_Actors)
        {
            AddActorToHierarchyRoot(actor.GetID());
        }
    }

    void Scene::SetHierarchy(SceneHierarchyState hierarchy)
    {
        m_Hierarchy = std::move(hierarchy);
        SanitizeHierarchy();
    }

    Core::UUID Scene::CreateHierarchyFolder(const std::string &name)
    {
        SceneHierarchyFolder folder{};
        folder.ID = Core::UUIDGenerator::New();
        folder.Name = name.empty() ? "Folder" : name;
        folder.Expanded = true;

        const Core::UUID folderID = folder.ID;

        m_Hierarchy.Folders.push_back(std::move(folder));
        m_Hierarchy.RootNodes.push_back(SceneHierarchyNode{ SceneHierarchyNodeType::Folder, folderID });

        return folderID;
    }

    SceneHierarchyFolder* Scene::FindHierarchyFolder(Core::UUID folderID)
    {
        const auto it = std::find_if(
                m_Hierarchy.Folders.begin(),
                m_Hierarchy.Folders.end(),
                [folderID](const SceneHierarchyFolder& folder)
                {
                    return folder.ID == folderID;
                }
            );

        return it != m_Hierarchy.Folders.end() ? &(*it) : nullptr;
    }

    const SceneHierarchyFolder* Scene::FindHierarchyFolder(Core::UUID folderID) const
    {
        const auto it = std::find_if(
                m_Hierarchy.Folders.begin(),
                m_Hierarchy.Folders.end(),
                [folderID](const SceneHierarchyFolder& folder)
                {
                    return folder.ID == folderID;
                }
            );

        return it != m_Hierarchy.Folders.end() ? &(*it) : nullptr;
    }

    bool Scene::RenameHierarchyFolder(Core::UUID folderID, const std::string &newName)
    {
        SceneHierarchyFolder* folder = FindHierarchyFolder(folderID);
        if (!folder) return false;

        folder->Name = newName.empty() ? "Folder" : newName;
        return true;
    }

    bool Scene::DeleteEmptyHierarchyFolder(Core::UUID folderID)
    {
        const auto folderIt = std::find_if(
        m_Hierarchy.Folders.begin(),
        m_Hierarchy.Folders.end(),
        [folderID](const SceneHierarchyFolder& folder)
            {
                return folder.ID == folderID;
            }
        );

        if (folderIt == m_Hierarchy.Folders.end()) return false;
        if (!folderIt->Children.empty()) return false;
        m_Hierarchy.Folders.erase(folderIt);

        const auto removeFolderNode = [folderID](std::vector<SceneHierarchyNode>& nodes)
        {
            nodes.erase(
                std::remove_if(
                    nodes.begin(),
                    nodes.end(),
                    [folderID](const SceneHierarchyNode& node)
                    {
                        return node.Type == SceneHierarchyNodeType::Folder && node.ID == folderID;
                    }
                ),
                nodes.end()
            );
        };

        removeFolderNode(m_Hierarchy.RootNodes);
        for (SceneHierarchyFolder& folder : m_Hierarchy.Folders)
        {
            removeFolderNode(folder.Children);
        }

        return true;
    }

    bool Scene::MoveActorToHierarchyFolder(Core::UUID actorID, Core::UUID folderID)
    {
        if (!FindActorByID(actorID)) return false;

        SceneHierarchyFolder* targetFolder = FindHierarchyFolder(folderID);
        if (!targetFolder) return false;

        const bool alreadyInTargetFolder = std::any_of(
            targetFolder->Children.begin(),
            targetFolder->Children.end(),
            [actorID](const SceneHierarchyNode& node)
            {
                return node.Type == SceneHierarchyNodeType::Actor && node.ID == actorID;
            }
        );

        if (alreadyInTargetFolder) return false;
        RemoveActorFromHierarchy(actorID);

        targetFolder = FindHierarchyFolder(folderID);
        if (!targetFolder) return false;

        targetFolder->Children.push_back(SceneHierarchyNode{ SceneHierarchyNodeType::Actor, actorID });
        return true;
    }

    bool Scene::MoveActorToHierarchyRoot(Core::UUID actorID)
    {
        if (!FindActorByID(actorID)) return false;

        const bool alreadyInRoot = std::any_of(
            m_Hierarchy.RootNodes.begin(),
            m_Hierarchy.RootNodes.end(),
            [actorID](const SceneHierarchyNode& node)
            {
                return node.Type == SceneHierarchyNodeType::Actor && node.ID == actorID;
            }
        );

        if (alreadyInRoot) return false;

        RemoveActorFromHierarchy(actorID);
        AddActorToHierarchyRoot(actorID);

        return true;
    }

    bool Scene::MoveHierarchyRootNode(SceneHierarchyNodeType nodeType, Core::UUID nodeID, std::size_t destinationIndex)
    {
        if (destinationIndex >= m_Hierarchy.RootNodes.size()) return false;

        const auto sourceIt = std::find_if(
        m_Hierarchy.RootNodes.begin(),
        m_Hierarchy.RootNodes.end(),
        [nodeType, nodeID](const SceneHierarchyNode& node)
            {
                return node.Type == nodeType && node.ID == nodeID;
            }
        );

        if (sourceIt == m_Hierarchy.RootNodes.end()) return false;
        const std::size_t sourceIndex = static_cast<std::size_t>(std::distance(m_Hierarchy.RootNodes.begin(), sourceIt));
        if (sourceIndex == destinationIndex) return false;

        SceneHierarchyNode movedNode = *sourceIt;
        m_Hierarchy.RootNodes.erase(sourceIt);

        using DifferenceType = std::vector<SceneHierarchyNode>::difference_type;

        m_Hierarchy.RootNodes.insert(m_Hierarchy.RootNodes.begin() + static_cast<DifferenceType>(destinationIndex), movedNode);
        return true;
    }

    void Scene::AddActorToHierarchyRoot(const Core::UUID actorID)
    {
        if (!actorID.IsValid()) return;

        const bool alreadyInRoot = std::any_of(
            m_Hierarchy.RootNodes.begin(),
            m_Hierarchy.RootNodes.end(),
            [actorID](const SceneHierarchyNode& node)
            {
                return node.Type == SceneHierarchyNodeType::Actor && node.ID == actorID;
            }
        );

        if (alreadyInRoot) return;
        m_Hierarchy.RootNodes.push_back(SceneHierarchyNode{ SceneHierarchyNodeType::Actor, actorID });
    }

    void Scene::RemoveActorFromHierarchy(const Core::UUID actorID)
    {
        const auto removeActorNode = [actorID](std::vector<SceneHierarchyNode>& nodes)
        {
            nodes.erase(
                std::remove_if(
                    nodes.begin(),
                    nodes.end(),
                    [actorID](const SceneHierarchyNode& node)
                    {
                        return node.Type == SceneHierarchyNodeType::Actor && node.ID == actorID;
                    }
                ),
                nodes.end()
            );
        };

        removeActorNode(m_Hierarchy.RootNodes);
        for (SceneHierarchyFolder& folder : m_Hierarchy.Folders)
        {
            removeActorNode(folder.Children);
        }
    }

    void Scene::FlushRuntimeActorCreations()
    {
        if (!IsRuntimeActive() || m_PendingRuntimeActorCreations.empty()) return;
        std::vector<RuntimeActorCreationRequest> requests = std::move(m_PendingRuntimeActorCreations);
        m_PendingRuntimeActorCreations.clear();

        std::size_t createdCount = 0;

        for (RuntimeActorCreationRequest& request : requests)
        {
            if (!request.ActorID.IsValid() || FindActorByID(request.ActorID)) continue;
            if (request.SourceActorID.IsValid())
            {
                if (!TryDuplicateActorWithID(request.SourceActorID, request.ActorID)) continue;
            }
            else
            {
                CreateActorWithID(request.ActorID, request.Name);
            }

            ++createdCount;
        }

        if (createdCount > 0)
        {
            QUIET_CORE_INFO("Created {} queued runtime actor(s).", createdCount);
        }
    }

    void Scene::FlushRuntimeActorDestructions()
    {
        if (!IsRuntimeActive() || m_PendingRuntimeActorDestructions.empty()) return;

        std::size_t index = 0;
        std::size_t destroyedCount = 0;

        // OnDestroy callbacks are allowed to request destruction
        // of another Actor. Such requests append to this vector and
        // are therefore processed later in this same safe phase.
        while (index < m_PendingRuntimeActorDestructions.size())
        {
            const Core::UUID actorID = m_PendingRuntimeActorDestructions[index++];
            if (!FindActorByID(actorID)) continue;

            // OnDestroy must execute while the Actor and all native
            // runtime systems are still valid.
            if (m_ScriptWorld)
            {
                m_ScriptWorld->NotifyActorWillBeDestroyed(actorID);
            }

            if (DestroyActorByID(actorID))
            {
                ++destroyedCount;
            }
        }
        m_PendingRuntimeActorDestructions.clear();

        if (destroyedCount > 0)
        {
            QUIET_CORE_INFO("Destroyed {} queued runtime actor(s).", destroyedCount);
        }
    }

    void Scene::SanitizeHierarchy()
    {
        std::unordered_set<Core::UUID> validActorIDs;
        validActorIDs.reserve(m_Actors.size());

        for (const Actor& actor : m_Actors)
        {
            const Core::UUID actorID = actor.GetID();
            if (actorID.IsValid())
            {
                validActorIDs.insert(actorID);
            }
        }
        std::unordered_set<Core::UUID> validFolderIDs;
        validFolderIDs.reserve(m_Hierarchy.Folders.size());

        std::unordered_set<Core::UUID> placedActorIDs;
        placedActorIDs.reserve(validActorIDs.size());

        std::vector<SceneHierarchyFolder> sanitizedFolders;
        sanitizedFolders.reserve(m_Hierarchy.Folders.size());

        for (SceneHierarchyFolder& folder : m_Hierarchy.Folders)
        {
            if (!folder.ID.IsValid())
            {
                QUIET_CORE_WARN("Skipping hierarchy folder with invalid ID.");
                continue;
            }

            if (validFolderIDs.contains(folder.ID))
            {
                QUIET_CORE_WARN("Skipping duplicate hierarchy folder '{}'.", Core::UUIDToString(folder.ID));
                continue;
            }

            validFolderIDs.insert(folder.ID);

            std::unordered_set<Core::UUID> childActorIDs;
            std::vector<SceneHierarchyNode> sanitizedChildren;
            sanitizedChildren.reserve(folder.Children.size());

            for (const SceneHierarchyNode& childNode : folder.Children)
            {
                if (childNode.Type != SceneHierarchyNodeType::Actor)
                {
                    QUIET_CORE_WARN("Skipping unsupported non-actor child node in hierarchy folder '{}'.", Core::UUIDToString(folder.ID));
                    continue;
                }

                if (!validActorIDs.contains(childNode.ID))
                {
                    QUIET_CORE_WARN("Skipping hierarchy child actor '{}' because the actor does not exist.", Core::UUIDToString(childNode.ID));
                    continue;
                }

                if (childActorIDs.contains(childNode.ID))
                {
                    QUIET_CORE_WARN("Skipping duplicate actor '{}' inside hierarchy folder '{}'.", Core::UUIDToString(childNode.ID), Core::UUIDToString(folder.ID));
                    continue;
                }

                if (placedActorIDs.contains(childNode.ID))
                {
                    QUIET_CORE_WARN("Skipping actor '{}' in hierarchy folder '{}' because it is already placed elsewhere.", Core::UUIDToString(childNode.ID), Core::UUIDToString(folder.ID));
                    continue;
                }

                childActorIDs.insert(childNode.ID);
                placedActorIDs.insert(childNode.ID);
                sanitizedChildren.push_back(childNode);
            }

            folder.Children = std::move(sanitizedChildren);
            sanitizedFolders.push_back(std::move(folder));
        }

        m_Hierarchy.Folders = std::move(sanitizedFolders);

        validFolderIDs.clear();
        validFolderIDs.reserve(m_Hierarchy.Folders.size());

        for (const SceneHierarchyFolder& folder : m_Hierarchy.Folders)
        {
            validFolderIDs.insert(folder.ID);
        }

        std::unordered_set<Core::UUID> placedFolderIDs;
        placedFolderIDs.reserve(validFolderIDs.size());

        std::vector<SceneHierarchyNode> sanitizedRootNodes;
        sanitizedRootNodes.reserve(m_Hierarchy.RootNodes.size() + m_Actors.size());

        for (const SceneHierarchyNode& rootNode : m_Hierarchy.RootNodes)
        {
            if (rootNode.Type == SceneHierarchyNodeType::Actor)
            {
                if (!validActorIDs.contains(rootNode.ID))
                {
                    QUIET_CORE_WARN("Skipping hierarchy root actor '{}' because the actor does not exist.", Core::UUIDToString(rootNode.ID));
                    continue;
                }

                if (placedActorIDs.contains(rootNode.ID))
                {
                    QUIET_CORE_WARN("Skipping duplicate hierarchy root actor '{}'.", Core::UUIDToString(rootNode.ID));
                    continue;
                }

                placedActorIDs.insert(rootNode.ID);
                sanitizedRootNodes.push_back(rootNode);
                continue;
            }

            if (rootNode.Type == SceneHierarchyNodeType::Folder)
            {
                if (!validFolderIDs.contains(rootNode.ID))
                {
                    QUIET_CORE_WARN("Skipping hierarchy root folder '{}' because the folder does not exist.", Core::UUIDToString(rootNode.ID));
                    continue;
                }

                if (placedFolderIDs.contains(rootNode.ID))
                {
                    QUIET_CORE_WARN("Skipping duplicate hierarchy root folder '{}'.", Core::UUIDToString(rootNode.ID));
                    continue;
                }

                placedFolderIDs.insert(rootNode.ID);
                sanitizedRootNodes.push_back(rootNode);
                continue;
            }
        }

        for (const Actor& actor : m_Actors)
        {
            const Core::UUID actorID = actor.GetID();
            if (!actorID.IsValid()) continue;
            if (placedActorIDs.contains(actorID)) continue;

            sanitizedRootNodes.push_back(SceneHierarchyNode{ SceneHierarchyNodeType::Actor, actorID });
            placedActorIDs.insert(actorID);

            QUIET_CORE_WARN("Hierarchy metadata was missing actor '{}'. Appended actor to root.", Core::UUIDToString(actorID));
        }

        m_Hierarchy.RootNodes = std::move(sanitizedRootNodes);
    }

    Actor* Scene::TryDuplicateActorWithID(Core::UUID sourceID, Core::UUID duplicateID)
    {
        if (!duplicateID.IsValid() || FindActorByID(duplicateID))
        {
            QUIET_CORE_WARN("TryDuplicateActorWithID failed. Duplicate actor ID is invalid or already exists.");
            return nullptr;
        }

        const Actor* source = FindActorByID(sourceID);
        if (!source)
        {
            QUIET_CORE_WARN("TryDuplicateActor failed. Source actor not found.");
            return nullptr;
        }

        const std::string duplicateName = source->GetName().empty() ? "Actor Copy" : source->GetName() + " Copy";

        if (source->HasComponent<NavigationBoundsComponent>())
        {
            QUIET_CORE_WARN("A Scene can contain only one Navigation Bounds Volume.");
            return nullptr;
        }

        const TransformComponent transform = source->GetComponent<TransformComponent>();
        std::optional<StaticMeshComponent> staticMesh;
        std::optional<MaterialComponent> material;
        std::optional<DirectionalLightComponent> directionalLight;
        std::optional<RotatorComponent> rotator;
        std::optional<CameraComponent> camera;
        std::optional<AudioSourceComponent> audioSource;
        std::optional<AudioListenerComponent> audioListener;
        std::optional<ScriptComponent> script;
        std::optional<RigidBodyComponent> rigidBody;
        std::optional<BoxColliderComponent> boxCollider;
        std::optional<SphereColliderComponent> sphereCollider;
        std::optional<CapsuleColliderComponent> capsuleCollider;
        std::optional<TextComponent> text;
        std::optional<UIRectComponent> uiRect;

        if (const auto* component = source->TryGetComponent<StaticMeshComponent>())
            staticMesh = *component;

        if (const auto* component = source->TryGetComponent<MaterialComponent>())
            material = *component;

        if (const auto* component = source->TryGetComponent<DirectionalLightComponent>())
            directionalLight = *component;

        if (const auto* component = source->TryGetComponent<RotatorComponent>())
            rotator = *component;

        if (const auto* component = source->TryGetComponent<CameraComponent>())
            camera = *component;

        if (const auto* component = source->TryGetComponent<AudioSourceComponent>())
            audioSource = *component;

        if (const auto* component = source->TryGetComponent<AudioListenerComponent>())
            audioListener = *component;

        if (const auto* component = source->TryGetComponent<ScriptComponent>())
            script = *component;

        if (const auto* component = source->TryGetComponent<RigidBodyComponent>())
            rigidBody = *component;

        if (const auto* component = source->TryGetComponent<BoxColliderComponent>())
            boxCollider = *component;

        if (const auto* component = source->TryGetComponent<SphereColliderComponent>())
            sphereCollider = *component;

        if (const auto* component = source->TryGetComponent<CapsuleColliderComponent>())
            capsuleCollider = *component;

        if (const auto* component = source->TryGetComponent<TextComponent>())
            text = *component;

        if (const auto* component = source->TryGetComponent<UIRectComponent>())
            uiRect = *component;

        Actor& duplicate = CreateActorWithID(duplicateID, duplicateName);
        duplicate.GetComponent<TransformComponent>() = transform;

        if (staticMesh)         duplicate.AddComponent<StaticMeshComponent>(*staticMesh);
        if (material)           duplicate.AddComponent<MaterialComponent>(*material);
        if (directionalLight)   duplicate.AddComponent<DirectionalLightComponent>(*directionalLight);
        if (rotator)            duplicate.AddComponent<RotatorComponent>(*rotator);
        if (camera)             duplicate.AddComponent<CameraComponent>(*camera);
        if (audioSource)        duplicate.AddComponent<AudioSourceComponent>(*audioSource);
        if (audioListener)      duplicate.AddComponent<AudioListenerComponent>(*audioListener);
        if (script)             duplicate.AddComponent<ScriptComponent>(*script);
        if (rigidBody)          duplicate.AddComponent<RigidBodyComponent>(*rigidBody);
        if (boxCollider)        duplicate.AddComponent<BoxColliderComponent>(*boxCollider);
        if (sphereCollider)     duplicate.AddComponent<SphereColliderComponent>(*sphereCollider);
        if (capsuleCollider)    duplicate.AddComponent<CapsuleColliderComponent>(*capsuleCollider);
        if (text)               duplicate.AddComponent<TextComponent>(*text);
        if (uiRect)             duplicate.AddComponent<UIRectComponent>(*uiRect);
        return &duplicate;
    }

    void Scene::BeginRuntime(RuntimeMode mode,
                             Physics::PhysicsSubsystem& physicsSubsystem,
                             Audio::AudioSubsystem& audioSubsystem,
                             const Project::ProjectContext& projectContext,
                             const Input::Input& input,
                             const Navigation::BakedNavigationTile* navigationTile)
    {
        if (mode == RuntimeMode::None)
        {
            QUIET_CORE_WARN("Scene::BeginRuntime called with RuntimeMode::None.");
            return;
        }

        if (m_RuntimeMode != RuntimeMode::None)
        {
            QUIET_CORE_WARN("Scene runtime already active. Restarting runtime mode.");
            EndRuntime();
        }

        // Physics
        m_PhysicsContactEvents.clear();
        m_PhysicsWorld = std::make_unique<Physics::PhysicsWorld>(physicsSubsystem, m_PhysicsSettings.Gravity);
        m_PhysicsWorld->BuildBodies(m_Registry);

        // Navigation
        std::unique_ptr<Navigation::NavigationQuery> navigationQuery;
        if (navigationTile)
        {
            navigationQuery = std::make_unique<Navigation::NavigationQuery>();
            std::string error;
            if (!navigationQuery->LoadBakedTile(*navigationTile, error))
            {
                QUIET_CORE_WARN("Scene navigation setup failed: {}", error);
                navigationQuery.reset();
            }
        }

        // Audio
        m_AudioWorld = std::make_unique<Audio::AudioWorld>(audioSubsystem);
        m_AudioWorld->ApplyMixSettings(m_AudioSettings);
        entt::entity audioListenerEntity = entt::null;

        if (const Actor* listener = FindPrimaryAudioListenerActor())
        {
            audioListenerEntity = FindEntityByID(listener->GetID());
        }
        m_AudioWorld->BuildSources(m_Registry, audioListenerEntity);

        // Scripting
        m_ScriptWorld = std::make_unique<Scripting::ScriptWorld>(*this, projectContext, input);
        m_PendingRuntimeActorCreations.clear();
        m_PendingRuntimeActorDestructions.clear();
        m_RuntimeMode = mode;
        m_NavigationQuery = std::move(navigationQuery);
        OnRuntimeBegin(mode);

        m_ScriptWorld->BuildInstances();
        m_ScriptWorld->Begin();
    }

    void Scene::EndRuntime()
    {
        if (m_RuntimeMode == RuntimeMode::None) return;
        const RuntimeMode previousMode = m_RuntimeMode;

        if (m_ScriptWorld) m_ScriptWorld->End();
        OnRuntimeEnd(previousMode);

        m_ScriptWorld.reset();
        m_NavigationQuery.reset();
        m_AudioWorld.reset();
        m_PhysicsWorld.reset();

        m_PendingRuntimeActorCreations.clear();
        m_PendingRuntimeActorDestructions.clear();
        m_PhysicsContactEvents.clear();
        m_RuntimeMode = RuntimeMode::None;
    }

    void Scene::HandleRuntimeInput(const Input::Input& input, float deltaTime)
    {
        if (!IsRuntimeActive()) return;

        switch (m_RuntimeMode)
        {
            case RuntimeMode::Simulate:
                HandleSimulateInput(input, deltaTime);
                break;

            case RuntimeMode::Play:
                HandlePlayInput(input, deltaTime);
                break;

            case RuntimeMode::None:
            default:
                break;
        }
    }

    void Scene::Update(float deltaTime)
    {
        if (!IsRuntimeActive()) return;
        UpdateRuntime(deltaTime);
    }

#pragma region Actor Runtime API

    Core::UUID Scene::RequestRuntimeActorCreate(const std::string &name)
    {
        if (!IsRuntimeActive()) return {};
        Core::UUID actorID{};

        do
        {
            actorID = Core::UUIDGenerator::New();
        }
        while (!actorID.IsValid() || FindActorByID(actorID) || std::any_of(
            m_PendingRuntimeActorCreations.begin(),
            m_PendingRuntimeActorCreations.end(),
            [actorID](const RuntimeActorCreationRequest& request)
            {
                return request.ActorID == actorID;
            }));

        RuntimeActorCreationRequest request{};
        request.ActorID = actorID;
        request.Name = name.empty() ? "Actor" : name;

        m_PendingRuntimeActorCreations.push_back(std::move(request));
        return actorID;
    }

    Core::UUID Scene::RequestRuntimeActorDuplicate(const Core::UUID sourceActorID)
    {
        if (!IsRuntimeActive() || !sourceActorID.IsValid()) return {};
        const Actor* source = FindActorByID(sourceActorID);
        if (!source || source->HasComponent<NavigationBoundsComponent>()) return {};

        Core::UUID duplicateID{};

        do
        {
            duplicateID = Core::UUIDGenerator::New();
        }
        while (!duplicateID.IsValid() || FindActorByID(duplicateID) || std::any_of(
            m_PendingRuntimeActorCreations.begin(),
            m_PendingRuntimeActorCreations.end(),
            [duplicateID](const RuntimeActorCreationRequest& request)
            {
                return request.ActorID == duplicateID;
            })
        );

        RuntimeActorCreationRequest request{};
        request.ActorID = duplicateID;
        request.SourceActorID = sourceActorID;

        m_PendingRuntimeActorCreations.push_back(std::move(request));
        return duplicateID;
    }

    bool Scene::RequestRuntimeActorDestroy(const Core::UUID actorID)
    {
        if (!IsRuntimeActive() || !actorID.IsValid()) return false;

        // An Actor reference can represent a creation that has
        // been accepted but not materialized yet.
        if (!FindActorByID(actorID))
        {
            const auto pendingCreation =
                std::find_if(
                    m_PendingRuntimeActorCreations.begin(),
                    m_PendingRuntimeActorCreations.end(),
                    [actorID](const RuntimeActorCreationRequest& request)
                    {
                        return request.ActorID == actorID;
                    });

            if (pendingCreation == m_PendingRuntimeActorCreations.end()) return false;

            m_PendingRuntimeActorCreations.erase(pendingCreation);
            return true;
        }

        const auto iterator = std::find(
            m_PendingRuntimeActorDestructions.begin(),
            m_PendingRuntimeActorDestructions.end(),
            actorID);

        if (iterator != m_PendingRuntimeActorDestructions.end())
        {
            return true;
        }

        m_PendingRuntimeActorDestructions.push_back(actorID);
        return true;
    }

#pragma endregion

#pragma region Physics Runtime API

    bool Scene::ApplyPhysicsImpulse(Core::UUID actorID, const glm::vec3 &impulse)
    {
        if (!m_PhysicsWorld || !IsRuntimeActive()) return false;

        const entt::entity entity = FindEntityByID(actorID);
        if (entity == entt::null) return false;

        return m_PhysicsWorld->ApplyImpulse(entity, impulse);
    }

    bool Scene::SetPhysicsLinearVelocity(Core::UUID actorID, const glm::vec3 &velocity)
    {
        if (!m_PhysicsWorld || !IsRuntimeActive()) return false;

        const entt::entity entity = FindEntityByID(actorID);
        if (entity == entt::null) return false;

        return m_PhysicsWorld->SetLinearVelocity(entity, velocity);
    }

#pragma endregion

#pragma region Audio Runtime API

    bool Scene::PlayAudioSource(const Core::UUID actorID)
    {
        if (!m_AudioWorld || !IsRuntimeActive()) return false;

        const entt::entity entity = FindEntityByID(actorID);
        if (entity == entt::null) return false;

        return m_AudioWorld->PlaySource(entity);
    }

    bool Scene::StopAudioSource(const Core::UUID actorID)
    {
        if (!m_AudioWorld || !IsRuntimeActive()) return false;

        const entt::entity entity = FindEntityByID(actorID);
        if (entity == entt::null) return false;

        return m_AudioWorld->StopSource(entity);
    }

    bool Scene::PauseAudioSource(const Core::UUID actorID)
    {
        if (!m_AudioWorld || !IsRuntimeActive()) return false;

        const entt::entity entity = FindEntityByID(actorID);
        if (entity == entt::null) return false;

        return m_AudioWorld->PauseSource(entity);
    }

    bool Scene::ResumeAudioSource(const Core::UUID actorID)
    {
        if (!m_AudioWorld || !IsRuntimeActive()) return false;

        const entt::entity entity = FindEntityByID(actorID);
        if (entity == entt::null) return false;

        return m_AudioWorld->ResumeSource(entity);
    }

    bool Scene::SeekAudioSource(const Core::UUID actorID, const float seconds)
    {
        if (!m_AudioWorld || !IsRuntimeActive()) return false;

        const entt::entity entity = FindEntityByID(actorID);
        if (entity == entt::null) return false;

        return m_AudioWorld->SeekSource(entity, seconds);
    }

    Audio::AudioPlaybackState Scene::GetAudioSourcePlaybackState(const Core::UUID actorID) const
    {
        if (!m_AudioWorld || !IsRuntimeActive())
            return Audio::AudioPlaybackState::Unavailable;

        const entt::entity entity = FindEntityByID(actorID);
        if (entity == entt::null)
            return Audio::AudioPlaybackState::Unavailable;

        return m_AudioWorld->GetSourcePlaybackState(entity);
    }

#pragma endregion

    Actor* Scene::FindActorByID(Core::UUID id)
    {
        for (auto& actor : m_Actors)
        {
            if (actor.GetID() == id) return &actor;
        }
        return nullptr;
    }

    const Actor* Scene::FindActorByID(Core::UUID id) const
    {
        for (const auto& actor : m_Actors)
        {
            if (actor.GetID() == id) return &actor;
        }
        return nullptr;
    }

    entt::entity Scene::FindEntityByID(Core::UUID id) const
    {
        auto view = m_Registry.view<const ActorIdentityComponent>();
        for (const entt::entity entity : view)
        {
            const auto& identity = m_Registry.get<ActorIdentityComponent>(entity);
            if (identity.ID == id) return entity;
        }

        return entt::null;
    }

    Actor* Scene::FindPrimaryCameraActor()
    {
        for (auto& actor : m_Actors)
        {
            const CameraComponent* camera = actor.TryGetComponent<CameraComponent>();
            if (camera && camera->Primary) return &actor;
        }
        return nullptr;
    }

    const Actor* Scene::FindPrimaryCameraActor() const
    {
        for (const auto& actor : m_Actors)
        {
            const CameraComponent* camera = actor.TryGetComponent<CameraComponent>();
            if (camera && camera->Primary) return &actor;
        }
        return nullptr;
    }

    const Actor* Scene::FindPrimaryAudioListenerActor() const
    {
        for (const Actor& actor : m_Actors)
        {
            const AudioListenerComponent* listener = actor.TryGetComponent<AudioListenerComponent>();
            if (listener && listener->Primary) return &actor;
        }
        return nullptr;
    }

    Navigation::NavigationPathResult Scene::FindNavigationPath(const glm::vec3 &start, const glm::vec3 &goal, const glm::vec3 &searchHalfExtents)
    {
        if (!IsRuntimeActive() || !m_NavigationQuery)
            return {Navigation::NavigationPathStatus::Unavailable, {}};

        return m_NavigationQuery->FindPath(start, goal, searchHalfExtents);
    }

    Actor* Scene::FindPrimaryAudioListenerActor()
    {
        for (Actor& actor : m_Actors)
        {
            const AudioListenerComponent* listener = actor.TryGetComponent<AudioListenerComponent>();
            if (listener && listener->Primary) return &actor;
        }

        return nullptr;
    }

    const DirectionalLightComponent * Scene::FindActiveDirectionalLight() const
    {
        for (const Actor& actor : m_Actors)
        {
            const auto* light = actor.TryGetComponent<DirectionalLightComponent>();
            if (light && light->Enabled) return light;
        }
        return nullptr;
    }

    void Scene::OnRuntimeBegin(RuntimeMode mode)
    {
        switch (mode)
        {
            case RuntimeMode::Simulate:
                QUIET_CORE_INFO("Scene runtime begin: Simulate");
                OnSimulateBegin();
                break;

            case RuntimeMode::Play:
                QUIET_CORE_INFO("Scene runtime begin: Play");
                OnPlayBegin();
                break;

            case RuntimeMode::None:
            default:
                break;
        }
    }

    void Scene::OnRuntimeEnd(RuntimeMode mode)
    {
        switch (mode)
        {
            case RuntimeMode::Simulate:
                QUIET_CORE_INFO("Scene runtime end: Simulate");
                OnSimulateEnd();
                break;

            case RuntimeMode::Play:
                QUIET_CORE_INFO("Scene runtime end: Play");
                OnPlayEnd();
                break;

            case RuntimeMode::None:
            default:
                break;
        }
    }

    void Scene::OnSimulateBegin()
    {

    }

    void Scene::OnSimulateEnd()
    {

    }

    void Scene::OnPlayBegin()
    {

    }

    void Scene::OnPlayEnd()
    {

    }

    void Scene::HandleSimulateInput(const Input::Input &input, float deltaTime)
    {
        (void)input;
        (void)deltaTime;
    }

    void Scene::HandlePlayInput(const Input::Input& input, float deltaTime)
    {
        Actor* cameraActor = FindPrimaryCameraActor();
        if (!cameraActor) return;

        auto& transform = cameraActor->GetComponent<TransformComponent>().WorldTransform;
        CameraPilotState state = BuildPilotStateFromCameraTransform(transform);
        CameraController::UpdateFromInput(state, input, deltaTime);
        ApplyPilotStateToCameraTransform(state, transform);
    }

    void Scene::UpdateRuntime(float deltaTime)
    {
        auto view = m_Registry.view<TransformComponent, RotatorComponent>();

        for (const entt::entity entity : view)
        {
            const auto* rigidBody = m_Registry.try_get<RigidBodyComponent>(entity);
            if (rigidBody && rigidBody->MotionType != RigidBodyMotionType::Kinematic) continue;

            auto& transform = m_Registry.get<TransformComponent>(entity).WorldTransform;
            const auto& rotator = m_Registry.get<RotatorComponent>(entity);

            transform.RotationDegrees.z += rotator.RotationSpeedDegreesPerSecond * deltaTime;
        }

        if (m_ScriptWorld)
        {
            m_ScriptWorld->Update(deltaTime);
        }

        m_PhysicsContactEvents.clear();
        if (m_PhysicsWorld)
        {
            m_PhysicsWorld->Update(deltaTime, m_Registry);
            m_PhysicsContactEvents = m_PhysicsWorld->ConsumeContactEvents();
        }

        if (m_ScriptWorld)
        {
            m_ScriptWorld->DispatchPhysicsContactEvents();
        }

        FlushRuntimeActorCreations();
        FlushRuntimeActorDestructions();

        // Runtime mutations must be reflected in Physics before
        // newly-created Script instances can begin next frame.
        if (m_PhysicsWorld)
        {
            m_PhysicsWorld->SynchronizeBodies(m_Registry);
        }

        if (m_AudioWorld)
        {
            entt::entity audioListenerEntity = entt::null;
            if (const Actor* listener = FindPrimaryAudioListenerActor())
            {
                audioListenerEntity = FindEntityByID(listener->GetID());
            }
            m_AudioWorld->Update(m_Registry, audioListenerEntity, deltaTime);
        }
    }
}
