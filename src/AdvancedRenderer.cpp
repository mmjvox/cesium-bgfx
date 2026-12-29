#include "AdvancedRenderer.h"

#include <Cesium3DTilesSelection/TileContent.h>
#include <CesiumGltf/ExtensionModelExtStructuralMetadata.h>
#include <CesiumGltf/PropertyTableView.h>

#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
#include <type_traits>
#include <unordered_map>

namespace cesium_bgfx {

namespace {

using Clock = std::chrono::steady_clock;

constexpr uint8_t kSlotOverlay[4] = {4, 5, 7, 8};
constexpr uint8_t kSlotStyle = 14;
constexpr uint8_t kSlotClipMask = 15;

constexpr uint64_t kPointSampler = BGFX_SAMPLER_MIN_POINT | BGFX_SAMPLER_MAG_POINT | BGFX_SAMPLER_MIP_POINT |
                                   BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;

struct Column {
    std::string name;
    std::function<StyleValue(int64_t)> get;
};

template <typename V>
constexpr bool kIsGlmVec = false;
template <glm::length_t N, typename T, glm::qualifier Q>
constexpr bool kIsGlmVec<glm::vec<N, T, Q>> = (N >= 2 && N <= 4) && std::is_arithmetic_v<T>;

// One column per property of the primitive's property table that a style can read:
// numbers, booleans, strings and 2-4 component vectors.
std::vector<Column> buildColumns(const CesiumGltf::Model& model, int32_t tableIndex) {
    std::vector<Column> columns;
    const auto* pMeta = model.getExtension<CesiumGltf::ExtensionModelExtStructuralMetadata>();
    if (!pMeta || tableIndex < 0 || static_cast<size_t>(tableIndex) >= pMeta->propertyTables.size()) {
        return columns;
    }
    CesiumGltf::PropertyTableView view(model, pMeta->propertyTables[static_cast<size_t>(tableIndex)]);
    if (view.status() != CesiumGltf::PropertyTableViewStatus::Valid) {
        return columns;
    }
    view.forEachProperty([&](const std::string& name, auto&& pv) {
        using PV = std::decay_t<decltype(pv)>;
        if (pv.status() != CesiumGltf::PropertyTablePropertyViewStatus::Valid) {
            return;
        }
        if constexpr (requires(const PV& p) { p.get(int64_t{0}); }) {
            using Opt = decltype(std::declval<const PV&>().get(int64_t{0}));
            if constexpr (requires { typename Opt::value_type; }) {
                using V = typename Opt::value_type;
                if constexpr (std::is_same_v<V, bool>) {
                    columns.push_back({name, [pv](int64_t i) {
                                           const auto v = pv.get(i);
                                           return v ? StyleValue::boolean(*v) : StyleValue();
                                       }});
                } else if constexpr (std::is_arithmetic_v<V>) {
                    columns.push_back({name, [pv](int64_t i) {
                                           const auto v = pv.get(i);
                                           return v ? StyleValue::number(static_cast<double>(*v)) : StyleValue();
                                       }});
                } else if constexpr (std::is_same_v<V, std::string_view>) {
                    columns.push_back({name, [pv](int64_t i) {
                                           const auto v = pv.get(i);
                                           return v ? StyleValue::string(std::string(*v)) : StyleValue();
                                       }});
                } else if constexpr (kIsGlmVec<V>) {
                    columns.push_back({name, [pv](int64_t i) {
                                           const auto v = pv.get(i);
                                           if (!v) {
                                               return StyleValue();
                                           }
                                           if constexpr (V::length() == 2) {
                                               return StyleValue::vec2((*v)[0], (*v)[1]);
                                           } else if constexpr (V::length() == 3) {
                                               return StyleValue::vec3((*v)[0], (*v)[1], (*v)[2]);
                                           } else {
                                               return StyleValue::vec4((*v)[0], (*v)[1], (*v)[2], (*v)[3]);
                                           }
                                       }});
                }
            }
        }
    });
    return columns;
}

} // namespace

// Progress of evaluating a style over one primitive's features.
struct PrimitiveStyleState {
    uint64_t version = 0;
    std::vector<Column> columns;
    std::unordered_map<std::string, size_t> columnIndex;
    bool columnsBuilt = false;
    std::vector<StyleResult> cells; // cell 0 = no feature, then the features
    size_t done = 0;                // features evaluated
};

// ===========================================================================
// Lifecycle
// ===========================================================================

bool AdvancedRenderer::init(BgfxContext& context) {
    _context = &context;
    _pointProgram = context.loadProgram("vs_points", "fs_points");
    _pointEdlProgram = context.loadProgram("vs_points", "fs_points_edl");
    _edlProgram = context.loadProgram("vs_screen", "fs_edl");
    _dividerProgram = context.loadProgram("vs_screen", "fs_divider");
    if (!bgfx::isValid(_pointProgram)) {
        std::fprintf(stderr, "Warning: point cloud shaders failed to load; point clouds will not be drawn.\n");
    }

    static const char* const kOverlayNames[4] = {"s_texOverlay0", "s_texOverlay1", "s_texOverlay2", "s_texOverlay3"};
    for (int i = 0; i < 4; ++i) {
        _uOverlay[i] = bgfx::createUniform(kOverlayNames[i], bgfx::UniformType::Sampler);
    }
    _uOvTransform = bgfx::createUniform("u_ovTransform", bgfx::UniformType::Vec4, 4);
    _uOvParams0 = bgfx::createUniform("u_ovParams0", bgfx::UniformType::Vec4, 4);
    _uOvParams1 = bgfx::createUniform("u_ovParams1", bgfx::UniformType::Vec4, 4);
    _uSplitParams = bgfx::createUniform("u_splitParams", bgfx::UniformType::Vec4);
    _uStyleLut = bgfx::createUniform("s_styleLut", bgfx::UniformType::Sampler);
    _uStyleParams = bgfx::createUniform("u_styleParams", bgfx::UniformType::Vec4);
    _uClipPlanes = bgfx::createUniform("u_clipPlanes", bgfx::UniformType::Vec4, 8);
    _uClipParams = bgfx::createUniform("u_clipParams", bgfx::UniformType::Vec4);
    _uClipEdge = bgfx::createUniform("u_clipEdgeColor", bgfx::UniformType::Vec4);
    _uClipMaskU = bgfx::createUniform("u_clipMaskU", bgfx::UniformType::Vec4);
    _uClipMaskV = bgfx::createUniform("u_clipMaskV", bgfx::UniformType::Vec4);
    _uClipMask = bgfx::createUniform("s_clipMask", bgfx::UniformType::Sampler);
    _uPoint0 = bgfx::createUniform("u_pointParams0", bgfx::UniformType::Vec4);
    _uPoint1 = bgfx::createUniform("u_pointParams1", bgfx::UniformType::Vec4);
    _uPointSpacing = bgfx::createUniform("u_pointSpacing", bgfx::UniformType::Vec4);
    _uEdlColor = bgfx::createUniform("s_edlColor", bgfx::UniformType::Sampler);
    _uEdlDepth = bgfx::createUniform("s_edlDepth", bgfx::UniformType::Sampler);
    _uEdlParams = bgfx::createUniform("u_edlParams", bgfx::UniformType::Vec4);
    _uEdlParams2 = bgfx::createUniform("u_edlParams2", bgfx::UniformType::Vec4);
    _uDivider = bgfx::createUniform("u_dividerParams", bgfx::UniformType::Vec4);

    struct ScreenVertex {
        float x, y, z;
    };
    static const ScreenVertex kTriangle[3] = {{-1.0f, -1.0f, 0.0f}, {3.0f, -1.0f, 0.0f}, {-1.0f, 3.0f, 0.0f}};
    bgfx::VertexLayout layout;
    layout.begin().add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float).end();
    _screenTriangle = bgfx::createVertexBuffer(bgfx::copy(kTriangle, sizeof kTriangle), layout);

