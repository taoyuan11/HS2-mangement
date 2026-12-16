#include "Serialization/AccessoryData.h"
#include <windows.h>
#include <shlwapi.h>
#include <xmllite.h>
#include <wrl/client.h>

namespace hs2
{
    std::vector<AccessoryAttributes> ReadExtraAccessories(std::string_view text, std::stop_token cancellation)
    {
        std::vector<AccessoryAttributes> slots;
        if (text.empty())
            return slots;
        auto Require = [](bool valid, const char *reason)
        {
            if (!valid)
                throw std::runtime_error(reason);
        };
        Require(text.size() <= 4 * 1024 * 1024, "扩展配饰 XML 长度超限。");
        using Microsoft::WRL::ComPtr;
        ComPtr<IStream> input;
        input.Attach(
            SHCreateMemStream(reinterpret_cast<const BYTE *>(text.data()), static_cast<UINT>(text.size())));
        Require(input.Get() != nullptr, "配饰 XML 内存不足。");
        ComPtr<IXmlReader> xml;
        auto check = [&](HRESULT code)
        {
            Require(SUCCEEDED(code), "配饰 XML 格式无效或含禁止的 DTD。");
        };
        check(CreateXmlReader(__uuidof(IXmlReader), reinterpret_cast<void **>(xml.GetAddressOf()), nullptr));
        check(xml->SetProperty(XmlReaderProperty_DtdProcessing, DtdProcessing_Prohibit));
        check(xml->SetInput(input.Get()));
        XmlNodeType type;
        HRESULT status;
        int depth = 0;
        std::size_t nodes = 0;
        while ((status = xml->Read(&type)) == S_OK)
        {
            CheckCancelled(cancellation);
            Require(++nodes <= 100000 && depth <= 64, "配饰 XML 复杂度超限。");
            if (type == XmlNodeType_DocumentType)
                throw std::runtime_error("配饰 XML 禁止 DTD。");
            if (type == XmlNodeType_EndElement)
            {
                depth--;
                continue;
            }
            if (type != XmlNodeType_Element)
                continue;
            const wchar_t *name = nullptr;
            UINT length = 0;
            check(xml->GetLocalName(&name, &length));
            bool accessory = depth == 1 && std::wstring_view(name, length) == L"accessory";
            bool empty = xml->IsEmptyElement();
            if (!empty)
                depth++;
            if (!accessory)
                continue;
            Require(slots.size() < 236, "扩展配饰数量超限。");
            auto &attributes = slots.emplace_back();
            if (xml->MoveToFirstAttribute() == S_OK)
            {
                do
                {
                    const wchar_t *key = nullptr, *value = nullptr;
                    UINT ks = 0, vs = 0;
                    check(xml->GetLocalName(&key, &ks));
                    check(xml->GetValue(&value, &vs));
                    attributes[Utf8(fs::path(std::wstring(key, ks)))] = Utf8(fs::path(std::wstring(value, vs)));
                } while (xml->MoveToNextAttribute() == S_OK);
                check(xml->MoveToElement());
            }
        }
        check(status);
        Require(depth == 0, "配饰 XML 结束元素无效。");
        return slots;
    }

    std::map<int, std::string> AccessoryNames(const MessagePack &rows)
    {
        if (rows.Type != MessagePack::Kind::Array || rows.Children.size() > 256)
            return {};
        std::map<int, std::string> names;
        for (const auto &row : rows.Children)
        {
            const auto &v = row.Children;
            if (row.Type != MessagePack::Kind::Array || v.size() != 8 ||
                !std::holds_alternative<bool>(v[0].ScalarValue) || std::get<bool>(v[0].ScalarValue) ||
                !std::holds_alternative<std::string>(v[4].ScalarValue))
                continue;
            auto slot = v[1].Integer();
            if (slot < 0 || slot > 255)
                continue;
            auto [i, fresh] = names.try_emplace(int(slot), v[4].Text());
            if (!fresh || i->second.size() > 1024 || i->second == "Empty")
                i->second.clear();
        }
        return names;
    }
}
