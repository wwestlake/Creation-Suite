#include "creation/material/material_compiler.h"

#include <node_system/symbol_nodes.h>
#include <node_system/flow_nodes.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdlib>
#include <functional>
#include <sstream>
#include <unordered_map>

namespace ce::material {
namespace {
namespace ns = node_system;

const ns::Pin* Input(const ns::Node& node, const std::string& name)
{
    const auto it = std::find_if(node.Inputs().begin(), node.Inputs().end(), [&](const ns::Pin& pin) { return pin.name == name; });
    return it == node.Inputs().end() ? nullptr : &*it;
}

const ns::Connection* Incoming(const ns::Graph& graph, ns::NodeId nodeId, ns::PinId pinId)
{
    const auto it = std::find_if(graph.Connections().begin(), graph.Connections().end(),
                                 [&](const ns::Connection& c) { return c.toNode == nodeId && c.toPin == pinId; });
    return it == graph.Connections().end() ? nullptr : &*it;
}

// GLSL float literals require a decimal point or exponent -- "0f" is a
// compile error, "0.0f" isn't. std::ostringstream's default formatting
// drops the point for whole numbers (0 -> "0"), which this codegen path
// never actually exercised on a real GPU compile until the material's
// sharing bug (see EngineSceneSerializer::restoreScene) was fixed --
// before that, no scene entity ever picked up a compiled material graph's
// source, so this always-latent bug never got compiled by the driver.
std::string FormatGlslFloat(float number)
{
    std::ostringstream out;
    out << number;
    std::string text = out.str();
    if (text.find('.') == std::string::npos && text.find('e') == std::string::npos && text.find('E') == std::string::npos)
        text += ".0";
    return text + "f";
}

std::string FloatLiteral(const ns::PinDefaultValue& value, float fallback)
{
    if (const auto* number = std::get_if<float>(&value)) return FormatGlslFloat(*number);
    return FormatGlslFloat(fallback);
}

std::string ColorLiteral(const ns::PinDefaultValue& value)
{
    if (const auto* color = std::get_if<ns::Vec3Default>(&value)) {
        return "vec3(" + FormatGlslFloat(color->x) + ", " + FormatGlslFloat(color->y) + ", " + FormatGlslFloat(color->z) + ")";
    }
    return "vec3(1.0f)";
}

// Turns a user-facing name into a GLSL identifier fragment. GLSL reserves every identifier containing "__",
// and callers prepend a prefix ending in '_', so the result never contains a run of underscores and never
// starts or ends with one.
std::string Sanitize(const std::string& name)
{
    std::string out;
    for (const char c : name) {
        if (std::isalnum(static_cast<unsigned char>(c))) out += c;
        else if (!out.empty() && out.back() != '_') out += '_';
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    if (out.empty() || std::isdigit(static_cast<unsigned char>(out.front()))) out.insert(out.begin(), 'p');
    return out;
}

// Rotator (UE's canonical name) needs a helper -- GLSL has no local
// variable binding within a single expression, so inlining the rotation
// math would mean repeating the angle sub-expression four times. Emitted
// into declarations only when at least one Rotator node is actually used.
constexpr const char* kRotateUvFunction =
    "vec2 RotateUV(vec2 uv, float angle) {\n"
    "    vec2 c = uv - vec2(0.5f);\n"
    "    float s = sin(angle);\n"
    "    float co = cos(angle);\n"
    "    return vec2(c.x * co - c.y * s, c.x * s + c.y * co) + vec2(0.5f);\n"
    "}\n";

// Normal From Height: live surface-gradient bump mapping (Blinn 1978,
// "Simulation of Wrinkled Surfaces", generalized to unparametrized
// surfaces -- no baked texture, no tangent/bitangent basis needed).
// Builds a local basis from the screen-space derivatives of world
// position, projects the height signal's own screen-space derivatives
// onto it, and perturbs the surface's real normal by the result. Emitted
// only when a Normal From Height node is actually used.
constexpr const char* kNormalFromHeightFunction =
    "vec3 NormalFromHeight(vec3 N, vec3 worldPos, float height, float strength) {\n"
    "    vec3 dPdx = CeDdx(worldPos);\n"
    "    vec3 dPdy = CeDdy(worldPos);\n"
    "    float dHdx = CeDdx(height);\n"
    "    float dHdy = CeDdy(height);\n"
    "    vec3 r1 = cross(dPdy, N);\n"
    "    vec3 r2 = cross(N, dPdx);\n"
    "    float det = dot(dPdx, r1);\n"
    "    vec3 surfaceGrad = (r1 * dHdx + r2 * dHdy) / max(abs(det), 1e-6f);\n"
    "    return normalize(N - strength * surfaceGrad);\n"
    "}\n";

// Screen-space derivatives (Normal From Height, DDX, DDY). The vertex stage compiles the same material text (see
// material_host.vert) and has no derivatives, so there they are zero: a vertex shader that called dFdx would fail to
// compile and every mesh using the material would not be drawn at all.
// Exact sRGB transfer decode (IEC 61966-2-1) for colour images sampled with the Texture Sample's srgb option.
constexpr const char* kSrgbDecodeFunction =
    "vec3 CeSrgbToLinear(vec3 c) {\n"
    "    return mix(c / 12.92f, pow((c + 0.055f) / 1.055f, vec3(2.4f)), step(vec3(0.04045f), c));\n"
    "}\n";

// Tangent-space normal map to a world-space normal without a stored tangent: the cotangent frame comes from screen-space
// derivatives of the world position and the UV (Schuler, "Followup: Normal Mapping Without Precomputed Tangents"). `encoded` is
// the sampled colour (0..1); flipGreen is for maps authored with Y pointing down (DirectX convention). Fragment stage only: the
// vertex stage's derivatives are zero, so there it returns N unchanged.
constexpr const char* kNormalMapFunction =
    "vec3 NormalMapToWorld(vec3 encoded, vec3 N, vec3 worldPos, vec2 uv, float strength, float flipGreen) {\n"
    "    vec3 t = encoded * 2.0f - 1.0f;\n"
    "    t.y *= flipGreen;\n"
    "    t.xy *= strength;\n"
    "    vec3 dp1 = CeDdx(worldPos);\n"
    "    vec3 dp2 = CeDdy(worldPos);\n"
    "    vec2 duv1 = CeDdx(uv);\n"
    "    vec2 duv2 = CeDdy(uv);\n"
    "    vec3 dp2perp = cross(dp2, N);\n"
    "    vec3 dp1perp = cross(N, dp1);\n"
    "    vec3 T = dp2perp * duv1.x + dp1perp * duv2.x;\n"
    "    vec3 B = dp2perp * duv1.y + dp1perp * duv2.y;\n"
    "    float scale = max(dot(T, T), dot(B, B));\n"
    "    if (scale < 1e-20f) return N;\n"
    "    float invMax = inversesqrt(scale);\n"
    "    return normalize(mat3(T * invMax, B * invMax, N) * t);\n"
    "}\n";

constexpr const char* kDerivativeFunctions =
    "#ifdef CE_VERTEX_STAGE\n"
    "float CeDdx(float v) { return 0.0f; }\n"
    "float CeDdy(float v) { return 0.0f; }\n"
    "vec2 CeDdx(vec2 v) { return vec2(0.0f); }\n"
    "vec2 CeDdy(vec2 v) { return vec2(0.0f); }\n"
    "vec3 CeDdx(vec3 v) { return vec3(0.0f); }\n"
    "vec3 CeDdy(vec3 v) { return vec3(0.0f); }\n"
    "#else\n"
    "float CeDdx(float v) { return dFdx(v); }\n"
    "float CeDdy(float v) { return dFdy(v); }\n"
    "vec2 CeDdx(vec2 v) { return dFdx(v); }\n"
    "vec2 CeDdy(vec2 v) { return dFdy(v); }\n"
    "vec3 CeDdx(vec3 v) { return dFdx(v); }\n"
    "vec3 CeDdy(vec3 v) { return dFdy(v); }\n"
    "#endif\n";

// Layer sets and triplanar projection. The host interpolates per-vertex (id, weight) pairs into up to 16 per-mesh
// active layer slots (four vec4s), each mapped through uLayerPalette[slot] to up to 64 Texture2DArray slices (0..63).
// When uUseLayerPalette == 0 (legacy/default), slots map identically to layers 0..15 (keeping layers 0..7 bit-identical).
// Gradients are taken once per projection, outside any branch, so texture mip selection stays valid.
constexpr const char* kLayerPrologue =
    "#define CE_USES_VERTEX_LAYERS\n"
    "vec4 vertexLayerWeights0 = vec4(0.0f);\n"
    "vec4 vertexLayerWeights1 = vec4(0.0f);\n"
    "vec4 vertexLayerWeights2 = vec4(0.0f);\n"
    "vec4 vertexLayerWeights3 = vec4(0.0f);\n"
    "uniform int uUseLayerPalette;\n"
    "uniform int uLayerPalette[16];\n"
    // Derivatives exist only in the fragment stage; the vertex stage compiles the same text, so it samples mip 0.
    "#ifdef CE_VERTEX_STAGE\n"
    "vec2 LayerDx(vec2 v) { return vec2(0.0f); }\n"
    "vec2 LayerDy(vec2 v) { return vec2(0.0f); }\n"
    "#else\n"
    "vec2 LayerDx(vec2 v) { return dFdx(v); }\n"
    "vec2 LayerDy(vec2 v) { return dFdy(v); }\n"
    "#endif\n";

constexpr const char* kLayerSampleFunctions =
    "float ResolveLayerIndex(int slot) {\n"
    "    return float(uUseLayerPalette != 0 ? uLayerPalette[slot] : slot);\n"
    "}\n"
    "vec3 SampleLayerSetGrad(sampler2DArray layerSet, vec2 uv, vec2 dx, vec2 dy, float layer) {\n"
    "    if (layer >= 0.0f) return textureGrad(layerSet, vec3(uv, layer), dx, dy).rgb;\n"
    "    float total = dot(vertexLayerWeights0, vec4(1.0f)) + dot(vertexLayerWeights1, vec4(1.0f))\n"
    "                + dot(vertexLayerWeights2, vec4(1.0f)) + dot(vertexLayerWeights3, vec4(1.0f));\n"
    "    if (total <= 0.0f) return textureGrad(layerSet, vec3(uv, 0.0f), dx, dy).rgb;\n"
    "    vec3 color = vec3(0.0f);\n"
    "    for (int i = 0; i < 4; ++i) {\n"
    "        float a = vertexLayerWeights0[i];\n"
    "        float b = vertexLayerWeights1[i];\n"
    "        float c = vertexLayerWeights2[i];\n"
    "        float d = vertexLayerWeights3[i];\n"
    "        if (a > 0.0f) color += a * textureGrad(layerSet, vec3(uv, ResolveLayerIndex(i)), dx, dy).rgb;\n"
    "        if (b > 0.0f) color += b * textureGrad(layerSet, vec3(uv, ResolveLayerIndex(i + 4)), dx, dy).rgb;\n"
    "        if (c > 0.0f) color += c * textureGrad(layerSet, vec3(uv, ResolveLayerIndex(i + 8)), dx, dy).rgb;\n"
    "        if (d > 0.0f) color += d * textureGrad(layerSet, vec3(uv, ResolveLayerIndex(i + 12)), dx, dy).rgb;\n"
    "    }\n"
    "    return color / total;\n"
    "}\n"
    "vec3 SampleLayerSet(sampler2DArray layerSet, vec2 uv, float layer) {\n"
    "    return SampleLayerSetGrad(layerSet, uv, LayerDx(uv), LayerDy(uv), layer);\n"
    "}\n";

constexpr const char* kTriplanarFunction =
    "vec3 SampleTriplanar(sampler2DArray layerSet, vec3 p, vec3 n, float scale, float sharpness, float layer) {\n"
    "    vec3 w = pow(abs(n), vec3(max(sharpness, 0.0f)));\n"
    "    w /= max(w.x + w.y + w.z, 1e-5f);\n"
    "    vec2 uvx = p.zy * scale;\n"
    "    vec2 uvy = p.xz * scale;\n"
    "    vec2 uvz = p.xy * scale;\n"
    "    vec3 color = w.x * SampleLayerSetGrad(layerSet, uvx, LayerDx(uvx), LayerDy(uvx), layer);\n"
    "    color += w.y * SampleLayerSetGrad(layerSet, uvy, LayerDx(uvy), LayerDy(uvy), layer);\n"
    "    color += w.z * SampleLayerSetGrad(layerSet, uvz, LayerDx(uvz), LayerDy(uvz), layer);\n"
    "    return color;\n"
    "}\n";

// "a.png; b.png" -> {"a.png", "b.png"}
std::vector<std::string> SplitLayerPaths(const std::string& text)
{
    std::vector<std::string> paths;
    std::string current;
    const auto flush = [&] {
        const auto first = current.find_first_not_of(" \t\r\n");
        if (first != std::string::npos) paths.push_back(current.substr(first, current.find_last_not_of(" \t\r\n") - first + 1));
        current.clear();
    };
    for (const char c : text) { if (c == ';') flush(); else current += c; }
    flush();
    return paths;
}

} // namespace

std::string NormalConventionFromTags(const std::vector<std::string>& tags)
{
    std::string found;
    for (const auto& tag : tags) {
        std::string lower;
        for (const char c : tag) lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        if (lower == normalConventionDirectXTag) found = "directx";
        else if (lower == normalConventionOpenGlTag) found = "opengl";
    }
    return found;
}

bool EffectiveNormalMapFlip(bool flipGreenPin, const std::string& conventionPin, const std::string& declaredConvention)
{
    if (flipGreenPin) return true;
    if (conventionPin == "directx") return true;
    if (conventionPin == "opengl") return false;
    return declaredConvention == "directx";
}

namespace { std::atomic<std::size_t> gCompilations{ 0 }; }
std::size_t MaterialGraphCompilationCount() noexcept { return gCompilations.load(); }

MaterialCompileResult CompileMaterialGraph(const ns::Graph& graph, const ns::NodeTypeRegistry& registry,
                                           const MaterialCompileOptions* options)
{
    ++gCompilations;
    MaterialCompileResult result;
    std::unordered_map<ns::NodeId, std::string> cache;
    std::unordered_map<ns::NodeId, bool> visiting;
    std::unordered_map<std::string, MaterialParameter> parameters;
    std::unordered_map<std::string, std::string> textureSlots; // path -> generated uniform name
    bool usesRotator = false;
    bool usesNormalFromHeight = false;
    bool usesNormalMap = false;
    // Statements evaluated once, ahead of the outputs, that nodes with a costly or repeated result (a texture fetch) assign to a local.
    std::vector<std::string> statements;
    bool usesDerivatives = false;
    bool usesSrgbDecode = false;
    bool usesLayers = false, usesTriplanar = false, usesVertexLayers = false;
    std::unordered_map<std::string, std::string> layerSlots; // joined paths -> generated uniform name
    std::vector<std::vector<std::string>> layerSetPaths;      // parallel to layerSlots' numbering

    // Unary/binary GLSL builtins that differ from their material node name
    // only by capitalization/spelling (UE's canonical names again) -- kept
    // as lookup tables rather than one branch per node to avoid ~15 nearly
    // identical if/else arms.
    static const std::unordered_map<std::string, std::string> kUnaryFloatFn = {
        {"material.abs", "abs"}, {"material.ceil", "ceil"}, {"material.floor", "floor"},
        {"material.frac", "fract"}, {"material.sqrt", "sqrt"}, {"material.sine", "sin"}, {"material.cosine", "cos"},
    };

    std::function<std::string(ns::NodeId, ns::PinId)> emit = [&](ns::NodeId nodeId, ns::PinId outputPin) -> std::string {
        const auto* node = graph.FindNode(nodeId);
        if (node == nullptr) { result.errors.push_back("Material graph references a missing node."); return "0.0f"; }
        if (visiting[nodeId]) { result.errors.push_back("Material graph contains a data cycle at node " + std::to_string(nodeId) + "."); return "0.0f"; }
        if (node->TypeName() == "material.vertexblend") {
            // Several outputs, so the one-expression-per-node cache below cannot hold it.
            const auto pin = std::find_if(node->Outputs().begin(), node->Outputs().end(), [&](const ns::Pin& p) { return p.id == outputPin; });
            const int layer = pin == node->Outputs().end() ? 0 : std::clamp(std::atoi(pin->name.c_str() + 5), 0, 7);
            usesVertexLayers = true;
            return std::string("vertexLayerWeights") + (layer < 4 ? "0" : "1") + "[" + std::to_string(layer % 4) + "]";
        }
        if (const auto cached = cache.find(nodeId); cached != cache.end()) return cached->second;
        visiting[nodeId] = true;
        std::string expression;
        const auto outputIt = std::find_if(node->Outputs().begin(), node->Outputs().end(), [&](const ns::Pin& pin) { return pin.id == outputPin; });
        const std::string outputName = outputIt == node->Outputs().end() ? "" : outputIt->name;
        auto inputExpression = [&](const char* name, const std::string& fallback) {
            const auto* pin = Input(*node, name);
            if (pin == nullptr) return fallback;
            if (const auto* connection = Incoming(graph, nodeId, pin->id)) return emit(connection->fromNode, connection->fromPin);
            // An unconnected pin reads the value saved on it (an edited Strength, Lerp A/B, ...). A pin whose fallback is
            // a shader input (vUV, worldPosition, worldNormal) keeps it: its saved zero only means "not wired".
            const bool literalFallback = !fallback.empty() && (std::isdigit(static_cast<unsigned char>(fallback[0])) || fallback[0] == '-'
                                                               || fallback.starts_with("vec3("));
            if (!literalFallback) return fallback;
            const bool vectorPin = pin->type.dataType == ns::DataType::Color || pin->type.dataType == ns::DataType::Vec3;
            if (std::holds_alternative<float>(pin->defaultValue))
                return vectorPin ? "vec3(" + FloatLiteral(pin->defaultValue, 0.0f) + ")" : FloatLiteral(pin->defaultValue, 0.0f);
            if (std::holds_alternative<ns::Vec3Default>(pin->defaultValue) && vectorPin) return ColorLiteral(pin->defaultValue);
            return fallback;
        };
        const auto& type = node->TypeName();

        if (type == "material.uv0") {
            // Tiling pins read their own defaults when unconnected; a graph saved before they existed has neither.
            const auto tiling = [&](const char* name) {
                const auto* pin = Input(*node, name);
                if (pin == nullptr) return std::string("1.0f");
                if (const auto* connection = Incoming(graph, nodeId, pin->id)) return emit(connection->fromNode, connection->fromPin);
                return FloatLiteral(pin->defaultValue, 1.0f);
            };
            const auto u = tiling("tilingU"), v = tiling("tilingV");
            expression = (u == "1.0f" && v == "1.0f") ? std::string("vUV") : "(vUV * vec2(" + u + ", " + v + "))";
        }
        else if (type == "material.worldposition") expression = "worldPosition";
        else if (type == "material.normal") expression = "worldNormal";
        else if (type == "material.cameravector") expression = "cameraVector";
        else if (type == "material.reflectionvector") expression = "reflect(-cameraVector, worldNormal)";
        else if (type == "material.time") expression = "time";
        else if (const auto flow = ns::FlowKindOf(*node); flow != ns::FlowKind::none) {
            // Decisions (shared/NodeSystem/FLOW.md). A shader computes every branch anyway, so a Switch is a select
            // over its cases by the selector (case i where i <= selector < i + 1, clamped), and a Route passes its
            // input to every output - the Switch where the branches meet picks the live one.
            auto literalFor = [&](const ns::Pin& pin) {
                return pin.type.dataType == ns::DataType::Color ? ColorLiteral(pin.defaultValue) : FloatLiteral(pin.defaultValue, 0.0f);
            };
            auto pinExpression = [&](const ns::Pin& pin) {
                if (const auto* connection = Incoming(graph, nodeId, pin.id)) return emit(connection->fromNode, connection->fromPin);
                return literalFor(pin);
            };
            if (flow == ns::FlowKind::route) {
                const auto* value = Input(*node, ns::kFlowValuePin);
                expression = value != nullptr ? pinExpression(*value) : "0.0f";
            } else {
                const auto cases = ns::FlowCasePins(*node);
                const auto* selectorPin = Input(*node, ns::kFlowSelectorPin);
                std::string selector = "0.0f";
                if (selectorPin != nullptr) {
                    if (const auto* connection = Incoming(graph, nodeId, selectorPin->id))
                        selector = "float(" + emit(connection->fromNode, connection->fromPin) + ")";
                    else if (const auto* i = std::get_if<std::int64_t>(&selectorPin->defaultValue))
                        selector = FloatLiteral(static_cast<float>(*i), 0.0f);
                    else if (const auto* b = std::get_if<bool>(&selectorPin->defaultValue))
                        selector = *b ? "1.0f" : "0.0f";
                    else
                        selector = FloatLiteral(selectorPin->defaultValue, 0.0f);
                }
                if (cases.empty()) {
                    result.errors.push_back("A Switch has no cases.");
                    expression = "0.0f";
                } else {
                    expression = pinExpression(*cases.back());
                    for (size_t i = cases.size() - 1; i-- > 0;)
                        expression = "(" + selector + " < " + FloatLiteral(static_cast<float>(i + 1), 0.0f) + " ? " + pinExpression(*cases[i]) + " : "
                                   + expression + ")";
                }
            }
        } else if (ns::IsSymbolGetNode(type)) {
            // The graph's Variables (shared/NodeSystem/SYMBOLS.md): a param is a material parameter - a uniform its
            // users can set, its value the default; a constant or variable is a literal.
            const auto* symbol = ns::SymbolForGetNode(graph, *node);
            if (symbol == nullptr) {
                result.errors.push_back("A Get node's symbol is missing - choose one in its Properties.");
                expression = "0.0f";
            } else if (symbol->type != ns::DataType::Float && symbol->type != ns::DataType::Color) {
                result.errors.push_back("Material graphs use number and colour Variables only (" + symbol->name + ").");
                expression = "0.0f";
            } else if (symbol->kind == ns::SymbolKind::Param) {
                MaterialParameter param;
                param.name = Sanitize(symbol->id);
                param.type = symbol->type;
                if (const auto* color = std::get_if<ns::Vec3Default>(&symbol->value))
                    param.defaultColor = *color;
                if (const auto* number = std::get_if<float>(&symbol->value))
                    param.defaultFloat = *number;
                parameters[param.name] = param;
                expression = "uMaterial_" + param.name;
            } else {
                expression = symbol->type == ns::DataType::Color ? ColorLiteral(symbol->value) : FloatLiteral(symbol->value, 0.0f);
            }
        } else if (type == "material.constant.float") {
            const auto* valuePin = Input(*node, "value");
            expression = FloatLiteral(valuePin != nullptr ? valuePin->defaultValue : ns::PinDefaultValue{}, 0.0f);
        } else if (type == "material.constant.color") {
            const auto* valuePin = Input(*node, "value");
            expression = ColorLiteral(valuePin != nullptr ? valuePin->defaultValue : ns::PinDefaultValue{});
        } else if (type == "material.parameter.float" || type == "material.parameter.color") {
            const auto* namePin = Input(*node, "name");
            const auto* name = namePin != nullptr ? std::get_if<std::string>(&namePin->defaultValue) : nullptr;
            const std::string parameterName = Sanitize(name != nullptr ? *name : "Parameter");
            const auto* defaultPin = Input(*node, "default");
            MaterialParameter param;
            param.name = parameterName;
            if (type.ends_with(".color")) {
                param.type = ns::DataType::Color;
                param.defaultColor = ns::Vec3Default{1.0f, 1.0f, 1.0f};
                if (const auto* color = defaultPin != nullptr ? std::get_if<ns::Vec3Default>(&defaultPin->defaultValue) : nullptr)
                    param.defaultColor = *color;
            } else {
                param.type = ns::DataType::Float;
                if (const auto* number = defaultPin != nullptr ? std::get_if<float>(&defaultPin->defaultValue) : nullptr)
                    param.defaultFloat = *number;
            }
            parameters[parameterName] = param;
            expression = "uMaterial_" + parameterName;
        } else if (type == "material.texture.sample2d") {
            const auto* texturePin = Input(*node, "texture");
            const auto* path = texturePin != nullptr ? std::get_if<std::string>(&texturePin->defaultValue) : nullptr;
            if (path == nullptr || path->empty()) {
                result.errors.push_back("Texture Sample node has no texture file path set.");
            } else {
                auto& uniformName = textureSlots[*path];
                // Numbered, not derived from the path: a path could only ever produce a worse identifier, and the
                // path -> uniform mapping is handed to the host in result.source.textures anyway.
                if (uniformName.empty()) uniformName = "uMaterialTex" + std::to_string(textureSlots.size() - 1);
                expression = "texture(" + uniformName + ", " + inputExpression("uv", "vUV") + ").rgb";
                const auto* srgbPin = Input(*node, "srgb");
                const auto* srgb = srgbPin != nullptr ? std::get_if<bool>(&srgbPin->defaultValue) : nullptr;
                if (srgb != nullptr && *srgb) {
                    usesSrgbDecode = true;
                    expression = "CeSrgbToLinear(" + expression + ")";
                }
                // One fetch per Texture Sample node however many nodes read it (a component mask per channel used to repeat it).
                const std::string local = "ceSample" + std::to_string(nodeId);
                statements.push_back("vec3 " + local + " = " + expression + ";");
                expression = local;
            }
        } else if (type == "material.texture.layersample" || type == "material.texture.triplanar") {
            const auto* layersPin = Input(*node, "layers");
            const auto* list = layersPin != nullptr ? std::get_if<std::string>(&layersPin->defaultValue) : nullptr;
            const auto paths = SplitLayerPaths(list != nullptr ? *list : std::string{});
            if (paths.empty()) {
                result.errors.push_back("A layer sample node has no layer image paths set.");
            } else if (paths.size() > 64) {
                result.errors.push_back("A layer set holds at most 64 images.");
            } else {
                const std::string key = *list;
                auto& uniformName = layerSlots[key];
                if (uniformName.empty()) {
                    uniformName = "uMaterialLayers" + std::to_string(layerSlots.size() - 1);
                    layerSetPaths.push_back(paths);
                }
                // An unconnected pin reads its own default, so the -1 "blend by vertex weights" default works.
                const auto numberInput = [&](const char* name) {
                    const auto* pin = Input(*node, name);
                    if (pin == nullptr) return std::string("0.0f");
                    if (const auto* connection = Incoming(graph, nodeId, pin->id)) return emit(connection->fromNode, connection->fromPin);
                    return FloatLiteral(pin->defaultValue, 0.0f);
                };
                usesLayers = usesVertexLayers = true;
                if (type == "material.texture.layersample") {
                    expression = "SampleLayerSet(" + uniformName + ", " + inputExpression("uv", "vUV") + ", " + numberInput("layer") + ")";
                } else {
                    usesTriplanar = true;
                    expression = "SampleTriplanar(" + uniformName + ", " + inputExpression("position", "worldPosition") + ", "
                               + inputExpression("normal", "worldNormal") + ", " + numberInput("scale") + ", " + numberInput("sharpness")
                               + ", " + numberInput("layer") + ")";
                }
            }
        } else if (type == "material.surface.output") {
            result.errors.push_back("Material Output is not a value expression.");
        } else if (type == "material.power") {
            expression = "pow(" + inputExpression("base", "1.0f") + ", " + inputExpression("exponent", "1.0f") + ")";
        } else if (type == "material.fmod") {
            expression = "mod(" + inputExpression("a", "0.0f") + ", " + inputExpression("b", "1.0f") + ")";
        } else if (type == "material.clamp") {
            expression = "clamp(" + inputExpression("value", "0.0f") + ", " + inputExpression("min", "0.0f") + ", " + inputExpression("max", "1.0f") + ")";
        } else if (type == "material.lerp") {
            expression = "mix(" + inputExpression("a", "0.0f") + ", " + inputExpression("b", "1.0f") + ", " + inputExpression("alpha", "0.5f") + ")";
        } else if (type == "material.oneminus") {
            expression = "(1.0f - " + inputExpression("value", "0.0f") + ")";
        } else if (type == "material.if") {
            expression = "(" + inputExpression("a", "0.0f") + " > " + inputExpression("b", "0.0f") + " ? " + inputExpression("aGreaterThanB", "1.0f")
                       + " : (" + inputExpression("a", "0.0f") + " == " + inputExpression("b", "0.0f") + " ? " + inputExpression("aEqualsB", "0.0f")
                       + " : " + inputExpression("aLessThanB", "0.0f") + "))";
        } else if (type == "material.append") {
            expression = "vec3(" + inputExpression("x", "0.0f") + ", " + inputExpression("y", "0.0f") + ", " + inputExpression("z", "0.0f") + ")";
        } else if (type == "material.componentmask") {
            const auto* channelPin = Input(*node, "channel");
            const auto* channel = channelPin != nullptr ? std::get_if<std::string>(&channelPin->defaultValue) : nullptr;
            const std::string swizzle = (channel != nullptr && (*channel == "g" || *channel == "b")) ? *channel : "r";
            expression = "(" + inputExpression("value", "vec3(0.0f)") + ")." + swizzle;
        } else if (type == "material.dotproduct") {
            expression = "dot(" + inputExpression("a", "vec3(0.0f)") + ", " + inputExpression("b", "vec3(0.0f)") + ")";
        } else if (type == "material.crossproduct") {
            expression = "cross(" + inputExpression("a", "vec3(0.0f)") + ", " + inputExpression("b", "vec3(0.0f)") + ")";
        } else if (type == "material.normalize") {
            expression = "normalize(" + inputExpression("value", "vec3(1.0f, 0.0f, 0.0f)") + ")";
        } else if (type == "material.fresnel") {
            const std::string exponent = inputExpression("exponent", "5.0f");
            const std::string base = inputExpression("baseReflectFraction", "0.04f");
            expression = "(" + base + " + (1.0f - " + base + ") * pow(clamp(1.0f - dot(worldNormal, cameraVector), 0.0f, 1.0f), " + exponent + "))";
        } else if (type == "material.panner") {
            expression = "(" + inputExpression("coordinate", "vUV") + " + vec2(" + inputExpression("speedX", "0.0f") + ", "
                       + inputExpression("speedY", "0.0f") + ") * time)";
        } else if (type == "material.rotator") {
            usesRotator = true;
            expression = "RotateUV(" + inputExpression("coordinate", "vUV") + ", time * " + inputExpression("speed", "0.0f") + " * 6.283185307f)";
        } else if (type == "material.ddx") {
            usesDerivatives = true;
            expression = "CeDdx(" + inputExpression("value", "0.0f") + ")";
        } else if (type == "material.ddy") {
            usesDerivatives = true;
            expression = "CeDdy(" + inputExpression("value", "0.0f") + ")";
        } else if (type == "material.normalfromheight") {
            usesNormalFromHeight = true;
            usesDerivatives = true;
            expression = "NormalFromHeight(worldNormal, worldPosition, " + inputExpression("height", "0.0f") + ", "
                       + inputExpression("strength", "1.0f") + ")";
        } else if (type == "material.normalmap") {
            usesNormalMap = true;
            usesDerivatives = true;
            const auto* flipPin = Input(*node, "flipGreen");
            const auto* flip = flipPin != nullptr ? std::get_if<bool>(&flipPin->defaultValue) : nullptr;
            const auto* conventionPin = Input(*node, "convention");
            const auto* conventionValue = conventionPin != nullptr ? std::get_if<std::string>(&conventionPin->defaultValue) : nullptr;
            // The declared convention of the texture feeding this node: follow the colour input upstream to its Texture Sample.
            std::string declared;
            if (options != nullptr && options->normalMapConvention) {
                const auto* valuePin = Input(*node, "value");
                const auto* source = valuePin != nullptr ? Incoming(graph, nodeId, valuePin->id) : nullptr;
                for (int hops = 0; source != nullptr && hops < 8; ++hops) {
                    const auto* upstream = graph.FindNode(source->fromNode);
                    if (upstream == nullptr) break;
                    if (upstream->TypeName() == "material.texture.sample2d") {
                        const auto* texturePin = Input(*upstream, "texture");
                        const auto* texturePath = texturePin != nullptr ? std::get_if<std::string>(&texturePin->defaultValue) : nullptr;
                        if (texturePath != nullptr && !texturePath->empty()) declared = options->normalMapConvention(*texturePath);
                        break;
                    }
                    const auto* next = Input(*upstream, "value");
                    if (next == nullptr) next = Input(*upstream, "a");
                    source = next != nullptr ? Incoming(graph, upstream->Id(), next->id) : nullptr;
                }
            }
            const bool invert = EffectiveNormalMapFlip(flip != nullptr && *flip, conventionValue != nullptr ? *conventionValue : "auto", declared);
            expression = "NormalMapToWorld(" + inputExpression("value", "vec3(0.5f, 0.5f, 1.0f)") + ", worldNormal, worldPosition, vUV, "
                       + inputExpression("strength", "1.0f") + ", " + (invert ? "-1.0f" : "1.0f") + ")";
        } else if (const auto unary = kUnaryFloatFn.find(type); unary != kUnaryFloatFn.end()) {
            expression = unary->second + "(" + inputExpression("value", "0.0f") + ")";
        } else if (type.starts_with("material.") && type.ends_with(".float")) {
            const auto op = type.substr(9, type.size() - 15);
            const std::string symbol = op == "add" ? "+" : op == "multiply" ? "*" : op == "subtract" ? "-" : "/";
            expression = "(" + inputExpression("a", "0.0f") + " " + symbol + " " + inputExpression("b", "0.0f") + ")";
        } else {
            result.errors.push_back("Unsupported material node: " + type);
        }
        visiting[nodeId] = false;
        cache[nodeId] = expression;
        return expression;
    };

    const ns::Node* output = nullptr;
    for (const auto& [id, node] : graph.Nodes()) if (node->TypeName() == "material.surface.output") {
        if (output != nullptr) result.errors.push_back("Material graph must contain exactly one Material Output node.");
        output = node.get();
    }
    if (output == nullptr) result.errors.push_back("Material graph is missing a Material Output node.");
    if (!result.errors.empty()) return result;

    const auto value = [&](const char* name, const std::string& fallback) {
        const auto* pin = Input(*output, name);
        if (pin == nullptr) return fallback;
        if (const auto* connection = Incoming(graph, output->Id(), pin->id)) return emit(connection->fromNode, connection->fromPin);
        // Unconnected Normal means "use the surface's own normal as-is" --
        // its pin default (see material_nodes.cpp) is never meaningful,
        // unlike baseColor/metallic/roughness where the default IS the
        // intended unconnected value.
        if (name == std::string("normal")) return fallback;
        const bool isColorTyped = name == std::string("baseColor") || name == std::string("worldPositionOffset");
        return isColorTyped ? ColorLiteral(pin->defaultValue) : FloatLiteral(pin->defaultValue, name == std::string("roughness") ? 0.5f : 0.0f);
    };
    const std::string baseColor = value("baseColor", "vec3(0.8f)");
    const std::string metallic = value("metallic", "0.0f");
    const std::string roughness = value("roughness", "0.5f");
    const std::string normal = value("normal", "worldNormal");
    // No special-casing needed here the way "normal" needed one -- an
    // unconnected offset genuinely should be its own literal default
    // (vec3(0), see material_nodes.cpp), not a fallback to some existing
    // in-scope variable.
    const std::string worldPositionOffset = value("worldPositionOffset", "vec3(0.0f)");
    if (!result.errors.empty()) return result;

    if (usesVertexLayers) result.source.declarations += kLayerPrologue;
    if (usesLayers) result.source.declarations += kLayerSampleFunctions;
    if (usesTriplanar) result.source.declarations += kTriplanarFunction;
    if (usesRotator) result.source.declarations += kRotateUvFunction;
    if (usesSrgbDecode) result.source.declarations += kSrgbDecodeFunction;
    if (usesDerivatives) result.source.declarations += kDerivativeFunctions;
    if (usesNormalFromHeight) result.source.declarations += kNormalFromHeightFunction;
    if (usesNormalMap) result.source.declarations += kNormalMapFunction;
    std::string preamble;
    for (const auto& statement : statements) preamble += "    " + statement + "\n";

    std::ostringstream function;
    function << "void EvaluateMaterial(in vec2 vUV, in vec3 worldPosition, in vec3 worldNormal, in vec3 cameraVector, in float time,\n"
             << "                      out vec3 baseColor, out float metallic, out float roughness, out vec3 normal) {\n"
             << preamble
             << "    baseColor = " << baseColor << ";\n"
             << "    metallic = " << metallic << ";\n"
             << "    roughness = " << roughness << ";\n"
             << "    normal = " << normal << ";\n}";
    result.source.evaluateFunction = function.str();

    // Same parameter shape as EvaluateMaterial (worldPosition/worldNormal/
    // cameraVector/time are all genuinely valid per-vertex, not just
    // per-pixel -- only DDX/DDY have no vertex-stage equivalent), plus
    // localPosition (pre-model-transform, for offsets that want to stay
    // in object space) that EvaluateMaterial has no equivalent need for.
    std::ostringstream vertexFunction;
    vertexFunction << "vec3 EvaluateWorldPositionOffset(in vec3 localPosition, in vec3 worldPosition, in vec3 worldNormal,\n"
                   << "                                  in vec3 cameraVector, in float time, in vec2 vUV) {\n"
                   << (worldPositionOffset.find("ceSample") != std::string::npos ? preamble : std::string())
                   << "    return " << worldPositionOffset << ";\n}";
    result.source.vertexFunction = vertexFunction.str();

    for (const auto& [name, param] : parameters) {
        result.source.parameters.push_back(param);
        result.source.declarations += param.type == ns::DataType::Color ? "uniform vec3 uMaterial_" + name + ";\n" : "uniform float uMaterial_" + name + ";\n";
    }
    for (const auto& [path, uniformName] : textureSlots) {
        result.source.textures.push_back({path, uniformName});
        result.source.declarations += "uniform sampler2D " + uniformName + ";\n";
    }
    // Numbered by first use during the walk above, so emit in that order for a stable uniform numbering.
    std::vector<std::pair<std::string, std::string>> orderedLayers(layerSlots.begin(), layerSlots.end());
    std::sort(orderedLayers.begin(), orderedLayers.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
    for (const auto& [joined, uniformName] : orderedLayers) {
        const auto index = static_cast<std::size_t>(std::stoi(uniformName.substr(std::string("uMaterialLayers").size())));
        result.source.layerSets.push_back({layerSetPaths[index], uniformName});
        result.source.declarations += "uniform sampler2DArray " + uniformName + ";\n";
    }
    result.ok = true;
    return result;
}

} // namespace ce::material
