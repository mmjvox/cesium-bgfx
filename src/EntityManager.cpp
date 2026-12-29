#include <cesium_bgfx/EntityManager.h>

#include <map>
#include <mutex>
#include <unordered_map>

namespace cesium_bgfx {

struct EntityManager::Impl {
    struct Record {
        std::shared_ptr<const Entity> entity;
        uint64_t revision = 0;
    };

    mutable std::mutex mutex;
    std::map<EntityId, Record> entities;
    std::map<std::string, bool> layers; // layer -> visible
    uint64_t version = 0;
    uint64_t nextEntity = 1;
    uint64_t nextLayer = 1;

    EntityId insert(Entity entity) {
        if (entity.id.empty()) {
            do {
                entity.id = "entity-" + std::to_string(nextEntity++);
            } while (entities.count(entity.id) != 0);
        }
        const EntityId id = entity.id;
        Record& record    = entities[id];
        record.entity     = std::make_shared<const Entity>(std::move(entity));
        record.revision   = ++version;
        return id;
    }
};

EntityManager::EntityManager() : _impl(std::make_unique<Impl>()) {}
EntityManager::~EntityManager() = default;

EntityId EntityManager::addEntity(Entity entity) {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    return _impl->insert(std::move(entity));
}

std::vector<EntityId> EntityManager::addEntities(std::vector<Entity> entities) {
    std::vector<EntityId> ids;
    ids.reserve(entities.size());
    std::lock_guard<std::mutex> lock(_impl->mutex);
    for (Entity& entity : entities) {
        ids.push_back(_impl->insert(std::move(entity)));
    }
    return ids;
}

bool EntityManager::removeEntity(const EntityId& id) {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->entities.erase(id) == 0) {
        return false;
    }
    ++_impl->version;
    return true;
}

void EntityManager::clearEntities() {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->entities.clear();
    _impl->layers.clear();
    ++_impl->version;
}

bool EntityManager::updateEntity(const EntityId& id, const std::function<void(Entity&)>& edit) {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    auto it = _impl->entities.find(id);
    if (it == _impl->entities.end()) {
        return false;
    }
    Entity copy = *it->second.entity;
    edit(copy);
    copy.id             = id; // the id is the key
    it->second.entity   = std::make_shared<const Entity>(std::move(copy));
    it->second.revision = ++_impl->version;
    return true;
}

bool EntityManager::setEntityVisible(const EntityId& id, bool visible) {
    return updateEntity(id, [&](Entity& e) { e.show = visible; });
}

bool EntityManager::contains(const EntityId& id) const {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    return _impl->entities.count(id) != 0;
}

std::shared_ptr<const Entity> EntityManager::findEntity(const EntityId& id) const {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    const auto it = _impl->entities.find(id);
    return it == _impl->entities.end() ? nullptr : it->second.entity;
}

std::optional<Entity> EntityManager::getEntity(const EntityId& id) const {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    auto it = _impl->entities.find(id);
    if (it == _impl->entities.end()) {
        return std::nullopt;
    }
    return *it->second.entity;
}

std::vector<EntityId> EntityManager::entityIds() const {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    std::vector<EntityId> ids;
    ids.reserve(_impl->entities.size());
    for (const auto& [id, record] : _impl->entities) {
        ids.push_back(id);
    }
    return ids;
}

size_t EntityManager::size() const {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    return _impl->entities.size();
}

VectorSourceResult EntityManager::addVectorSource(const VectorSource& source) {
    VectorSourceResult result;
    VectorLoadResult loaded = source.text.empty()
                                  ? loadVectorFile(source.path, source.format, source.defaults)
                                  : loadVector(source.format == VectorFormat::Auto
                                                   ? detectVectorFormat(source.path, source.text)
                                                   : source.format,
                                               source.text, source.defaults);
    result.errors   = std::move(loaded.errors);
    result.warnings = std::move(loaded.warnings);
    result.clock    = loaded.clock;

    std::lock_guard<std::mutex> lock(_impl->mutex);
    std::string layer = source.layerId;
    if (layer.empty()) {
        do {
            layer = "layer-" + std::to_string(_impl->nextLayer++);
        } while (_impl->layers.count(layer) != 0);
    }
    result.layerId = layer;
    if (!result.errors.empty() && loaded.entities.empty()) {
        return result;
    }
    // Replace an existing layer of that name.
    for (auto it = _impl->entities.begin(); it != _impl->entities.end();) {
        it = it->second.entity->layer == layer ? _impl->entities.erase(it) : std::next(it);
    }
    _impl->layers[layer] = true;
    for (Entity& entity : loaded.entities) {
        entity.layer = layer;
        // Ids are made unique per layer so that two files can be loaded together.
        entity.id = entity.id.empty() ? std::string() : layer + "/" + entity.id;
        if (!entity.parent.empty()) {
            entity.parent = layer + "/" + entity.parent;
        }
        _impl->insert(std::move(entity));
        ++result.entityCount;
    }
    ++_impl->version;
    return result;
}

size_t EntityManager::removeVectorSource(const std::string& layerId) {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    size_t removed = 0;
    for (auto it = _impl->entities.begin(); it != _impl->entities.end();) {
        if (it->second.entity->layer == layerId) {
            it = _impl->entities.erase(it);
            ++removed;
        } else {
            ++it;
        }
    }
    const bool hadLayer = _impl->layers.erase(layerId) != 0;
    if (removed != 0 || hadLayer) {
        ++_impl->version;
    }
    return removed;
}

bool EntityManager::setVectorSourceVisible(const std::string& layerId, bool visible) {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    auto it = _impl->layers.find(layerId);
    if (it == _impl->layers.end()) {
        return false;
    }
    if (it->second != visible) {
        it->second = visible;
        ++_impl->version;
    }
    return true;
}

bool EntityManager::isVectorSourceVisible(const std::string& layerId) const {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    auto it = _impl->layers.find(layerId);
    return it == _impl->layers.end() || it->second;
}

size_t EntityManager::updateVectorSource(const std::string& layerId, const std::function<void(Entity&)>& edit) {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    size_t count = 0;
    for (auto& [id, record] : _impl->entities) {
        if (record.entity->layer != layerId) {
            continue;
        }
        Entity copy = *record.entity;
        edit(copy);
        copy.id         = id;
        copy.layer      = layerId;
        record.entity   = std::make_shared<const Entity>(std::move(copy));
        record.revision = ++_impl->version;
        ++count;
    }
    return count;
}

std::vector<std::string> EntityManager::vectorSources() const {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    std::vector<std::string> names;
    for (const auto& [name, visible] : _impl->layers) {
        names.push_back(name);
    }
    return names;
}

uint64_t EntityManager::version() const {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    return _impl->version;
}

std::vector<EntityManager::Item> EntityManager::snapshot() const {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    std::vector<Item> items;
    items.reserve(_impl->entities.size());
    for (const auto& [id, record] : _impl->entities) {
        bool layerVisible = true;
        if (!record.entity->layer.empty()) {
            auto it = _impl->layers.find(record.entity->layer);
            layerVisible = it == _impl->layers.end() || it->second;
        }
        items.push_back({id, record.entity, record.revision, record.entity->show && layerVisible});
    }
    return items;
}

} // namespace cesium_bgfx