    // A 1x1 mask (never read: polygon clipping is off) so the sampler always has a texture.
    const uint8_t zero = 0;
    _maskTexture = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::R8, BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP,
                                         bgfx::copy(&zero, 1));
    _maskIsDummy = true;

    // Eye-dome lighting needs two colour attachments (colour + eye depth) and a depth buffer.
    const bgfx::Caps* caps = bgfx::getCaps();
    const uint32_t fbFlag = BGFX_CAPS_FORMAT_TEXTURE_FRAMEBUFFER;
    _edlSupported = caps->limits.maxFBAttachments >= 3 && (caps->formats[bgfx::TextureFormat::RGBA8] & fbFlag) &&
                    (caps->formats[bgfx::TextureFormat::R32F] & fbFlag) &&
                    (caps->formats[context.getDepthFormat()] & fbFlag) && bgfx::isValid(_edlProgram) &&
                    bgfx::isValid(_pointEdlProgram);

    _initialized = true;
    _haveConfig = false;
    rebuildStyle();
    return true;
}

void AdvancedRenderer::destroyTexture(bgfx::TextureHandle& h) {
    if (bgfx::isValid(h)) {
        bgfx::destroy(h);
        h = BGFX_INVALID_HANDLE;
    }
}

void AdvancedRenderer::destroyEdlTarget() {
    if (bgfx::isValid(_edlTarget)) {
        bgfx::destroy(_edlTarget); // also destroys its textures
        _edlTarget = BGFX_INVALID_HANDLE;
    }
    _edlWidth = _edlHeight = 0;
}

