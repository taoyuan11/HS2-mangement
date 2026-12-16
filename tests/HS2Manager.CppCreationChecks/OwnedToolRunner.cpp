#include "Tools/OwnedToolProcess.h"
#include <algorithm>
#include <iostream>

int wmain(int argc, wchar_t **argv)
{
    if (argc < 5)
        return 2;
    try
    {
        std::vector<std::wstring> arguments;
        for (int i = 5; i < argc; ++i)
            arguments.emplace_back(argv[i]);
        // 隐藏控制台仍可能弹出游戏窗口，隔离的 Unity 游戏副本必须以批处理模式启动。
        if (std::filesystem::path(argv[1]).filename() != L"HoneySelect2.exe" ||
            std::find(arguments.begin(), arguments.end(), L"-batchmode") == arguments.end() ||
            std::find(arguments.begin(), arguments.end(), L"-silent-crashes") == arguments.end())
            throw std::invalid_argument("Game checks require HoneySelect2.exe -batchmode -silent-crashes");
        return hs2::RunOwnedTool(argv[1], arguments, argv[2], std::chrono::seconds(std::stoi(argv[4])), argv[3]);
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
