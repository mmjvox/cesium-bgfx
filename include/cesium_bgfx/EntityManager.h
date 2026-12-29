#pragma once

#include <cesium_bgfx/Entity.h>
#include <cesium_bgfx/Export.h>
#include <cesium_bgfx/VectorLoaders.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace cesium_bgfx {

struct VectorSource {
    VectorFormat format = VectorFormat::Auto;
    std::string path; // read from disk, or
    std::string text; // ...given directly (used if non-empty)
    // Name of the layer the entities go to; empty = generated ("layer-N").
    // Adding a source with an existing layer name replaces that layer.
    std::string layerId;
    VectorStyleDefaults defaults;
    // GlobeViewer::addVectorSource: when the file carries a clock (CZML
    // "document" packet), set the viewer's clock from it and start animating.
    bool applyClock = true;
};

struct VectorSourceResult {
    std::string layerId;
    size_t entityCount = 0;
    // The clock the file asked for (CZML), whether or not it was applied.
    std::optional<ClockSettings> clock;
    std::vector<std::string> errors;
    std::vector<std::string> warnings;

    bool ok() const noexcept { return errors.empty(); }
};

// The set of entities to draw. Holds plain CPU-side data only and is safe to
// use from any thread at any time (also before GlobeViewer::initialize()); the
// viewer picks up changes at the start of its next frame and keeps the
// entities across graphics restarts.
class CESIUM_BGFX_API EntityManager {
public:
    EntityManager();
    ~EntityManager();
    EntityManager(const EntityManager&) = delete;
    EntityManager& operator=(const EntityManager&) = delete;

    // Adds an entity (assigning an id if empty) and returns its id. An entity
    // with the same id is replaced.
    EntityId addEntity(Entity entity);
    std::vector<EntityId> addEntities(std::vector<Entity> entities);
    bool removeEntity(const EntityId& id);
    void clearEntities();

    // Edits an entity in place (styling, position, ...). Returns false if it
    // does not exist. `edit` runs under the manager's lock: keep it short and
    // do not call back into the manager.
    bool updateEntity(const EntityId& id, const std::function<void(Entity&)>& edit);
    bool setEntityVisible(const EntityId& id, bool visible);

    bool contains(const EntityId& id) const;
    std::optional<Entity> getEntity(const EntityId& id) const;
    // The entity without copying it (entities are immutable once added), or
    // null. Cheap enough to call every frame.
    std::shared_ptr<const Entity> findEntity(const EntityId& id) const;
    std::vector<EntityId> entityIds() const;
    size_t size() const;

    // --- Vector sources: a file or text loaded into a layer of entities ----
    VectorSourceResult addVectorSource(const VectorSource& source);
    // Removes the layer's entities; returns how many.
    size_t removeVectorSource(const std::string& layerId);
    bool setVectorSourceVisible(const std::string& layerId, bool visible);
    bool isVectorSourceVisible(const std::string& layerId) const;
    // Applies `edit` to every entity of the layer (restyling a whole file).
    size_t updateVectorSource(const std::string& layerId, const std::function<void(Entity&)>& edit);
    std::vector<std::string> vectorSources() const;

    // Increases with every change.
    uint64_t version() const;

    // What the renderer reads: entities are immutable once published, so a
    // snapshot is cheap and never changes under the reader. `revision` changes
    // whenever that entity was replaced or edited.
    struct Item {
        EntityId id;
        std::shared_ptr<const Entity> entity;
        uint64_t revision = 0;
        bool visible = true; // entity.show && its layer is visible
    };
    std::vector<Item> snapshot() const;

private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
};

} // namespace cesium_bgfx