void AdvancedRenderer::shutdown() {
    if (!_initialized) {
        return;
    }
    destroyEdlTarget();
    destroyTexture(_defaultLut);
    destroyTexture(_maskTexture);
    if (bgfx::isValid(_screenTriangle)) {
        bgfx::destroy(_screenTriangle);
        _screenTriangle = BGFX_INVALID_HANDLE;
    }
    for (bgfx::UniformHandle* u :
         {&_uOverlay[0], &_uOverlay[1], &_uOverlay[2], &_uOverlay[3], &_uOvTransform, &_uOvParams0, &_uOvParams1,
          &_uSplitParams, &_uStyleLut, &_uStyleParams, &_uClipPlanes, &_uClipParams, &_uClipEdge, &_uClipMaskU,
          &_uClipMaskV, &_uClipMask, &_uPoint0, &_uPoint1, &_uPointSpacing, &_uEdlColor, &_uEdlDepth, &_uEdlParams,
          &_uEdlParams2, &_uDivider}) {
        if (bgfx::isValid(*u)) {
            bgfx::destroy(*u);
            *u = BGFX_INVALID_HANDLE;
        }
    }
    for (bgfx::ProgramHandle* p : {&_pointProgram, &_pointEdlProgram, &_edlProgram, &_dividerProgram}) {
        if (bgfx::isValid(*p)) {
            bgfx::destroy(*p);
            *p = BGFX_INVALID_HANDLE;
        }
    }
    _style.reset();
    _mask = ClippingMask{};
    _maskSource = ClippingPolygonCollection{};
    _initialized = false;
}

// ===========================================================================
// Configuration
// ===========================================================================

bgfx::TextureHandle AdvancedRenderer::makeLut(const std::vector<StyleResult>& cells, uint32_t* rows) {
    uint32_t r = 0;
    const std::vector<float> data = packStyleLookup(cells, _blendMode, _blendAmount, &r);
    if (rows) {
        *rows = r;
    }
    if (r > bgfx::getCaps()->limits.maxTextureSize) {
        return BGFX_INVALID_HANDLE;
    }
    return bgfx::createTexture2D(static_cast<uint16_t>(StyleLookupLayout::kWidth), static_cast<uint16_t>(r), false, 1,
                                 bgfx::TextureFormat::RGBA32F, kPointSampler,
                                 bgfx::copy(data.data(), static_cast<uint32_t>(data.size() * sizeof(float))));
}

