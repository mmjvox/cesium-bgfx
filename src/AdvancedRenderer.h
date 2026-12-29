#pragma once

// Everything GlobeViewer draws beyond the basic PBR tiles: 3D Tiles styling (the
// per-feature lookup textures), clipping planes and polygons, the stack of
// imagery layers with their colour controls and split divider, and point
// clouds with size attenuation and eye-dome lighting. Private to the library.

#include <cesium_bgfx/BgfxContext.h>
#include <cesium_bgfx/BgfxPrepareRendererResources.h>
#include <cesium_bgfx/Cesium3DTileStyle.h>
#include <cesium_bgfx/GlobeViewerConfig.h>

#include <Cesium3DTilesSelection/Tile.h>

#include <bgfx/bgfx.h>
#include <glm/mat4x4.hpp>

#include <memory>
#include <vector>

namespace cesium_bgfx {

struct AdvancedFrame {
    glm::dvec3 eyeEcef{0.0};
    uint32_t width = 1;
    uint32_t height = 1;
    double verticalFovRad = 1.0;
    glm::mat4 view{1.0f};
    glm::mat4 proj{1.0f};
    bool homogeneousDepth = true;
    // Window size in the units of the mouse (for the divider's hit test).
    uint32_t windowWidth = 1;
};

class AdvancedRenderer {
public:
    // View ids after the main (0), blended (1) and entity (2) views.
    static constexpr bgfx::ViewId kPointView   = 3; // offscreen points for eye-dome lighting
    static constexpr bgfx::ViewId kEdlView     = 4; // the lit points, composited into the back buffer
    static constexpr bgfx::ViewId kDividerView = 64; // after every post-processing pass (PostProcess::kOverlayView)

    bool init(BgfxContext& context);
    void shutdown();
    bool valid() const noexcept { return _initialized; }

    // Takes the settings that matter here. Cheap when nothing changed.
    void setConfig(const GlobeViewerConfig& config);
    // Layer i's appearance (what the shader reads); sized like the created overlays.
    void setLayerAppearances(std::vector<ImageryLayerAppearance> appearances);

    void beginFrame(const AdvancedFrame& frame);
    // Draws the composite passes of the frame (eye-dome lighting, divider).
    void endFrame();

    // Re-evaluates the style for tiles whose lookup texture is stale, for at most
    // `budgetSeconds`. Returns true while more tiles are waiting.
    bool updateStyles(const std::vector<Cesium3DTilesSelection::Tile::ConstPointer>& tiles, double budgetSeconds);
    bool styleActive() const noexcept { return static_cast<bool>(_style); }
    // True if this primitive's style colours include a translucent one (draw it blended).
    bool styleTranslucent(const BgfxPrimitiveRenderResource& prim) const;

    // Per draw: imagery textures + layer controls, style lookup, clipping. Models are not
    // clipped, styled or draped (they set the neutral state).
    void bindTileState(const BgfxTileRenderResources& resources, const BgfxPrimitiveRenderResource& prim,
                       bool isModel, bgfx::TextureHandle whiteTexture);

    // Point clouds.
    bool edlActive() const noexcept { return _edlActive; }
    bgfx::ViewId pointView(bgfx::ViewId mainView) const noexcept { return _edlActive ? kPointView : mainView; }
    bgfx::ProgramHandle pointProgram() const noexcept { return _edlActive ? _pointEdlProgram : _pointProgram; }
    // Per point draw call (also binds the style and clipping state).
    void bindPointState(const BgfxPrimitiveRenderResource& prim);
    void notePointsDrawn() noexcept { _pointsDrawn = true; }

