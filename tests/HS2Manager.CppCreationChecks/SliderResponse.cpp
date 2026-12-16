// 使用装配后的世界坐标核对实际影响，连同联动骨骼及最终轮廓一起测量。
// 仅用于开发验证。目录参数依次为程序目录、空白输出目录、可选的性别。
#include "Character/CharacterPreparation.h"
#include "Character/IndependentRig.h"
#include "Character/IndependentHands.h"
#include "Library/StandaloneLibrary.h"
#include <Windows.h>
#include <objbase.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <map>

using namespace hs2;
namespace
{
    using Points = std::vector<Vector3>;
    // 前 17 个编号与原报告一致。新增的指骨在不同渲染器中的起始下标不同，
    // 按关节名称建立稳定的 30 个统计区域，未知骨骼仍报错。
    constexpr int FingerBase = independent::Rig::Joints;
    constexpr int RegionCount = FingerBase + 30;
    int Region(const NativeSceneRenderer &renderer, int bone)
    {
        if (bone < 0 || size_t(bone) >= renderer.Bones.size() || !renderer.Bones[bone])
            throw std::runtime_error("Missing body joint");
        if (bone < FingerBase)
            return bone;
        static const auto fingers = []
        {
            std::map<std::string, int> result;
            for (int side : {0, 1})
                for (int f = 0; f < 5; ++f)
                    for (int link = 0; link < 3; ++link)
                        result.emplace(independent::HandJoints::Name(side, f, link),
                                       FingerBase + side * 15 + f * 3 + link);
            return result;
        }();
        if (auto it = fingers.find(renderer.Bones[bone]->Name); it != fingers.end())
            return it->second;
        throw std::runtime_error("Unknown body joint " + renderer.Bones[bone]->Name);
    }