void AdvancedRenderer::rebuildStyle() {
    _style.reset();
    if (!_config.style.json.empty()) {
        std::string error;
        if (auto parsed = Cesium3DTileStyle::fromJson(_config.style.json, &error)) {
            if (!parsed->empty()) {
                _style = std::make_shared<const Cesium3DTileStyle>(std::move(*parsed));
            }
        } else {
            std::fprintf(stderr, "Warning: the 3D Tiles style is ignored: %s\n", error.c_str());
        }
    }
    _styleJson = _config.style.json;
    _blendMode = _config.style.colorBlendMode;
    _blendAmount = _config.style.colorBlendAmount;
    ++_styleVersion;

    destroyTexture(_defaultLut);
    const std::vector<StyleResult> cells = evaluateStyleForFeatures(_style.get(), 0, {});
    _defaultLutTranslucent = _style && cells[0].show && cells[0].color[3] < 1.0f;
    _defaultLut = makeLut(cells, nullptr);
}

void AdvancedRenderer::rebuildMask() {
    _mask = ClippingMask{};
    _maskSource = _config.clipping.polygons;
    destroyTexture(_maskTexture);
    if (_maskSource.active()) {
        _mask = _maskSource.buildMask(1024);
    }
    if (_mask.valid()) {
        _maskTexture = bgfx::createTexture2D(static_cast<uint16_t>(_mask.width), static_cast<uint16_t>(_mask.height), false, 1,
                                             bgfx::TextureFormat::R8, BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP,
                                             bgfx::copy(_mask.texels.data(), static_cast<uint32_t>(_mask.texels.size())));
        _maskIsDummy = false;
    } else {
        const uint8_t zero = 0;
        _maskTexture = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::R8,
                                             BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP, bgfx::copy(&zero, 1));
        _maskIsDummy = true;
    }
}

void AdvancedRenderer::setConfig(const GlobeViewerConfig& config) {
    const bool first = !_haveConfig;
    const bool styleChanged = first || config.style != _config.style;
    const bool maskChanged = first || !(config.clipping.polygons == _maskSource);
    _config = config;
    _haveConfig = true;
    if (first || config.imagery.splitPosition != _lastConfigSplit) {
        _splitPosition = std::clamp(config.imagery.splitPosition, 0.0f, 1.0f);
        _lastConfigSplit = config.imagery.splitPosition;
    }
    if (_initialized) {
        if (styleChanged) {
            rebuildStyle();
        }
        if (maskChanged) {
            rebuildMask();
        }
    }
}

void AdvancedRenderer::setLayerAppearances(std::vector<ImageryLayerAppearance> appearances) {
    _appearances = std::move(appearances);
    if (_appearances.size() > 4) {
        _appearances.resize(4);
    }
}

// ===========================================================================
// Frame
// ===========================================================================

void AdvancedRenderer::ensureEdlTarget() {
    if (bgfx::isValid(_edlTarget) && _edlWidth == _frame.width && _edlHeight == _frame.height) {
        return;
    }
    destroyEdlTarget();
    const uint64_t rt = BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP | BGFX_SAMPLER_MIN_POINT |
                        BGFX_SAMPLER_MAG_POINT | BGFX_SAMPLER_MIP_POINT;
    const uint16_t w = static_cast<uint16_t>(_frame.width);
    const uint16_t h = static_cast<uint16_t>(_frame.height);
    bgfx::TextureHandle textures[3] = {
        bgfx::createTexture2D(w, h, false, 1, bgfx::TextureFormat::RGBA8, rt),
        bgfx::createTexture2D(w, h, false, 1, bgfx::TextureFormat::R32F, rt),
        bgfx::createTexture2D(w, h, false, 1, _context->getDepthFormat(), BGFX_TEXTURE_RT_WRITE_ONLY),
    };
    if (!bgfx::isValid(textures[0]) || !bgfx::isValid(textures[1]) || !bgfx::isValid(textures[2])) {
        for (bgfx::TextureHandle t : textures) {
            if (bgfx::isValid(t)) {
                bgfx::destroy(t);
            }
        }
        _edlSupported = false;
        return;
    }
    _edlTarget = bgfx::createFrameBuffer(3, textures, true);
    if (!bgfx::isValid(_edlTarget)) {
        _edlSupported = false;
        return;
    }
    _edlWidth = _frame.width;
    _edlHeight = _frame.height;
}

