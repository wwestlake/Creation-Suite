#include <creation/material/material_compiler.h>
#include <creation/material/material_nodes.h>
#include <node_system/symbol_nodes.h>
#include <node_system/flow_nodes.h>

#include <iostream>
#include <stdexcept>

namespace
{
void RunSmoke()
{
    ce::node_system::NodeTypeRegistry registry;
    ce::material::RegisterMaterialNodes(registry);
    ce::node_system::Graph graph("MaterialSmoke");
    std::string error;
    auto* color = ce::node_system::AddRegisteredNode(graph, registry, "material.constant.color", &error);
    auto* output = ce::node_system::AddRegisteredNode(graph, registry, "material.surface.output", &error);
    if (color == nullptr || output == nullptr) throw std::runtime_error("Failed to construct material nodes.");
    if (!graph.Connect(color->Id(), color->Outputs().front().id, output->Id(), output->Inputs().front().id).has_value())
        throw std::runtime_error("Failed to connect material color.");

    const auto compiled = ce::material::CompileMaterialGraph(graph, registry);
    if (!compiled.ok) throw std::runtime_error("Material compilation failed.");
    if (compiled.source.evaluateFunction.find("EvaluateMaterial") == std::string::npos)
        throw std::runtime_error("Generated material function is missing.");
    if (compiled.source.evaluateFunction.find("vec3(1.0f") == std::string::npos)
        throw std::runtime_error("Generated color literal is missing.");
    // Texture Sample: the generated uniform must be a legal GLSL identifier. It used to be
    // "uMaterialTex_" + "_0_<path>", and GLSL reserves any identifier containing "__", so every textured
    // material failed to compile on the GPU.
    {
        ce::node_system::Graph textured("TexturedSmoke");
        auto* sample = ce::node_system::AddRegisteredNode(textured, registry, "material.texture.sample2d", &error);
        auto* texturedOutput = ce::node_system::AddRegisteredNode(textured, registry, "material.surface.output", &error);
        if (sample == nullptr || texturedOutput == nullptr) throw std::runtime_error("Failed to construct texture nodes.");
        const std::string path = "Assets/Source/abstract-antique-backdrop-background-164005-seamless-color.png";
        for (const auto& pin : sample->Inputs())
            if (pin.name == "texture") sample->FindPin(pin.id)->defaultValue = path;
        if (!textured.Connect(sample->Id(), sample->Outputs().front().id, texturedOutput->Id(), texturedOutput->Inputs().front().id).has_value())
            throw std::runtime_error("Failed to connect texture sample.");

        const auto texturedCompiled = ce::material::CompileMaterialGraph(textured, registry);
        if (!texturedCompiled.ok) throw std::runtime_error("Textured material compilation failed.");
        const std::string glsl = texturedCompiled.source.declarations + texturedCompiled.source.evaluateFunction;
        if (glsl.find("__") != std::string::npos)
            throw std::runtime_error("Generated GLSL contains a reserved '__' identifier:\n" + glsl);
        if (texturedCompiled.source.textures.size() != 1 || texturedCompiled.source.textures.front().uniformName != "uMaterialTex0"
            || texturedCompiled.source.textures.front().path != path)
            throw std::runtime_error("Texture slot should be uMaterialTex0 for the sampled path.");
        if (glsl.find("uniform sampler2D uMaterialTex0;") == std::string::npos
            || texturedCompiled.source.evaluateFunction.find("texture(uMaterialTex0, vUV).rgb") == std::string::npos)
            throw std::runtime_error("Texture sampler declaration or sample expression is missing:\n" + glsl);
    }

    // Graph types: every material node belongs in "material" graphs, and the type is registered.
    {
        const auto* constant = registry.Find("material.constant.color");
        if (constant == nullptr || constant->diagramTypes != std::vector<std::string> { ce::material::kMaterialDiagram }
            || registry.FindDiagramType(ce::material::kMaterialDiagram) == nullptr)
            throw std::runtime_error("Material nodes are not typed as material graph nodes.");
    }

    // Variables (shared/NodeSystem/SYMBOLS.md): a colour param becomes the uniform uMaterial_tint with its value as the
    // default; a number constant becomes the literal 0.25f.
    {
        namespace ns = ce::node_system;
        ns::NodeTypeRegistry withSymbols;
        ce::material::RegisterMaterialNodes(withSymbols);
        ns::RegisterSymbolGetNodes(withSymbols);
        ns::Graph symbolic("SymbolSmoke");
        symbolic.AddSymbol({ "tint", "Tint", ns::SymbolKind::Param, ns::DataType::Color, ns::Vec3Default { 0.25f, 0.5f, 0.75f }, "public", false, "" });
        symbolic.AddSymbol({ "rough", "Rough", ns::SymbolKind::Constant, ns::DataType::Float, 0.25f, "graph", false, "" });
        auto* tint = ns::AddSymbolGetNode(symbolic, withSymbols, *symbolic.FindSymbol("tint"), &error);
        auto* rough = ns::AddSymbolGetNode(symbolic, withSymbols, *symbolic.FindSymbol("rough"), &error);
        auto* out = ns::AddRegisteredNode(symbolic, withSymbols, "material.surface.output", &error);
        if (tint == nullptr || rough == nullptr || out == nullptr) throw std::runtime_error("Failed to build the Variables material.");
        ns::PinId baseColor = 0, roughness = 0;
        for (const auto& pin : out->Inputs()) {
            if (pin.name == "baseColor") baseColor = pin.id;
            if (pin.name == "roughness") roughness = pin.id;
        }
        if (baseColor == 0 || roughness == 0
            || ! symbolic.Connect(tint->Id(), tint->Outputs().front().id, out->Id(), baseColor).has_value()
            || ! symbolic.Connect(rough->Id(), rough->Outputs().front().id, out->Id(), roughness).has_value())
            throw std::runtime_error("Failed to wire the Variables material.");
        const auto compiledSymbols = ce::material::CompileMaterialGraph(symbolic, withSymbols);
        if (! compiledSymbols.ok) throw std::runtime_error("The Variables material did not compile.");
        bool param = false;
        for (const auto& p : compiledSymbols.source.parameters)
            param = param || (p.name == "tint" && p.type == ns::DataType::Color && p.defaultColor.y == 0.5f);
        if (! param || compiledSymbols.source.evaluateFunction.find("uMaterial_tint") == std::string::npos
            || compiledSymbols.source.evaluateFunction.find("0.25f") == std::string::npos)
            throw std::runtime_error("Variables did not become a parameter and a literal:\n" + compiledSymbols.source.evaluateFunction);
    }

    // Decisions (shared/NodeSystem/FLOW.md): a Switch (Color) with selector 1 and cases red / green becomes
    // (1.0f < 1.0f ? red : green).
    {
        namespace ns = ce::node_system;
        ns::NodeTypeRegistry flowRegistry;
        ce::material::RegisterMaterialNodes(flowRegistry);
        ns::RegisterFlowNodes(flowRegistry, { ns::StandardFlowType(ns::DataType::Color) });
        ns::Graph flow("FlowSmoke");
        auto* sw = ns::AddRegisteredNode(flow, flowRegistry, "core.switch.color", &error);
        auto* out = ns::AddRegisteredNode(flow, flowRegistry, "material.surface.output", &error);
        if (sw == nullptr || out == nullptr) throw std::runtime_error("Failed to build the Switch material.");
        ns::SyncFlowNodeCases(flow, flowRegistry, sw->Id());
        for (const auto& pin : sw->Inputs()) {
            if (pin.name == "selector") sw->FindPin(pin.id)->defaultValue = std::int64_t { 1 };
            if (pin.name == "case_0") sw->FindPin(pin.id)->defaultValue = ns::Vec3Default { 1.0f, 0.0f, 0.0f };
            if (pin.name == "case_1") sw->FindPin(pin.id)->defaultValue = ns::Vec3Default { 0.0f, 1.0f, 0.0f };
        }
        if (! flow.Connect(sw->Id(), sw->Outputs().front().id, out->Id(), out->Inputs().front().id).has_value())
            throw std::runtime_error("Failed to wire the Switch material.");
        const auto compiledFlow = ce::material::CompileMaterialGraph(flow, flowRegistry);
        if (! compiledFlow.ok || compiledFlow.source.evaluateFunction.find("(1.0f < 1.0f ? vec3(1.0f") == std::string::npos)
            throw std::runtime_error("The Switch did not compile to a select:\n" + compiledFlow.source.evaluateFunction);
    }

    // Existing materials compile exactly as before: none of the vertex-layer machinery appears unless a node uses it.
    {
        if (compiled.source.declarations.find("CE_USES_VERTEX_LAYERS") != std::string::npos || !compiled.source.layerSets.empty())
            throw std::runtime_error("A material that uses no layer nodes must not declare vertex layers.");
    }

    // Layers: a blended triplanar sample of a layer set, with a Vertex Material Blend output driving roughness.
    {
        namespace ns = ce::node_system;
        ns::Graph layered("LayerSmoke");
        auto* triplanar = ns::AddRegisteredNode(layered, registry, "material.texture.triplanar", &error);
        auto* blend = ns::AddRegisteredNode(layered, registry, "material.vertexblend", &error);
        auto* out = ns::AddRegisteredNode(layered, registry, "material.surface.output", &error);
        if (triplanar == nullptr || blend == nullptr || out == nullptr) throw std::runtime_error("Failed to build the layered material.");
        for (const auto& pin : triplanar->Inputs())
            if (pin.name == "layers") triplanar->FindPin(pin.id)->defaultValue = std::string("grass.png; rock.png ;sand.png");
        ns::PinId baseColor = 0, roughness = 0;
        for (const auto& pin : out->Inputs()) {
            if (pin.name == "baseColor") baseColor = pin.id;
            if (pin.name == "roughness") roughness = pin.id;
        }
        const ns::Pin* layer5 = nullptr;
        const ns::Pin* layer0 = nullptr;
        for (const auto& pin : blend->Outputs()) {
            if (pin.name == "layer5") layer5 = &pin;
            if (pin.name == "layer0") layer0 = &pin;
        }
        if (layer5 == nullptr || layer0 == nullptr || blend->Outputs().size() != 8
            || !layered.Connect(triplanar->Id(), triplanar->Outputs().front().id, out->Id(), baseColor).has_value()
            || !layered.Connect(blend->Id(), layer5->id, out->Id(), roughness).has_value())
            throw std::runtime_error("Failed to wire the layered material.");
        const auto compiledLayers = ce::material::CompileMaterialGraph(layered, registry);
        if (!compiledLayers.ok) {
            std::string messages;
            for (const auto& message : compiledLayers.errors) messages += message + "\n";
            throw std::runtime_error("The layered material did not compile:\n" + messages);
        }
        const auto& source = compiledLayers.source;
        if (source.layerSets.size() != 1 || source.layerSets.front().uniformName != "uMaterialLayers0"
            || source.layerSets.front().paths != std::vector<std::string>{"grass.png", "rock.png", "sand.png"})
            throw std::runtime_error("The layer set slot is wrong.");
        if (source.declarations.find("#define CE_USES_VERTEX_LAYERS") == std::string::npos
            || source.declarations.find("uniform sampler2DArray uMaterialLayers0;") == std::string::npos
            || source.declarations.find("vec3 SampleTriplanar(") == std::string::npos
            || source.evaluateFunction.find("SampleTriplanar(uMaterialLayers0, worldPosition, worldNormal, 0.25f, 4.0f, -1.0f)") == std::string::npos
            || source.evaluateFunction.find("roughness = vertexLayerWeights1[1];") == std::string::npos
            || source.declarations.find("__") != std::string::npos)
            throw std::runtime_error("The layered GLSL is wrong:\n" + source.declarations + source.evaluateFunction);

        ns::Graph empty("EmptyLayers");
        auto* bare = ns::AddRegisteredNode(empty, registry, "material.texture.layersample", &error);
        auto* bareOut = ns::AddRegisteredNode(empty, registry, "material.surface.output", &error);
        if (bare == nullptr || bareOut == nullptr
            || !empty.Connect(bare->Id(), bare->Outputs().front().id, bareOut->Id(), bareOut->Inputs().front().id).has_value())
            throw std::runtime_error("Failed to build the empty layer material.");
        if (ce::material::CompileMaterialGraph(empty, registry).ok)
            throw std::runtime_error("A layer sample with no images must not compile.");
    }

    // Normal From Height: the vertex stage compiles the same text, so every screen-space derivative must sit behind
    // CE_VERTEX_STAGE. A bare dFdx failed the vertex shader and the mesh was not drawn at all.
    {
        namespace ns = ce::node_system;
        ns::Graph bumped("BumpSmoke");
        auto* height = ns::AddRegisteredNode(bumped, registry, "material.constant.float", &error);
        auto* bump = ns::AddRegisteredNode(bumped, registry, "material.normalfromheight", &error);
        auto* bumpOut = ns::AddRegisteredNode(bumped, registry, "material.surface.output", &error);
        if (height == nullptr || bump == nullptr || bumpOut == nullptr) throw std::runtime_error("Failed to build the bump material.");
        ns::PinId normalPin{};
        for (const auto& pin : bumpOut->Inputs())
            if (pin.name == "normal") normalPin = pin.id;
        if (!bumped.Connect(height->Id(), height->Outputs().front().id, bump->Id(), bump->Inputs().front().id).has_value()
            || !bumped.Connect(bump->Id(), bump->Outputs().front().id, bumpOut->Id(), normalPin).has_value())
            throw std::runtime_error("Failed to wire the bump material.");
        const auto compiledBump = ce::material::CompileMaterialGraph(bumped, registry);
        if (!compiledBump.ok) throw std::runtime_error("The bump material did not compile.");
        const std::string glsl = compiledBump.source.declarations + compiledBump.source.evaluateFunction;
        const auto guard = glsl.find("#ifdef CE_VERTEX_STAGE");
        const auto firstDerivative = glsl.find("dFdx(");
        const auto fragmentBranch = glsl.find("#else", guard == std::string::npos ? 0 : guard);
        if (guard == std::string::npos || firstDerivative == std::string::npos || fragmentBranch == std::string::npos
            || firstDerivative < fragmentBranch || glsl.find("NormalFromHeight(") == std::string::npos
            || glsl.find("CeDdx(worldPos)") == std::string::npos)
            throw std::runtime_error("Derivatives are not guarded from the vertex stage:\n" + glsl);
    }

    // Normal-map convention automation (docs/NORMAL_MAP_CONVENTION.md): a DirectX-tagged texture is corrected without touching the
    // graph, an explicit pin always wins, and the correction is applied once however it was requested.
    {
        namespace ns = ce::node_system;
        auto glslFor = [&](bool flipPin, const char* conventionPin, const char* declared) {
            ns::Graph g("NormalConvention");
            auto* sampleNode = ns::AddRegisteredNode(g, registry, "material.texture.sample2d", &error);
            auto* mapNode = ns::AddRegisteredNode(g, registry, "material.normalmap", &error);
            auto* out = ns::AddRegisteredNode(g, registry, "material.surface.output", &error);
            if (sampleNode == nullptr || mapNode == nullptr || out == nullptr) throw std::runtime_error("Failed to build the normal convention material.");
            ns::PinId valueIn{}, normalPin{};
            for (const auto& pin : sampleNode->Inputs())
                if (pin.name == "texture") sampleNode->FindPin(pin.id)->defaultValue = std::string("normal.png");
            for (const auto& pin : mapNode->Inputs()) {
                if (pin.name == "value") valueIn = pin.id;
                if (pin.name == "flipGreen") mapNode->FindPin(pin.id)->defaultValue = flipPin;
                if (pin.name == "convention") mapNode->FindPin(pin.id)->defaultValue = std::string(conventionPin);
            }
            for (const auto& pin : out->Inputs()) if (pin.name == "normal") normalPin = pin.id;
            if (!g.Connect(sampleNode->Id(), sampleNode->Outputs().front().id, mapNode->Id(), valueIn).has_value()
                || !g.Connect(mapNode->Id(), mapNode->Outputs().front().id, out->Id(), normalPin).has_value())
                throw std::runtime_error("Failed to wire the normal convention material.");
            ce::material::MaterialCompileOptions options;
            options.normalMapConvention = [declared](const std::string&) { return std::string(declared); };
            const auto compiled = ce::material::CompileMaterialGraph(g, registry, &options);
            if (!compiled.ok) throw std::runtime_error("The normal convention material did not compile.");
            const std::string text = compiled.source.declarations + compiled.source.evaluateFunction;
            return text.find("vUV, 1.0f, -1.0f)") != std::string::npos ? -1 : text.find("vUV, 1.0f, 1.0f)") != std::string::npos ? 1 : 0;
        };
        auto expectSign = [&](int actual, int wanted, const char* what) {
            if (actual != wanted) throw std::runtime_error(std::string("Normal-map convention: ") + what);
        };
        expectSign(glslFor(false, "auto", ""), 1, "an undeclared map is not inverted");
        expectSign(glslFor(false, "auto", "opengl"), 1, "an OpenGL-declared map is not inverted");
        expectSign(glslFor(false, "auto", "directx"), -1, "a DirectX-declared map is inverted automatically");
        expectSign(glslFor(true, "auto", "directx"), -1, "flipGreen on a DirectX-declared map inverts once, not twice");
        expectSign(glslFor(true, "auto", "opengl"), -1, "an explicit flipGreen is honoured");
        expectSign(glslFor(false, "opengl", "directx"), 1, "convention=opengl overrides the DirectX tag");
        expectSign(glslFor(false, "directx", ""), -1, "convention=directx inverts an undeclared map");
        if (ce::material::NormalConventionFromTags({"Albedo", "NORMAL:DirectX"}) != "directx"
            || ce::material::NormalConventionFromTags({"normal:directx", "normal:opengl"}) != "opengl"
            || !ce::material::NormalConventionFromTags({}).empty())
            throw std::runtime_error("Normal convention tags are not read correctly.");
    }

    // Texture Coordinate tiling: repeats per unit, read from the pins when they are not wired.
    {
        namespace ns = ce::node_system;
        ns::Graph tiled("TilingSmoke");
        auto* uv = ns::AddRegisteredNode(tiled, registry, "material.uv0", &error);
        auto* sample = ns::AddRegisteredNode(tiled, registry, "material.texture.sample2d", &error);
        auto* tiledOut = ns::AddRegisteredNode(tiled, registry, "material.surface.output", &error);
        if (uv == nullptr || sample == nullptr || tiledOut == nullptr) throw std::runtime_error("Failed to build the tiled material.");
        ns::PinId uvIn{};
        for (const auto& pin : sample->Inputs()) {
            if (pin.name == "texture") sample->FindPin(pin.id)->defaultValue = std::string("grain.png");
            if (pin.name == "uv") uvIn = pin.id;
        }
        for (const auto& pin : uv->Inputs())
            if (pin.name == "tilingU") uv->FindPin(pin.id)->defaultValue = 8.0f;
        if (!tiled.Connect(uv->Id(), uv->Outputs().front().id, sample->Id(), uvIn).has_value()
            || !tiled.Connect(sample->Id(), sample->Outputs().front().id, tiledOut->Id(), tiledOut->Inputs().front().id).has_value())
            throw std::runtime_error("Failed to wire the tiled material.");
        const auto compiledTiled = ce::material::CompileMaterialGraph(tiled, registry);
        if (!compiledTiled.ok || compiledTiled.source.evaluateFunction.find("texture(uMaterialTex0, (vUV * vec2(8.0f, 1.0f))).rgb")
                                     == std::string::npos)
            throw std::runtime_error("Texture Coordinate tiling is wrong:\n" + compiledTiled.source.evaluateFunction);

        // The srgb option decodes a colour image to linear light; off (the default) samples the bytes as data.
        for (const auto& pin : sample->Inputs())
            if (pin.name == "srgb") sample->FindPin(pin.id)->defaultValue = true;
        const auto compiledSrgb = ce::material::CompileMaterialGraph(tiled, registry);
        if (!compiledSrgb.ok || compiledSrgb.source.evaluateFunction.find("CeSrgbToLinear(texture(") == std::string::npos
            || compiledSrgb.source.declarations.find("vec3 CeSrgbToLinear(") == std::string::npos
            || compiledTiled.source.evaluateFunction.find("CeSrgbToLinear") != std::string::npos)
            throw std::runtime_error("Texture Sample srgb decode is wrong:\n" + compiledSrgb.source.evaluateFunction);
    }

    // An unconnected pin compiles to the value saved on it, not to the node's built-in fallback.
    {
        namespace ns = ce::node_system;
        ns::Graph saved("SavedDefaultSmoke");
        auto* lerp = ns::AddRegisteredNode(saved, registry, "material.lerp", &error);
        auto* savedOut = ns::AddRegisteredNode(saved, registry, "material.surface.output", &error);
        if (lerp == nullptr || savedOut == nullptr) throw std::runtime_error("Failed to build the saved-default material.");
        ns::PinId roughnessIn{};
        for (const auto& pin : lerp->Inputs()) {
            if (pin.name == "a") lerp->FindPin(pin.id)->defaultValue = 0.55f;
            if (pin.name == "b") lerp->FindPin(pin.id)->defaultValue = 0.85f;
        }
        for (const auto& pin : savedOut->Inputs())
            if (pin.name == "roughness") roughnessIn = pin.id;
        if (!saved.Connect(lerp->Id(), lerp->Outputs().front().id, savedOut->Id(), roughnessIn).has_value())
            throw std::runtime_error("Failed to wire the saved-default material.");
        const auto compiledSaved = ce::material::CompileMaterialGraph(saved, registry);
        const auto& text = compiledSaved.source.evaluateFunction;
        if (!compiledSaved.ok || text.find("0.55f") == std::string::npos || text.find("0.85f") == std::string::npos)
            throw std::runtime_error("Unconnected pins lost their saved values:\n" + text);
    }

    std::cout << "MaterialSystem smoke passed.\n";
}
}

// Failures print and return 1: an uncaught exception would raise a blocking Windows abort dialog.
int main()
{
    try {
        RunSmoke();
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "MaterialSystem smoke FAILED: " << e.what() << "\n";
        return 1;
    }
}