    // The split divider, which the user can drag. Window coordinates.
    float splitPosition() const noexcept { return _splitPosition; }
    bool splitDirty() noexcept { const bool d = _splitDirty; _splitDirty = false; return d; }
    bool dividerVisible() const noexcept { return _dividerVisible; }
    // Pointer hook for InputController.
    bool onPointer(int event, double x, double y);

private:
    struct FeatureColumns;
    void rebuildStyle();
    void rebuildMask();
    void ensureEdlTarget();
    void destroyEdlTarget();
    void destroyTexture(bgfx::TextureHandle& h);
    bgfx::TextureHandle makeLut(const std::vector<StyleResult>& cells, uint32_t* rows);
    void updatePrimitiveStyle(const Cesium3DTilesSelection::Tile& tile, BgfxPrimitiveRenderResource& prim,
                              double deadlineSeconds, bool& moreWork);

    BgfxContext* _context = nullptr;
    bool _initialized = false;
    GlobeViewerConfig _config{};
    bool _haveConfig = false;
    AdvancedFrame _frame{};

    // Programs and uniforms.
    bgfx::ProgramHandle _pointProgram = BGFX_INVALID_HANDLE;
    bgfx::ProgramHandle _pointEdlProgram = BGFX_INVALID_HANDLE;
    bgfx::ProgramHandle _edlProgram = BGFX_INVALID_HANDLE;
    bgfx::ProgramHandle _dividerProgram = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle _uOverlay[4]{BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE};
    bgfx::UniformHandle _uOvTransform = BGFX_INVALID_HANDLE, _uOvParams0 = BGFX_INVALID_HANDLE,
                        _uOvParams1 = BGFX_INVALID_HANDLE, _uSplitParams = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle _uStyleLut = BGFX_INVALID_HANDLE, _uStyleParams = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle _uClipPlanes = BGFX_INVALID_HANDLE, _uClipParams = BGFX_INVALID_HANDLE,
                        _uClipEdge = BGFX_INVALID_HANDLE, _uClipMaskU = BGFX_INVALID_HANDLE,
                        _uClipMaskV = BGFX_INVALID_HANDLE, _uClipMask = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle _uPoint0 = BGFX_INVALID_HANDLE, _uPoint1 = BGFX_INVALID_HANDLE,
                        _uPointSpacing = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle _uEdlColor = BGFX_INVALID_HANDLE, _uEdlDepth = BGFX_INVALID_HANDLE,
                        _uEdlParams = BGFX_INVALID_HANDLE, _uEdlParams2 = BGFX_INVALID_HANDLE,
                        _uDivider = BGFX_INVALID_HANDLE;
    bgfx::VertexBufferHandle _screenTriangle = BGFX_INVALID_HANDLE;

    // Style.
    std::shared_ptr<const Cesium3DTileStyle> _style;
    std::string _styleJson;
    StyleColorBlendMode _blendMode = StyleColorBlendMode::Highlight;
    float _blendAmount = 0.5f;
    uint64_t _styleVersion = 1;
    bgfx::TextureHandle _defaultLut = BGFX_INVALID_HANDLE; // one cell: the style of a feature-less primitive
    bool _defaultLutTranslucent = false;

    // Clipping.
    std::vector<glm::vec4> _planesRte;
    ClippingMask _mask;
    ClippingPolygonCollection _maskSource;
    bgfx::TextureHandle _maskTexture = BGFX_INVALID_HANDLE; // the polygons' mask (or a 1x1 dummy)
    bool _maskIsDummy = true;
    glm::vec4 _maskU{0.0f}, _maskV{0.0f};

    // Imagery.
    std::vector<ImageryLayerAppearance> _appearances;
    float _splitPosition = 0.5f;
    float _lastConfigSplit = 0.5f;
    bool _splitDirty = false;
    bool _splitDragging = false;
    bool _dividerVisible = false;

    // Points / EDL.
    bgfx::FrameBufferHandle _edlTarget = BGFX_INVALID_HANDLE;
    uint32_t _edlWidth = 0, _edlHeight = 0;
    bool _edlSupported = false;
    bool _edlActive = false;
    bool _pointsDrawn = false;
};

} // namespace cesium_bgfx