void AdvancedRenderer::beginFrame(const AdvancedFrame& frame) {
    _frame = frame;
    _pointsDrawn = false;

    // Clipping planes relative to the eye, in double precision.
    _planesRte.clear();
    if (_config.clipping.planes.active()) {
        _planesRte = _config.clipping.planes.toRelativeToEye(frame.eyeEcef);
    }
    if (_mask.valid()) {
        const glm::dvec3 offset = frame.eyeEcef - _mask.origin;
        _maskU = glm::vec4(glm::vec3(_mask.east / _mask.sizeEast),
                           static_cast<float>((glm::dot(_mask.east, offset) - _mask.minEast) / _mask.sizeEast));
        _maskV = glm::vec4(glm::vec3(_mask.north / _mask.sizeNorth),
                           static_cast<float>((glm::dot(_mask.north, offset) - _mask.minNorth) / _mask.sizeNorth));
    }

    // The divider is shown while a layer is split.
    _dividerVisible = false;
    if (_config.imagery.showSplitDivider) {
        for (const ImageryLayerAppearance& a : _appearances) {
            if (a.show && a.splitDirection != ImagerySplitDirection::None) {
                _dividerVisible = true;
            }
        }
    }

    _edlActive = _edlSupported && _config.pointCloud.eyeDomeLighting.enabled &&
                 _config.pointCloud.eyeDomeLighting.strength > 0.0f;
    if (_edlActive) {
        ensureEdlTarget();
        _edlActive = _edlSupported && bgfx::isValid(_edlTarget);
    }

    const uint16_t w = static_cast<uint16_t>(frame.width);
    const uint16_t h = static_cast<uint16_t>(frame.height);
    for (const bgfx::ViewId view : {kPointView, kEdlView}) {
        bgfx::setViewRect(view, 0, 0, w, h);
        bgfx::setViewTransform(view, glm::value_ptr(frame.view), glm::value_ptr(frame.proj));
    }
    bgfx::FrameBufferHandle none = outputFrameBuffer();
    bgfx::setViewFrameBuffer(kPointView, _edlActive ? _edlTarget : none);
    bgfx::setViewClear(kPointView, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0x00000000,
                       BgfxContext::clearDepthFor(_context->isReversedZ()), 0);
    if (_edlActive) {
        bgfx::touch(kPointView); // clear even when no point is drawn
    }
    const glm::mat4 identity(1.0f);
    bgfx::setViewRect(kDividerView, 0, 0, w, h);
    bgfx::setViewTransform(kDividerView, glm::value_ptr(identity), glm::value_ptr(identity));
}