    Points Positions(NativeCharacterService &service, const CardRecord &card, const CharacterDocument &document,
                     const std::string &part, std::vector<int> *joints = nullptr, Points *head = nullptr)
    {
        auto prepared = service.Prepare(card, &document);
        // 某些局部身体滑杆可能只误动脸、头饰或眼球，不会出现在身体的分区统计中。
        if (head)
        {
            auto *bone = prepared.Scene->Bones.at("cf_J_Head");
            auto center = bone->Position();
            for (auto &r : prepared.Scene->Renderers)
                if (r->Mesh && (r->Role == "head" || r->Role == "face" || r->Role == "hair"))
                    for (auto p : r->BakeReferenceMesh().Positions)
                    {
                        auto v = r->Node->TransformPoint(p);
                        float dx = v.x - center.x, dy = v.y - center.y, dz = v.z - center.z;
                        // 排除颈部边界及垂到躯干上的长发。约束刚性头部在局部关节系中的形状。
                        if (dy < -.52f || dx*dx + dy*dy + dz*dz > 4.f)
                            continue;
                        head->push_back({dx, dy, dz});
                    }
        }
        Points result;
        for (auto &r : prepared.Scene->Renderers)
        {
            if (!r->Mesh || r->Slot || (part == "face" ? r->Role != "head" : r->Role != "body"))
                continue;
            auto baked = r->BakeReferenceMesh();
            size_t base = result.size();
            for (auto &p : baked.Positions)
            {
                auto v = r->Node->TransformPoint(p);
                if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z))
                    throw std::runtime_error("Non-finite vertex in " + part);
                if (joints)
                {
                    float largest = 0;
                    int joint = -1;
                    for (int k = 0; k < 4; ++k)
                    {
                        float weight = r->Mesh->Read(12, int(result.size() - base), k);
                        if (weight > largest)
                        {
                            joint = int(r->Mesh->Read(13, int(result.size() - base), k));
                            largest = weight;
                        }
                    }
                    joints->push_back(Region(*r, joint));
                }
                result.push_back(v);
            }
            break;
        }
        if (result.empty())
            throw std::runtime_error("No vertices in " + part);
        return result;
    }

    double DotProduct(const Points &a, const Points &b)
    {
        if (a.size() != b.size())
            throw std::runtime_error("Inconsistent topology");
        double dot = 0;
        for (size_t i = 0; i < a.size(); ++i)
            dot += a[i].x * b[i].x + a[i].y * b[i].y + a[i].z * b[i].z;
        return dot;
    }

    double Correlation(const Points &a, const Points &b)
    {
        auto divisor = std::sqrt(DotProduct(a, a) * DotProduct(b, b));
        return divisor > 1e-12 ? DotProduct(a, b) / divisor : 0;
    }

    Points Difference(const Points &a, const Points &b)
    {
        if (a.size() != b.size())
            throw std::runtime_error("Inconsistent topology");
        Points result;
        result.reserve(a.size());
        for (size_t i = 0; i < a.size(); ++i)
            result.push_back({a[i].x - b[i].x, a[i].y - b[i].y, a[i].z - b[i].z});
        return result;
    }

    Json Measure(const Points &a, const Points &b, const Points &zero)
    {
        auto delta = Difference(b, a);
        double xx = 0, yy = 0, zz = 0, max = 0;
        Vector3 largest{}, location{};
        int changed = 0;
        for (size_t i = 0; i < delta.size(); ++i)
        {
            auto v = delta[i];
            xx += v.x * v.x;
            yy += v.y * v.y;
            zz += v.z * v.z;
            auto distance = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
            if (distance > 1e-5)
                ++changed;
            if (distance > max)
            {
                max = distance;
                largest = v;
                location = zero[i];
            }
        }
        auto rms = std::sqrt((xx + yy + zz) / delta.size());
        auto axis = xx > yy && xx > zz ? "x" : (yy > zz ? "y" : "z");
        return {{"vertices", delta.size()}, {"changed", changed}, {"max", max}, {"rms", rms},
                {"axis", axis}, {"location", {location.x, location.y, location.z}},
                {"delta", {largest.x, largest.y, largest.z}},
                {"opposition", Correlation(Difference(zero, a), Difference(b, zero))}};
    }

    // 检查有单一主要方向的参数。转角、轮廓等复合变化只报告三个轴的能量。
    // 跨中线的横向位移按左右半脸分别取外法向，避免把左右相反的变宽判成零。
    void CheckResponse(Json &row, const Points &center, const Points &delta, int index, bool face, bool female)
    {
        std::string_view axis;
        if (face)
        {
            switch (index)
            {
            case 0: case 4: case 5: case 10: case 15: case 18: case 20: case 22:
            case 26: case 27: case 35: case 37: case 39: case 48: case 57: axis = "x"; break;
            case 2: case 6: case 9: case 11: case 13: case 16: case 19: case 28:
            case 29: case 32: case 40: case 45: case 47: case 53: case 58: axis = "y"; break;
            case 1: case 3: case 7: case 12: case 14: case 17: case 21: case 33:
            case 36: case 41: case 44: case 50: axis = "z"; break;
            }
        }
        else
        {
            switch (index)
            {
            case 0: case 2: case 18: case 24: axis = "y"; break;
            case 4: case 10: case 12: case 14: case 16: case 19: case 21: axis = "x"; break;
            case 6: case 7: case 11: case 13: case 15: case 17: case 20: case 22:
            case 32: axis = "z"; break;
            }
        }
        auto warnings = Json::array();
        double peak = row["max"], direction = 0;
        if (peak < .0001 || row.at("changed").get<int>() < 3)
            warnings.push_back("no-displacement");
        if (peak > (face ? .22 : index == 0 ? 4.0 : 1.2))
            warnings.push_back("large-displacement");
        if (row.at("opposition").get<double>() < .5)
            warnings.push_back("non-monotonic");
        if (!axis.empty())
        {
            double energy = 0;
            for (size_t i = 0; i < delta.size(); ++i)
            {
                auto &v = delta[i];
                auto d = axis == "x" ? v.x * std::copysign(1.f, center[i].x) : axis == "y" ? v.y : v.z;
                // 双眼围绕同侧眼眶展开。上半脸高度围绕眼平面伸缩，不能将内侧收缩算作逆向。
                if (face && index == 22)
                    d *= std::copysign(1.f, std::abs(center[i].x) - (female ? .28f : .30f));
                else if (face && index == 2)
                    d *= std::copysign(1.f, center[i].y - (female ? 14.5f : 15.2f));
                // 围度调节以截面中心为界，前后表面应向相反方向移动。
                if (!face && axis == "z" && index >= 11 && index <= 22)
                    d *= std::copysign(1.f, center[i].z);
                direction += d * std::abs(d);
                energy += d * d;
            }
            row["expectedAxis"] = axis;
            int sign = face && (index == 6 || index == 11 || index == 13 || index == 41 || index == 45 || index == 58) ? -1 : 1;
            row["expectedSign"] = sign;
            row["positiveResponse"] = direction / std::max(1.e-12, energy);
            if (row.at("axis").get<std::string>() != axis)
                warnings.push_back("cross-axis");
            if (sign * direction <= 0)
                warnings.push_back("reverse");
        }
        row["warnings"] = std::move(warnings);
    }

    // 最大位移和能量按主要蒙皮关节分组。只要有非零位移就算有效会漏掉远端错误，
    // 例如调节脖子带动膝盖。保留全部关节的原始统计，便于检查左右响应和衰减。
    void CheckRegion(Json &row, const std::vector<int> &joints, const Points &delta, int index)
    {
        using Rig = independent::Rig;
        if (joints.size() != delta.size())
            throw std::runtime_error("Missing skin weights for slider");
        auto expected = [index](int bone)
        {
            if (index == 0)
                return true;
            if (index == 9)
                return bone == Rig::Head || bone == 3;
            if (index == 10 || index == 11)
                return bone >= 2 && bone <= Rig::Head;
            if (index == 12 || index == 13 || (index >= 29 && index <= 31))
                return bone == 2 || bone == 3 || (bone >= 5 && bone <= 7) || (bone >= 11 && bone <= 13) ||
                       (bone >= FingerBase && bone < RegionCount);
            if (index >= 18 && index <= 24)
                return (bone >= 0 && bone <= 2) || bone == 8 || bone == 14;
            if (index >= 25 && index <= 28)
                return bone == 0 || (bone >= 8 && bone <= 10) || (bone >= 14 && bone <= 16);
            return bone >= 0 && bone <= 3;
        };
        std::array<double, RegionCount> power{}, peaks{};
        double total = 0, local = 0, outside = 0, peak = 0;
        int peakJoint = -1;
        for (size_t i = 0; i < joints.size(); ++i)
        {
            auto v = delta[i];
            const int bone = joints[i];
            double value = v.x*v.x + v.y*v.y + v.z*v.z;
            if (bone < 0 || bone >= RegionCount)
                throw std::runtime_error("Unexpected body joint");
            power[bone] += value;
            peaks[bone] = std::max(peaks[bone], std::sqrt(value));
            total += value;
            if (expected(bone))
                local += value;
            else
                outside = std::max(outside, std::sqrt(value));
            if (value > peak)
            {
                peak = value;
                peakJoint = bone;
            }
        }
        double ratio = local / std::max(1.e-12, total);
        row["peakJoint"] = peakJoint;
        row["jointEnergy"] = power;
        row["jointPeaks"] = peaks;
        row["localFraction"] = ratio;
        row["outsidePeak"] = outside;
        if (!expected(peakJoint) || ratio < .85)
            row["warnings"].push_back("out-of-region");
    }

    int Check(NativeCharacterService &service, const fs::path &cardPath, const fs::path &output, bool female)
    {
        auto card = CardParser().Parse(cardPath);
        auto document = CharacterDocument::Open(cardPath);
        int errors = 0;
        Json report;
        for (bool face : {true, false})
        {
            std::string role = face ? "face" : "body";
            std::map<int, Points> changes;
            auto &group = report[role];
            group["sliders"] = Json::array();
            group["similar"] = Json::array();
            for (int i = 0; i < (face ? 59 : 33); ++i)
            {
                if (!face && !female && ((i >= 1 && i <= 8) || i == 32))
                    continue; // 编辑器不提供这些女体专用控制。
                auto path = std::string(face ? "face.shapeValueFace[" : "body.shapeValueBody[") + std::to_string(i) + "]";
                const auto &measured = !face && i == 9 ? std::string("face") : role;
                std::vector<int> joints;
                auto center = Positions(service, card, document.WithValue(path, .5f), measured, face ? nullptr : &joints);
                bool checkHead = !face && (i == 18 || i >= 21);
                Points lowHead, highHead;
                auto low = Positions(service, card, document.WithValue(path, .1f), measured, nullptr,
                                     checkHead ? &lowHead : nullptr);
                auto high = Positions(service, card, document.WithValue(path, .9f), measured, nullptr,
                                      checkHead ? &highHead : nullptr);
                auto row = Measure(low, high, center);
                row["index"] = i;
                row["path"] = path;
                row["mesh"] = measured;
                auto delta = Difference(high, low);
                CheckResponse(row, center, delta, i, face, female);
                if (!face)
                    CheckRegion(row, joints, delta, i);
                if (checkHead)
                {
                    if (lowHead.empty() || lowHead.size() != highHead.size())
                        row["warnings"].push_back("head-set-changed");
                    else
                    {
                        auto drift = Difference(highHead, lowHead);
                        double rms = std::sqrt(DotProduct(drift, drift) / drift.size());
                        row["headRms"] = rms;
                        if (rms > .0001)
                            row["warnings"].push_back("head-drift");
                    }
                }
                for (auto &[other, previous] : changes)
                {
                    if (delta.size() != previous.size())
                        continue;
                    auto value = Correlation(delta, previous);
                    if (std::abs(value) >= .95)
                    {
                        group["similar"].push_back({{"first", other}, {"second", i}, {"cosine", value}});
                        std::cerr << role << ' ' << other << " and " << i << " overlap (" << value << ")\n";
                        ++errors;
                    }
                }
                changes.emplace(i, std::move(delta));
                if (!row.at("warnings").empty())
                {
                    std::cerr << card.Sex << ' ' << path << ' ' << row.at("warnings").dump() << '\n';
                    ++errors;
                }
                group["sliders"].push_back(row);
                if (i % 8 == 0)
                    std::cout << card.Sex << " " << role << " " << i << std::endl;
            }
            WriteJson(output, report);
        }
        return errors;
    }
}

int wmain(int argc, wchar_t **argv)
{
    try
    {
        if (argc < 3 || argc > 4)
            throw std::runtime_error("usage: hs2_slider_response <portable directory> <new output> [0|1]");
        fs::path runtime = fs::absolute(argv[1]), directory = fs::absolute(argv[2]);
        if (!fs::create_directories(directory))
            throw std::runtime_error("Output must be new");
        if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
            throw std::runtime_error("COM initialization failed");
        struct Apartment
        {
            ~Apartment() { CoUninitialize(); }
        } apartment;
        auto data = directory / "data";
        ResourceContext context{directory / "library", runtime / "Resources" / "Standalone"};
        context.Initialize(data);
        context.VerifyResources();
        NativeCharacterService service(context.Library, data, runtime / "classdata.tpk");
        int errors = 0;
        for (int sex : {1, 0})
        {
            if (argc == 4 && sex != std::stoi(argv[3]))
                continue;
            std::string name = sex ? "female" : "male";
            errors += Check(service, context.Builtin / Path(name + ".png"), directory / Path(name + ".json"), sex != 0);
        }
        std::cout << "Slider warnings and conflicts: " << errors << std::endl;
        return errors ? 1 : 0;
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << std::endl;
        return 2;
    }
}
