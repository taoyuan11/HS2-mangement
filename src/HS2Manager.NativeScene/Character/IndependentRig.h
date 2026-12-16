#pragma once
#include "Animation/SimulationMath.h"
#include "Character/CharacterDefinition.h"
#include <array>
#include <cstring>

namespace hs2::independent
{
    struct Link
    {
        unsigned Index[3];
        float Weight[3];
        Vector3 Offset;
    };

    struct Skin
    {
        uint8_t Bone[4];
        float Weight[4];
    };

    struct Vertex
    {
        Vector3 Position{}, Normal{};
        Vector4 Tangent{};
        Vector2 UV{};
        float Weights[4]{}, Indices[4]{};

        void Attach(int bone)
        {
            Weights[0] = 1;
            Indices[0] = static_cast<float>(bone);
            // 重绑到单一关节时清掉旧的混合权重，避免姿势矩阵的平移量被累加两次。
            for (int j = 1; j < 4; ++j)
                Weights[j] = Indices[j] = 0;
        }
    };

    // 以手腕为原点、食指和小指的掌指关节为基准，构造左右手一致的局部轴。
    // 三个分量分别沿掌骨、指向手背和拇指。只在装配阶段使用，不增加运行时骨骼。
    struct PalmFrame
    {
        Vector3 Along{}, Back{}, Across{};
        float Length = 0, Width = 0;
        // 腕部为原点。保留各手指初始导向，外部手套按自身绑定点映射后与手指一起弯曲。
        std::array<std::array<Vector3, 4>, 5> Guides{};

        static PalmFrame FromKnuckles(Vector3 index, Vector3 little, float side)
        {
            using namespace sim;
            auto axis = (index + little) * .5f;
            auto along = Unit(axis);
            auto back = Unit(Cross(index - little, along)) * side;
            auto across = Cross(along, back) * side;
            float length = sim::Length(axis), width = Dot(index - little, across);
            if (!(length > .35f && length < 1.65f && width > .18f && width < 1.1f))
                return {};
            return {along, back, across, length, width};
        }

        Vector3 Local(Vector3 p) const
        {
            return {sim::Dot(p, Along), sim::Dot(p, Back), sim::Dot(p, Across)};
        }

        Vector3 Model(Vector3 p) const
        {
            using namespace sim;
            return Along * p.x + Back * p.y + Across * p.z;
        }
    };

    // 身体、服装及外部模型在同一参考姿态下绑定。末尾的头发、配饰挂点不影响邻近的身体顶点。
    struct Rig
    {
        static constexpr int Head = 4, LeftArm = 5, RightArm = 11, Joints = 17;
        static constexpr int HairRoot = Joints;
        int BackHair = -1, Back = -1, RearWaist = -1;
        std::array<int, 2> Sleeves{-1, -1};
        std::array<int, 2> UpperDrapes{-1, -1};
        std::array<PalmFrame, 2> Palms{};
        // 左右耳垂相对头轴的位置，已除去头围缩放。没有耳垂目标时保留默认挂点。
        std::array<Vector3, 2> Earlobes{{{-.62f, .03f, .08f}, {.62f, .03f, .08f}}};
        std::vector<NativeSceneNode *> Bones;
        std::vector<Vector3> Rest;
        std::vector<Skin> Weights;

        Vector3 BackMount() const
        {
            // 肩胛挂点处于两肩之间。直接用人物自身肩高和胸廓位置，身高变化时随躯干伸缩。
            float shoulder = (Rest.at(LeftArm).y + Rest.at(RightArm).y) * .5f;
            using namespace sim;
            return Rest.at(2) + Vector3{0, (shoulder - Rest[2].y) * .64f, -.38f};
        }

        Vector3 WaistMount() const
        {
            using namespace sim;
            return Rest.at(0) + Vector3{0, (Rest.at(1).y - Rest[0].y) * .86f, -.63f};
        }

        static bool SetWeights(Vertex &v, std::array<float, Joints> sums)
        {
            float total = 0;
            for (int i = 0; i < 4; ++i)
            {
                auto bone = std::max_element(sums.begin(), sums.end());
                if (*bone <= 0)
                    break;
                total += *bone;
                v.Indices[i] = static_cast<float>(bone - sums.begin());
                v.Weights[i] = *bone;
                *bone = 0;
            }
            if (total <= 0)
                return false;
            for (auto &weight : v.Weights)
                weight /= total;
            return true;
        }

        void Bind(Vertex &v, unsigned index, const std::vector<Link> &links) const
        {
            // 沿用基础网格的解剖分区，服装按三个对应顶点插值，避免手腕与腰、袖子与胸口串绑。
            std::array<float, Joints> sums{};
            auto add = [&](unsigned i, float factor)
            {
                auto &skin = Weights.at(i);
                for (int k = 0; k < 4; ++k)
                    sums.at(skin.Bone[k]) += skin.Weight[k] * factor;
            };
            if (links.empty())
                add(index, 1);
            else
            {
                auto &binding = links.at(index);
                for (int i = 0; i < 3; ++i)
                    if (binding.Weight[i] > 0)
                        add(binding.Index[i], binding.Weight[i]);
            }
            if (SetWeights(v, sums))
                return;
            // 少数鞋底等辅助点没有基础权重，就近固定到关节。
            auto distance = [&](Vector3 p)
            {
                return sim::LengthSquared(sim::operator-(v.Position, p));
            };
            auto nearest = std::min_element(Rest.begin(), Rest.begin() + Joints,
                                            [&](auto a, auto b)
                                            {
                                                return distance(a) < distance(b);
                                            });
            v.Attach(int(nearest - Rest.begin()));
        }

        void SetMesh(NativeSceneRenderer &renderer, std::span<const Vertex> vertices) const
        {
            auto &m = *renderer.Mesh;
            renderer.Source.Skinned = true;
            Parameter update;
            update.Name = "m_UpdateWhenOffscreen";
            update.Number = 1;
            renderer.Source.Settings.Children.insert(renderer.Source.Settings.Children.begin(), update);
            renderer.Bones = Bones;
            m.BindPoses.clear();
            for (auto b : Bones)
                m.BindPoses.push_back(b->InverseWorldMatrix());
            m.Channels = {{0, 0, 0, 0, 3},  {1, 0, 12, 0, 3},  {2, 0, 24, 0, 4},
                          {4, 0, 40, 0, 2}, {12, 0, 48, 0, 4}, {13, 0, 64, 0, 4}};
            m.StreamOffsets = {0};
            m.StreamStrides = {sizeof(Vertex)};
            m.VertexCount = int(vertices.size());
            m.VertexBytes.resize(vertices.size_bytes());
            std::memcpy(m.VertexBytes.data(), vertices.data(), vertices.size_bytes());
        }
    };
}