void AdvancedRenderer::endFrame() {
    const bgfx::Caps* caps = bgfx::getCaps();
    const glm::vec4 params2(_frame.homogeneousDepth ? 1.0f : 0.0f, caps->originBottomLeft ? 0.0f : 1.0f, 0.0f, 0.0f);

    if (_edlActive && _pointsDrawn && bgfx::isValid(_edlProgram)) {
        const EyeDomeLightingSettings& edl = _config.pointCloud.eyeDomeLighting;
        const glm::vec4 params(edl.strength, std::max(edl.radius, 0.0f), 1.0f / static_cast<float>(_frame.width),
                               1.0f / static_cast<float>(_frame.height));
        bgfx::setVertexBuffer(0, _screenTriangle);
        bgfx::setTexture(0, _uEdlColor, bgfx::getTexture(_edlTarget, 0), kPointSampler);
        bgfx::setTexture(1, _uEdlDepth, bgfx::getTexture(_edlTarget, 1), kPointSampler);
        bgfx::setUniform(_uEdlParams, glm::value_ptr(params));
        bgfx::setUniform(_uEdlParams2, glm::value_ptr(params2));
        bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_WRITE_Z | _context->depthTestState() |
                       BGFX_STATE_MSAA);
        bgfx::submit(kEdlView, _edlProgram);
    }

    if (_dividerVisible && bgfx::isValid(_dividerProgram)) {
        const glm::vec4 divider(_splitPosition * static_cast<float>(_frame.width), 1.5f, 14.0f,
                                static_cast<float>(_frame.height));
        bgfx::setVertexBuffer(0, _screenTriangle);
        bgfx::setUniform(_uDivider, glm::value_ptr(divider));
        bgfx::setUniform(_uEdlParams2, glm::value_ptr(params2));
        bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_BLEND_ALPHA);
        bgfx::submit(kDividerView, _dividerProgram);
    }
}

bool AdvancedRenderer::onPointer(int event, double x, double /*y*/) {
    const double width = std::max<double>(_frame.windowWidth, 1.0);
    switch (event) {
        case 0: // down
            if (_dividerVisible && _config.imagery.dragSplitDivider && std::fabs(x - _splitPosition * width) <= 10.0) {
                _splitDragging = true;
                return true;
            }
            return false;
        case 1: // move
            if (_splitDragging) {
                _splitPosition = static_cast<float>(std::clamp(x / width, 0.0, 1.0));
                _splitDirty = true;
                return true;
            }
            return false;
        default: // up
            if (_splitDragging) {
                _splitDragging = false;
                return true;
            }
            return false;
    }
}

// ===========================================================================
// Style evaluation
// ===========================================================================

void AdvancedRenderer::updatePrimitiveStyle(const Cesium3DTilesSelection::Tile& tile, BgfxPrimitiveRenderResource& prim,
                                            double deadlineSeconds, bool& moreWork) {
    if (prim.featureCount <= 0 || (prim.styleLutVersion == _styleVersion && bgfx::isValid(prim.styleLut))) {
        return;
    }
    const auto now = [] { return std::chrono::duration<double>(Clock::now().time_since_epoch()).count(); };
    if (now() >= deadlineSeconds) {
        moreWork = true;
        return;
    }
    const auto* pContent = tile.getContent().getRenderContent();
    if (!pContent) {
        return;
    }

    if (!prim.styleState) {
        prim.styleState = std::make_shared<PrimitiveStyleState>();
    }
    PrimitiveStyleState& state = *prim.styleState;
    if (!state.columnsBuilt) {
        state.columns = buildColumns(pContent->getModel(), prim.picking.propertyTableIndex);
        for (size_t i = 0; i < state.columns.size(); ++i) {
            state.columnIndex[state.columns[i].name] = i;
        }
        state.columnsBuilt = true;
    }
    const size_t count = static_cast<size_t>(prim.featureCount);
    if (state.version != _styleVersion) {
        state.version = _styleVersion;
        state.cells.assign(count + 1, StyleResult{});
        state.done = 0;
        const StylePropertyLookup none = [](std::string_view) { return StyleValue(); };
        state.cells[0] = _style->evaluate(none);
    }

    int64_t current = 0;
    const StylePropertyLookup lookup = [&state, &current](std::string_view name) {
        const auto it = state.columnIndex.find(std::string(name));
        return it == state.columnIndex.end() ? StyleValue() : state.columns[it->second].get(current);
    };
    while (state.done < count) {
        current = static_cast<int64_t>(state.done);
        state.cells[state.done + 1] = _style->evaluate(lookup);
        ++state.done;
        if ((state.done & 255u) == 0 && now() >= deadlineSeconds) {
            moreWork = true;
            return;
        }
    }

    bool translucent = false;
    for (const StyleResult& c : state.cells) {
        translucent = translucent || (c.show && c.color[3] < 1.0f);
    }
    const bgfx::TextureHandle lut = makeLut(state.cells, nullptr);
    if (bgfx::isValid(lut)) {
        if (bgfx::isValid(prim.styleLut)) {
            bgfx::destroy(prim.styleLut);
        }
        prim.styleLut = lut;
        prim.styleLutVersion = _styleVersion;
        prim.styleTranslucent = translucent;
    }
    state.cells.clear();
    state.cells.shrink_to_fit();
}

