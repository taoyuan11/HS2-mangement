#include <cstdio>

// 旧的命令行或 MCP 配置仍可能启动这个文件。只向标准错误说明原因，不读取配置或输入。
int main()
{
    std::fputs("HS2Agent 已停止提供服务。请使用 HS2Manager.exe 中的创作工作台。\n", stderr);
    return 1;
}
