#include "Character/CharacterExtensions.h"
#include <algorithm>

namespace hs2
{
    // 已解包并不等于已显示。统计装配器真正接收的参数，未参与当前外观的字段仍然留在原卡。
    void DescribeIndependentEffects(const CharacterDefinition &d, CharacterExtensionState &state,
                                    size_t missingBones, bool fittedGarments, size_t referenceCount)
    {
        for (auto &r : state.PluginRecords)
        {
            auto &id = r.Original.Guid;
            const bool unsupported = r.State == ResourceState::UnsupportedPlugin;
            r.Display = unsupported ? ResourceDisplay::NotShown : ResourceDisplay::Preserved;
            auto note = [&](const std::string &message)
            {
                if (!r.Reason.empty())
                    r.Reason += "\n";
                r.Reason += message;
            };
            auto count = [&](const std::string &name, size_t used, size_t total)
            {
                if (!total)
                {
                    if (!unsupported)
                        r.Display = ResourceDisplay::Inactive;
                    return;
                }
                note(name + "  " + std::to_string(used) + " / " + std::to_string(total));
                if (used)
                    r.Display = used == total && !unsupported ? ResourceDisplay::Applied : ResourceDisplay::Partial;
                if (used < total)
                {
                    r.State = ResourceState::UnsupportedPlugin;
                    if (!used)
                        r.Display = ResourceDisplay::NotShown;
                }
            };
            if (id == "com.bepis.sideloader.universalautoresolver" || id == "EC.Core.Sideloader.UniversalAutoResolver")
            {
                count("已读取的清单引用", referenceCount, referenceCount);
                note("各引用的装配结果见对应部件。");
            }
            else if (id == "KKABMPlugin.ABMData")
            {
                const size_t size = d.BoneModifiers.size();
                count("独立骨架与局部形变映射", size - std::min(size, missingBones), size);
            }
            else if (id == "moreAccessories")
            {
                size_t found = 0;
                for (auto &extra : state.Accessories)
                    if (std::any_of(d.Parts.begin(), d.Parts.end(), [&](auto &p)
                        { return p->Role == "accessory" && p->Slot == extra.Slot; }))
                        ++found;
                count("扩展槽已有装配部件", found, state.Accessories.size());
            }
            else if (id == "KSOX" || id == "KCOX")
            {
                size_t used = 0, total = 0;
                for (size_t i = 0; i < d.Overlays.size(); ++i)
                    if ((d.Overlays[i].Type == 0) == (id == "KCOX"))
                    {
                        ++total;
                        used += d.UsedOverlays.contains(i);
                    }
                count("已合成覆盖图", used, total);
            }
            else if (id == "com.deathweasel.bepinex.materialeditor")
            {
                count("材质与渲染器接收的编辑", d.UsedMaterialEdits.size(), d.MaterialEdits.size());
                std::set<std::string> unmatched;
                for (size_t i = 0; i < d.MaterialEdits.size() && unmatched.size() < 6; ++i)
                    if (!d.UsedMaterialEdits.contains(i))
                    {
                        const auto &edit = d.MaterialEdits[i];
                        unmatched.insert(edit.Name + " / " + (edit.Property.empty() ? edit.Kind : edit.Property));
                    }
                for (auto &item : unmatched)
                    note("未匹配或未完整处理  " + item);
            }
            else if (unsupported)
                continue;
            else if (id == "KK_InvisibleBody" || id == "com.deathweasel.bepinex.eyecontrol")
                r.Display = ResourceDisplay::Applied;
            else if (id == "mikke.pushUpAI")
            {
                r.Display = fittedGarments ? ResourceDisplay::Applied : ResourceDisplay::Inactive;
                if (fittedGarments)
                    note("独立衣物塑形随穿戴状态切换。");
                else if (state.PushUp.Get("Bra").Int("ENABLE_PUSHUP") || state.PushUp.Get("Top").Int("ENABLE_PUSHUP"))
                    note("当前未装配对应衣物，或设置未产生有效位移。");
                else
                    note("原卡没有开启衣物塑形。");
            }
            else if (id == "orange.spork.additionalaccessorycontrolsplugin")
            {
                const bool hidden = std::any_of(d.ClothingStates.begin(), d.ClothingStates.end(),
                    [](auto &s) { return !s.HiddenAccessories.empty(); });
                const bool rules = std::any_of(state.AccessoryControls.begin(), state.AccessoryControls.end(),
                    [](auto &p) { return !p.second.Rules.empty(); });
                if (rules && hidden)
                    r.Display = ResourceDisplay::Applied;
                else if (rules)
                {
                    r.Display = ResourceDisplay::Inactive;
                    note("目前三个穿戴档位均未触发已适配的显隐规则。");
                }
            }
            else if (id == "com.deathweasel.bepinex.uncensorselector")
            {
                r.Fail(ResourceState::UnsupportedPlugin, "当前使用独立基础人体，保留原身体选择。");
                r.Display = ResourceDisplay::Substitute;
                r.Substitute = "body";
            }
            else if (id == "orange.spork.advikplugin" || id == "orange.spork.earwiggle" ||
                     id == "com.fairbair.hs2_boobsettings" || id == "KK_PregnancyPlus")
                r.Display = ResourceDisplay::Inactive;
        }
    }
}
