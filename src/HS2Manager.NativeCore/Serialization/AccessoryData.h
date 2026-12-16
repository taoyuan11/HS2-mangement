#pragma once
#include "Common/Core.h"
#include <map>

namespace hs2
{
    using AccessoryAttributes = std::map<std::string, std::string>;
    // XML 中的空槽也占用一个编号。第一个节点对应标准二十槽之后的第一个扩展槽。
    std::vector<AccessoryAttributes> ReadExtraAccessories(std::string_view text, std::stop_token cancellation);
    std::map<int, std::string> AccessoryNames(const MessagePack &rows);
}