bool AdvancedRenderer::updateStyles(const std::vector<Cesium3DTilesSelection::Tile::ConstPointer>& tiles,
                                    double budgetSeconds) {
    if (!_style) {
        return false;
    }
    const double deadline =
        std::chrono::duration<double>(Clock::now().time_since_epoch()).count() + std::max(budgetSeconds, 0.0);
    bool more = false;
    for (const auto& pTile : tiles) {
        if (!pTile) {
            continue;
        }
        const auto* pContent = pTile->getContent().getRenderContent();
        if (!pContent) {
            continue;
        }
        auto* pResources = static_cast<BgfxTileRenderResources*>(const_cast<void*>(pContent->getRenderResources()));
        if (!pResources) {
            continue;
        }
        for (BgfxPrimitiveRenderResource& prim : pResources->primitives) {
            updatePrimitiveStyle(*pTile, prim, deadline, more);
        }
    }
    return more;
}

bool AdvancedRenderer::styleTranslucent(const BgfxPrimitiveRenderResource& prim) const {
    if (!_style) {
        return false;
    }
    return prim.styleLutVersion == _styleVersion && bgfx::isValid(prim.styleLut) ? prim.styleTranslucent
                                                                                  : _defaultLutTranslucent;
}

// ===========================================================================
// Per-draw state
// ===========================================================================

namespace {

void bindStyle(bgfx::UniformHandle lutUniform, bgfx::UniformHandle paramsUniform, bool active, const BgfxPrimitiveRenderResource& prim,
               uint64_t version, bgfx::TextureHandle defaultLut, StyleColorBlendMode mode, float amount) {
    const bool own = active && prim.styleLutVersion == version && bgfx::isValid(prim.styleLut);
    const bgfx::TextureHandle lut = own ? prim.styleLut : defaultLut;
    const float cells = own ? static_cast<float>(prim.featureCount + 1) : 1.0f;
    const glm::vec4 params(active ? 1.0f : 0.0f, static_cast<float>(mode), amount, cells);
    bgfx::setTexture(kSlotStyle, lutUniform, lut);
    bgfx::setUniform(paramsUniform, glm::value_ptr(params));
}

} // namespace

