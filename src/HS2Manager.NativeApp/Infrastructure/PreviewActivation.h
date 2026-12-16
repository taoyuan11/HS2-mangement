#pragma once
#include <filesystem>
#include <functional>
#include <windows.h>

namespace hs2::ui
{
    class PreviewActivation
    {
    public:
        using Receiver = std::function<bool(std::filesystem::path)>;

        PreviewActivation() = default;
        ~PreviewActivation();
        PreviewActivation(const PreviewActivation &) = delete;
        PreviewActivation &operator=(const PreviewActivation &) = delete;
        void Listen(const std::filesystem::path &data, Receiver receive);
        static bool Forward(const std::filesystem::path &data, const std::filesystem::path &source);

    private:
        HWND channel_{};
        Receiver receiver_;
    };
}
