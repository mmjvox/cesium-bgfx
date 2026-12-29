#pragma once

// GPU spatial analysis: the viewshed depth cube (six faces side by side in one
// R32F target holding the distance to the observer) and the uniforms of the
// terrain shading modes read by shaders/analysis.sh. Render thread only. Private.

#include <cesium_bgfx/BgfxContext.h>
#include <cesium_bgfx/SpatialAnalysis.h>

#include <bgfx/bgfx.h>
#include <glm/vec3.hpp>

#include <optional>

namespace cesium_bgfx {

class AnalysisRenderer {
public:
    // One view that clears the cube, then one per face. Ordered before the scene.
    static constexpr bgfx::ViewId kClearView = 65;
    static constexpr bgfx::ViewId kFirstFaceView = 66;
    static bgfx::ViewId faceView(uint32_t i) noexcept { return static_cast<bgfx::ViewId>(kFirstFaceView + i); }

    bool init(BgfxContext& context);
    void shutdown();

    void setTerrain(const TerrainAnalysisSettings& terrain) { _terrain = terrain; }
    void setViewshed(const ViewshedSettings& viewshed) { _viewshed = viewshed; }
    const TerrainAnalysisSettings& terrain() const noexcept { return _terrain; }
    const ViewshedSettings& viewshed() const noexcept { return _viewshed; }

    // `observerEcef`: the viewshed's observer with its height resolved (nothing = off).
    // Returns true if the viewshed is drawn this frame.
    bool beginFrame(const glm::dvec3& eyeEcef, const std::optional<glm::dvec3>& observerEcef);

    bool viewshedActive() const noexcept { return _viewshedActive; }
    bool terrainActive() const noexcept { return _terrain.mode != TerrainShadingMode::None || _terrain.contourIntervalMeters > 0.0; }
    bgfx::ProgramHandle casterProgram() const noexcept { return _program; }
    uint64_t casterState() const noexcept;
    // Per caster draw, after the transform and buffers are set.
    void bindCaster(uint32_t face) const;
    // Per receiving draw: terrain shading and viewshed uniforms and the cube.
    void bindReceiver(bgfx::TextureHandle whiteFallback, bool applies) const;

    size_t frameBufferCount() const noexcept { return bgfx::isValid(_fb) ? 1 : 0; }
    uint32_t faceResolution() const noexcept { return _resolution; }

    // Colour ramp stops used when the settings give none.
    static std::vector<ColorRampStop> defaultRamp(TerrainShadingMode mode);

private:
    void destroyTarget();

    BgfxContext* _context = nullptr;
    bool _initialized = false;
    bool _viewshedActive = false;
    bgfx::ProgramHandle _program = BGFX_INVALID_HANDLE;
    bgfx::FrameBufferHandle _fb = BGFX_INVALID_HANDLE;
    uint32_t _resolution = 0;

    bgfx::UniformHandle _sViewshed = BGFX_INVALID_HANDLE, _uMode = BGFX_INVALID_HANDLE, _uMisc = BGFX_INVALID_HANDLE,
                        _uEye = BGFX_INVALID_HANDLE, _uContour = BGFX_INVALID_HANDLE, _uRamp = BGFX_INVALID_HANDLE,
                        _uVsParams = BGFX_INVALID_HANDLE, _uVsObs = BGFX_INVALID_HANDLE, _uVsBias = BGFX_INVALID_HANDLE,
                        _uVsAxes = BGFX_INVALID_HANDLE, _uVsVisible = BGFX_INVALID_HANDLE,
                        _uVsOccluded = BGFX_INVALID_HANDLE, _uCasterRows = BGFX_INVALID_HANDLE,
                        _uCasterParams = BGFX_INVALID_HANDLE;

    TerrainAnalysisSettings _terrain{};
    ViewshedSettings _viewshed{};
    glm::dvec3 _eye{0.0};
    glm::vec3 _observerRte{0.0f};
    glm::vec3 _axes[3]{};
    double _cameraHeight = 0.0;
    double _radius = 6371000.0;
    float _near = 1.0f;
};

} // namespace cesium_bgfx
