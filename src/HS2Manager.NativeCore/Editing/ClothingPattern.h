#pragma once
#include <array>
#include <string>
#include <string_view>
#include <optional>

namespace hs2
{
    inline constexpr std::array<std::string_view, 8> ClothingNames{
        "ClothesTop", "ClothesBot", "ClothesBra", "ClothesShorts",
        "ClothesGloves", "ClothesPantyhose", "ClothesSocks", "ClothesShoes"};

    struct ClothingPattern
    {
        int Slot, Zone;

        std::string Property() const
        {
            return "outfit.ChaFileClothes." + std::string(ClothingNames.at(Slot)) + "Pattern" + std::to_string(Zone);
        }

        static std::optional<ClothingPattern> Parse(std::string_view name)
        {
            constexpr std::string_view prefix = "outfit.ChaFileClothes.";
            if (!name.starts_with(prefix))
                return {};
            name.remove_prefix(prefix.size());
            if (name.empty() || name.back() < '0' || name.back() > '2')
                return {};
            int zone = name.back() - '0';
            name.remove_suffix(1);
            if (!name.ends_with("Pattern"))
                return {};
            name.remove_suffix(7);
            for (int i = 0; i < int(ClothingNames.size()); ++i)
                if (ClothingNames[i] == name)
                    return ClothingPattern{i, zone};
            return {};
        }
    };
}
