// Static audit of the shader sources for the constraints the different bgfx backends impose
// (no GPU needed). For every shader program the library loads (vs / fs pair named in
// loadProgram() calls) it resolves the #includes and checks that
//   * texture sampler slots are below 16 (D3D11 / Metal / GLES 3 / bgfx limit),
//   * no two different samplers share a slot within one program (bgfx binds one texture per
//     stage across the vertex and fragment shader: a later setTexture() silently replaces an
//     earlier one),
//   * one sampler name is not declared with two slots,
//   * vertex shaders only sample with texture2DLod (implicit derivatives do not exist there,
//     and D3D / Metal reject the plain form),
//   * the uniform vec4 budget stays within what GLES 3.0 guarantees (224 fragment / 256 vertex),
//   * no top-level `const` globals (HLSL makes them never-uploaded constant-buffer entries that read 0).
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {
int failures = 0;
void fail(const std::string& msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg.c_str());
    ++failures;
}

std::string readFile(const fs::path& p) {
    std::ifstream in(p);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

std::string stripComments(std::string s) {
    s = std::regex_replace(s, std::regex(R"(/\*[\s\S]*?\*/)"), " ");
    s = std::regex_replace(s, std::regex(R"(//[^\n]*)"), " ");
    return s;
}

// The source with local #include "x.sh" expanded (once per file).
void expand(const fs::path& dir, const std::string& file, std::set<std::string>& seen, std::string& out) {
    if (!seen.insert(file).second) {
        return;
    }
    const std::string text = stripComments(readFile(dir / file));
    static const std::regex include(R"(#\s*include\s*\"([^\"]+)\")");
    std::sregex_iterator it(text.begin(), text.end(), include), end;
    for (; it != end; ++it) {
        expand(dir, (*it)[1], seen, out);
    }
    out += text;
}

struct Stage {
    std::map<std::string, int> samplers; // name -> slot
    int uniformVec4 = 0;
    bool plainTextureInVertex = false;
};

Stage analyse(const fs::path& dir, const std::string& base, bool vertex) {
    std::set<std::string> seen;
    std::string src;
    expand(dir, base + ".sc", seen, src);
    Stage st;
    static const std::regex sampler(R"(SAMPLER(?:2D|3D|CUBE|2DARRAY|2DSHADOW)\s*\(\s*(\w+)\s*,\s*(\d+)\s*\))");
    for (std::sregex_iterator it(src.begin(), src.end(), sampler), e; it != e; ++it) {
        const std::string name = (*it)[1];
        const int slot = std::stoi((*it)[2]);
        const auto prev = st.samplers.find(name);
        if (prev != st.samplers.end() && prev->second != slot) {
            fail(base + ": sampler " + name + " declared with slots " + std::to_string(prev->second) + " and " + std::to_string(slot));
        }
        st.samplers[name] = slot;
    }
    static const std::regex uniform(R"(uniform\s+(?:highp\s+|mediump\s+)?(vec4|mat4|mat3|vec3|vec2|float)\s+\w+\s*(?:\[\s*(\d+)\s*\])?\s*;)");
    for (std::sregex_iterator it(src.begin(), src.end(), uniform), e; it != e; ++it) {
        const std::string type = (*it)[1];
        const int count = (*it)[2].matched ? std::stoi((*it)[2]) : 1;
        const int regs = type == "mat4" ? 4 : (type == "mat3" ? 3 : 1);
        st.uniformVec4 += regs * count;
    }
    if (vertex) {
        static const std::regex plain(R"(\btexture2D\s*\()");
        st.plainTextureInVertex = std::regex_search(src, plain);
    }
    return st;
}
} // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: shader-audit-test <shader dir> <src dir>\n");
        return 2;
    }
    const fs::path shaderDir = argv[1], srcDir = argv[2];

    std::set<std::pair<std::string, std::string>> programs;
    static const std::regex load(R"re(loadProgram\(\s*"(\w+)"\s*,\s*"(\w+)"\s*\))re");
    for (const auto& entry : fs::directory_iterator(srcDir)) {
        if (entry.path().extension() != ".cpp") continue;
        const std::string text = readFile(entry.path());
        for (std::sregex_iterator it(text.begin(), text.end(), load), e; it != e; ++it) {
            programs.insert({(*it)[1], (*it)[2]});
        }
    }
    if (programs.size() < 10) {
        fail("found only " + std::to_string(programs.size()) + " shader programs in the sources");
    }
    for (auto [vs, fsName] : programs) {
        // fs_points_edl is fs_points compiled with POINTS_EDL=1 (see CMakeLists.txt).
        if (fsName.size() > 4 && fsName.ends_with("_edl") && !fs::exists(shaderDir / (fsName + ".sc"))) {
            fsName = fsName.substr(0, fsName.size() - 4);
        }
        if (!fs::exists(shaderDir / (vs + ".sc")) || !fs::exists(shaderDir / (fsName + ".sc"))) {
            fail("program " + vs + " / " + fsName + ": shader source missing");
            continue;
        }
        const Stage v = analyse(shaderDir, vs, true), f = analyse(shaderDir, fsName, false);
        std::map<int, std::string> bySlot;
        for (const Stage* st : {&v, &f}) {
            for (const auto& [name, slot] : st->samplers) {
                if (slot < 0 || slot >= 16) {
                    fail(vs + "/" + fsName + ": sampler " + name + " uses slot " + std::to_string(slot) + " (limit 16)");
                }
                const auto it = bySlot.find(slot);
                if (it != bySlot.end() && it->second != name) {
                    fail(vs + "/" + fsName + ": samplers " + it->second + " and " + name + " share slot " + std::to_string(slot));
                }
                bySlot[slot] = name;
            }
        }
        if (v.plainTextureInVertex) {
            fail(vs + ": the vertex shader samples with texture2D (use texture2DLod)");
        }
        if (v.uniformVec4 > 256) fail(vs + ": " + std::to_string(v.uniformVec4) + " uniform vec4 in the vertex shader (limit 256)");
        if (f.uniformVec4 > 224) fail(fsName + ": " + std::to_string(f.uniformVec4) + " uniform vec4 in the fragment shader (limit 224)");
        std::printf("%-14s %-16s samplers %zu, uniform vec4 %d / %d\n", vs.c_str(), fsName.c_str(), bySlot.size(), v.uniformVec4, f.uniformVec4);
    }
    // A global const reads 0 on Direct3D: use #define. (Locals are indented; globals start in column 0.)
    for (const auto& entry : fs::directory_iterator(shaderDir)) {
        const std::string ext = entry.path().extension().string();
        if (ext != ".sc" && ext != ".sh") continue;
        const std::string text = readFile(entry.path());
        static const std::regex globalConst(R"re((^|\n)const\s+(float|int|uint|vec[234]|mat[234])\s+\w+)re");
        if (std::regex_search(text, globalConst)) {
            fail(entry.path().filename().string() + ": top-level const (a constant-buffer entry reading 0 on Direct3D); use #define");
        }
    }
    std::printf(failures ? "shader_audit: FAILED\n" : "shader_audit: ok (%zu programs)\n", programs.size());
    return failures ? 1 : 0;
}
