#pragma once
#include "Character/CharacterDefinition.h"
#include <array>

namespace hs2::independent
{
    // 只缓存当前人物绑定姿势下的稀疏支撑点。每帧从本帧骨骼重建后颈、背部及上臂边界。
    class HairSupport
    {
        struct Point
        {
            std::array<Vector3, 4> Local{};
            std::array<float, 4> Weight{};
            std::array<unsigned, 4> Joint{};
            std::array<int, 4> Influence{-1, -1, -1, -1};
            int Driver = -1;
            float Mobility = 0;
        };

        struct Driver
        {
            NativeSceneNode *Node = nullptr;
            int Parent = -1;
            float Radius = 0;
            float Drop = 0;
        };

        NativeSceneNode *neck_ = nullptr, *head_ = nullptr;
        std::vector<NativeSceneNode *> joints_;
        std::vector<Matrix4x4> transforms_;
        std::vector<Point> skin_, locks_;
        std::vector<Driver> drivers_;
        std::vector<float> clearance_, correction_, targets_;

    public:
        void Bind(const NativeCharacterScene &scene);
        void Resolve(bool liftingArm = false);

        size_t Samples() const
        {
            return locks_.size();
        }
    };
}
