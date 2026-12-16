#include "Infrastructure/PreviewActivation.h"
#include "Infrastructure/DataLocation.h"
#include <array>
#include <string_view>
#include <system_error>
#include <winrt/base.h>

namespace hs2::ui
{
    namespace
    {
        constexpr wchar_t ClassName[] = L"HS2Manager.PreviewActivation.v1";
        constexpr ULONG_PTR PreviewFile = 0x31533248;

        // 仅同一安装路径、同一用户的程序副本之间传递单个路径。接收端从不解释命令行或启动程序。
        bool SameApplication(HWND window)
        {
            DWORD pid{};
            if (!window || !GetWindowThreadProcessId(window, &pid) || pid == GetCurrentProcessId())
                return false;
            wchar_t name[64]{};
            if (!GetClassNameW(window, name, 64) || wcscmp(name, ClassName))
                return false;
            winrt::handle peer(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
            if (!peer)
                return false;
            auto user = [](HANDLE process, void *buffer) -> PSID
            {
                winrt::handle token;
                DWORD size{};
                if (OpenProcessToken(process, TOKEN_QUERY, token.put()) &&
                    GetTokenInformation(token.get(), TokenUser, buffer, sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE, &size))
                    return static_cast<TOKEN_USER *>(buffer)->User.Sid;
                return nullptr;
            };
            alignas(TOKEN_USER) BYTE left[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]{}, right[sizeof(left)]{};
            auto us = user(GetCurrentProcess(), left), them = user(peer.get(), right);
            if (!us || !them || !EqualSid(us, them))
                return false;
            std::wstring current(32768, 0), remote(32768, 0);
            DWORD a = static_cast<DWORD>(current.size()), b = static_cast<DWORD>(remote.size());
            return QueryFullProcessImageNameW(GetCurrentProcess(), 0, current.data(), &a) &&
                   QueryFullProcessImageNameW(peer.get(), 0, remote.data(), &b) && a == b &&
                   CompareStringOrdinal(current.data(), a, remote.data(), b, TRUE) == CSTR_EQUAL;
        }

        LRESULT CALLBACK Dispatch(HWND channel, UINT type, WPARAM sender, LPARAM payload) noexcept
        {
            if (type == WM_NCCREATE)
                SetWindowLongPtrW(channel, GWLP_USERDATA,
                                  reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW *>(payload)->lpCreateParams));
            if (type != WM_COPYDATA)
                return DefWindowProcW(channel, type, sender, payload);
            auto receiver = reinterpret_cast<PreviewActivation::Receiver *>(GetWindowLongPtrW(channel, GWLP_USERDATA));
            auto data = reinterpret_cast<const COPYDATASTRUCT *>(payload);
            try
            {
                if (!receiver || !data || data->dwData != PreviewFile || !data->lpData || !data->cbData ||
                    data->cbData % sizeof(wchar_t) || data->cbData > 32767 * sizeof(wchar_t) ||
                    !SameApplication(reinterpret_cast<HWND>(sender)))
                    return FALSE;
                std::wstring_view path(static_cast<const wchar_t *>(data->lpData), data->cbData / sizeof(wchar_t));
                if (path.find(L'\0') != path.npos || !fs::path(path).is_absolute())
                    return FALSE;
                // 文件和压缩包仍须通过 TemporaryPreviewSession 的格式、大小与权限检查。
                return (*receiver)(fs::path(path));
            }
            catch (...)
            {
                return FALSE;
            }
        }

        HWND CreateChannel(const wchar_t *name, PreviewActivation::Receiver *receiver)
        {
            WNDCLASSW wc{};
            wc.lpfnWndProc = Dispatch;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpszClassName = ClassName;
            if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
                return nullptr;
            return CreateWindowExW(0, ClassName, name, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, receiver);
        }
    }

    void PreviewActivation::Listen(const fs::path &data, Receiver receive)
    {
        receiver_ = std::move(receive);
        channel_ = CreateChannel(LibraryMutexName(data).c_str(), &receiver_);
        if (!channel_)
            throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "Preview activation");
    }

    PreviewActivation::~PreviewActivation()
    {
        if (channel_)
            DestroyWindow(channel_);
    }

    bool PreviewActivation::Forward(const fs::path &data, const fs::path &source)
    {
        if (!source.is_absolute() || source.native().size() > 32767)
            return false;
        auto receiver = FindWindowExW(HWND_MESSAGE, nullptr, ClassName, LibraryMutexName(data).c_str());
        if (!SameApplication(receiver))
            return false;
        DWORD pid{};
        GetWindowThreadProcessId(receiver, &pid);
        AllowSetForegroundWindow(pid);
        auto sender = CreateChannel(nullptr, nullptr);
        if (!sender)
            return false;
        COPYDATASTRUCT request{PreviewFile, static_cast<DWORD>(source.native().size() * sizeof(wchar_t)),
                               const_cast<wchar_t *>(source.c_str())};
        DWORD_PTR accepted{};
        auto delivered = SendMessageTimeoutW(receiver, WM_COPYDATA, reinterpret_cast<WPARAM>(sender),
                                             reinterpret_cast<LPARAM>(&request),
                                             SMTO_BLOCK | SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 3000, &accepted);
        DestroyWindow(sender);
        return delivered && accepted;
    }
}