void AdvancedRenderer::bindTileState(const BgfxTileRenderResources& resources, const BgfxPrimitiveRenderResource& prim,
                                     bool isModel, bgfx::TextureHandle whiteTexture) {
    // Imagery layers.
    glm::vec4 transform[4], params0[4], params1[4];
    for (size_t i = 0; i < 4; ++i) {
        const AttachedRasterOverlay& ov = resources.rasterOverlays[i];
        const bool shown = !isModel && i < _appearances.size() && _appearances[i].show && _appearances[i].alpha > 0.0f;
        const bool active = shown && ov.active && bgfx::isValid(ov.texture);
        const ImageryLayerAppearance a = i < _appearances.size() ? _appearances[i] : ImageryLayerAppearance{};
        transform[i] = glm::vec4(ov.translation, ov.scale);
        params0[i] = glm::vec4(a.alpha, a.brightness, a.contrast, a.hue);
        params1[i] = glm::vec4(a.saturation, a.gamma, static_cast<float>(a.splitDirection),
                               active ? 1.0f + static_cast<float>(ov.uvSet) : 0.0f);
        bgfx::setTexture(kSlotOverlay[i], _uOverlay[i], active ? ov.texture : whiteTexture);
    }
    bgfx::setUniform(_uOvTransform, transform, 4);
    bgfx::setUniform(_uOvParams0, params0, 4);
    bgfx::setUniform(_uOvParams1, params1, 4);
    const glm::vec4 split(_splitPosition, 0.0f, 0.0f, 0.0f);
    bgfx::setUniform(_uSplitParams, glm::value_ptr(split));

    bindStyle(_uStyleLut, _uStyleParams, !isModel && static_cast<bool>(_style), prim, _styleVersion, _defaultLut,
              _blendMode, _blendAmount);

    // Clipping.
    glm::vec4 planes[8] = {};
    size_t count = isModel ? 0 : std::min<size_t>(_planesRte.size(), 8);
    for (size_t i = 0; i < count; ++i) {
        planes[i] = _planesRte[i];
    }
    const ClippingPlaneCollection& pc = _config.clipping.planes;
    const float polygonMode = (!isModel && _mask.valid()) ? (_config.clipping.polygons.inverse ? 2.0f : 1.0f) : 0.0f;
    const glm::vec4 clipParams(static_cast<float>(count), pc.unionClippingRegions ? 1.0f : 0.0f, isModel ? 0.0f : pc.edgeWidth,
                               polygonMode);
    bgfx::setUniform(_uClipPlanes, planes, 8);
    bgfx::setUniform(_uClipParams, glm::value_ptr(clipParams));
    bgfx::setUniform(_uClipEdge, glm::value_ptr(pc.edgeColor));
    bgfx::setUniform(_uClipMaskU, glm::value_ptr(_maskU));
    bgfx::setUniform(_uClipMaskV, glm::value_ptr(_maskV));
    bgfx::setTexture(kSlotClipMask, _uClipMask, _maskTexture);
}

void AdvancedRenderer::bindPointState(const BgfxPrimitiveRenderResource& prim) {
    const PointCloudSettings& pc = _config.pointCloud;
    const double pixelsPerMeter = static_cast<double>(_frame.height) / (2.0 * std::tan(_frame.verticalFovRad * 0.5));
    const glm::vec4 p0(pc.pointSize, pc.attenuation ? 1.0f : 0.0f, pc.attenuationScale, pc.maximumPointSize);
    const glm::vec4 p1(pc.minimumPointSize, static_cast<float>(pixelsPerMeter), (pc.lighting && prim.hasNormals) ? 1.0f : 0.0f, 0.0f);
    const glm::vec4 spacing(prim.pointSpacing, 0.0f, 0.0f, 0.0f);
    bgfx::setUniform(_uPoint0, glm::value_ptr(p0));
    bgfx::setUniform(_uPoint1, glm::value_ptr(p1));
    bgfx::setUniform(_uPointSpacing, glm::value_ptr(spacing));

    bindStyle(_uStyleLut, _uStyleParams, static_cast<bool>(_style), prim, _styleVersion, _defaultLut, _blendMode,
              _blendAmount);

    glm::vec4 planes[8] = {};
    const size_t count = std::min<size_t>(_planesRte.size(), 8);
    for (size_t i = 0; i < count; ++i) {
        planes[i] = _planesRte[i];
    }
    const ClippingPlaneCollection& pl = _config.clipping.planes;
    const float polygonMode = _mask.valid() ? (_config.clipping.polygons.inverse ? 2.0f : 1.0f) : 0.0f;
    const glm::vec4 clipParams(static_cast<float>(count), pl.unionClippingRegions ? 1.0f : 0.0f, pl.edgeWidth, polygonMode);
    bgfx::setUniform(_uClipPlanes, planes, 8);
    bgfx::setUniform(_uClipParams, glm::value_ptr(clipParams));
    bgfx::setUniform(_uClipEdge, glm::value_ptr(pl.edgeColor));
    bgfx::setUniform(_uClipMaskU, glm::value_ptr(_maskU));
    bgfx::setUniform(_uClipMaskV, glm::value_ptr(_maskV));
    bgfx::setTexture(kSlotClipMask, _uClipMask, _maskTexture);
}

} // namespace cesium_bgfx
