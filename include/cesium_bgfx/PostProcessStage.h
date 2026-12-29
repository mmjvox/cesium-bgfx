#pragma once

#include <cesium_bgfx/Export.h>

#include <bgfx/bgfx.h>
#include <glm/vec4.hpp>

#include <array>
#include <memory>
#include <mutex>
#include <string>

namespace cesium_bgfx {

// A custom full-screen pass of the post-processing chain (see
// PostProcessSettings), run on the tone-mapped image before FXAA: night vision,
// thermal / infrared, edge detection, or your own.
//
// The stage's fragment shader (a compiled bgfx shader named fs_<name>, in the
// shader directory, built with `vs_post` as its vertex shader) includes
// "post.sh" and reads:
//   s_ppColor       the image so far (display colour)
//   s_ppAux         eye depth in metres (0 = nothing drawn), if usesDepth()
//   u_ppUser[0..3]  the four vec4 parameters set here
//   u_ppTime        x seconds, y width, z height (pixels)
// Stages run in the order they were added, on the render thread; they can be
// changed from any thread.
class CESIUM_BGFX_API PostProcessStage {
public:
    // `fragmentShader` is the shader's name without "fs_" and ".bin".
    PostProcessStage(std::string name, std::string fragmentShader);
    ~PostProcessStage();

    PostProcessStage(const PostProcessStage&) = delete;
    PostProcessStage& operator=(const PostProcessStage&) = delete;

    // Built-in stages.
    // Green amplified night vision: parameter 0 = (gain, grain, vignette).
    static std::shared_ptr<PostProcessStage> nightVision();
    // False-colour heat map of the luminance: parameter 0.x = contrast.
    static std::shared_ptr<PostProcessStage> thermal();
    // Sobel + depth edges: parameter 0 = (strength, threshold, scene mix),
    // parameter 1.rgb = edge colour.
    static std::shared_ptr<PostProcessStage> edgeDetection();

    const std::string& name() const noexcept { return _name; }
    const std::string& fragmentShader() const noexcept { return _fragmentShader; }

    void setEnabled(bool enabled);
    bool enabled() const;

    // Whether the pass reads the eye-depth buffer (s_ppAux). Costs a depth pre-pass.
    void setUsesDepth(bool usesDepth);
    bool usesDepth() const;

    void setParameter(size_t index, const glm::vec4& value); // index 0-3
    glm::vec4 parameter(size_t index) const;

    // Draw with a program of your own instead of loading fs_<name> (not owned).
    void setProgram(bgfx::ProgramHandle program);
    bgfx::ProgramHandle program() const;

private:
    std::string _name;
    std::string _fragmentShader;
    mutable std::mutex _mutex;
    bool _enabled = true;
    bool _usesDepth = false;
    std::array<glm::vec4, 4> _parameters{};
    bgfx::ProgramHandle _program = BGFX_INVALID_HANDLE;
};

} // namespace cesium_bgfx
