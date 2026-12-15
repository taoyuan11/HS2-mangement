#pragma once
#include "Character/IndependentDrapeBatch.h"

namespace hs2::trial
{
    // Independent assembly emits optional sparse shape frames using the original companion
    // weights. Sweep without opening the MOD twice or touching the rest of the skeleton.
    struct TrialDrape
    {
        struct Target
        {
            NativeSceneRenderer *Renderer;
            size_t Shape;
            std::string Group;
            float Strength;
        };
        std::vector<Target> Targets;
        Json Stats = Json::object();

        static void Validate(const Json &plan)
        {
            const bool active = plan.value("drape", false);
            if (active && (plan.contains("sampleStep") || plan.contains("probeStep")))
                throw std::runtime_error("Drape variants cannot be used with surface or material sampling");
            auto &variants = plan.at("variants");
            if (!variants.is_array() || variants.empty())
                throw std::runtime_error("Empty trial");
            for (auto &entry : variants)
            {
                if (!entry.is_object())
                    throw std::runtime_error("Invalid trial variant");
                if (!entry.contains("drape"))
                    continue;
                auto &options = entry.at("drape");
                if (!active || !options.is_object() || options.empty())
                    throw std::runtime_error("Drape parameters require a drape sweep");
                for (auto &[key, value] : options.items())
                {
                    if (key != "scale" && key != "all" && key != "top" && key != "skirt" && key != "other" &&
                        key != "backHair" && key != "fringe" && key != "accessory")
                        throw std::runtime_error("Unknown drape group " + key);
                    if (!value.is_number() || !(value >= -2. && value <= 3.))
                        throw std::runtime_error("Invalid drape coefficient for " + key);
                }
                if (options.contains("scale") && options.contains("all"))
                    throw std::runtime_error("Set either drape scale or all");
            }
        }

        explicit TrialDrape(NativeCharacterScene &scene)
        {
            for (auto &r : scene.Renderers)
                for (size_t j = 0; j < r->Mesh->BlendShapes.size(); ++j)
                {
                    auto &shape = r->Mesh->BlendShapes[j];
                    if (shape.Name != independent::DrapeBatch::Target)
                        continue;
                    auto group = r->Role == "clothes" ? r->Slot == 0 ? "top" : r->Slot == 1 ? "skirt" : "other"
                               : r->Role == "hair" ? r->Slot == 0 ? "backHair" : "fringe" : "accessory";
                    float strength = r->BlendWeights.at(j) * .01f;
                    Targets.push_back({r.get(), j, group, strength});
                    auto &frame = shape.Frames.at(0);
                    auto &stats = Stats[group];
                    if (stats.is_null())
                        stats = {{"vertices", 0}, {"meshes", 0}, {"maximum", 0.f}};
                    stats["vertices"] = stats.at("vertices").get<size_t>() + frame.Indices.size();
                    stats["meshes"] = stats.at("meshes").get<size_t>() + 1;
                    float maximum = stats.at("maximum");
                    for (auto p : frame.Positions)
                        maximum = std::max(maximum, sim::Length(p));
                    stats["maximum"] = maximum;
                    auto mount = r->Part ? r->Part->Parameters.String("parentKey") : "";
                    stats["ranges"].push_back({{"slot", r->Slot}, {"parent", mount}, {"base", strength},
                                               {"vertices", frame.Indices.size()}});
                }
        }

        void Apply(const Json &variant)
        {
            for (auto &t : Targets)
            {
                float gain = t.Strength;
                if (variant.contains("drape"))
                {
                    auto &d = variant.at("drape");
                    gain = d.value(t.Group, d.value("all", gain * d.value("scale", 1.f)));
                    if (!(gain >= -2 && gain <= 3))
                        throw std::runtime_error("Invalid drape coefficient");
                }
                t.Renderer->BlendWeights.at(t.Shape) = 100 * gain;
            }
        }
    };
}
