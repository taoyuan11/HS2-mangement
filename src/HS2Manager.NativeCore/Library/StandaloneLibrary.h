#pragma once
#include "Common/Core.h"

namespace hs2
{
    struct ResourceContext
    {
        fs::path Library, Builtin;
        static ResourceContext Resolve(AppSettings &settings, const fs::path &data, const fs::path &runtime);
        static void PrepareApplication(AppSettings &settings, CardRepository &repository, const fs::path &data,
                                       const fs::path &runtime);
        static bool Initialized(const fs::path &library);
        static bool Installation(const fs::path &directory);
        static bool InsideInstallation(fs::path directory);
        static std::string PendingSummary(const CardRepository &repository);
        void Initialize(const fs::path &data, const fs::path &source = {}) const;
        void VerifyResources(std::stop_token token = {}) const;
        void Migrate(CardRepository &repository, const fs::path &source, Progress progress = {},
                     std::stop_token token = {}) const;
    };
}
