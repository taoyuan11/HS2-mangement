#pragma once
#include "Common/Core.h"

namespace hs2
{
    // Only probe the configured migration source. Import always requires an explicit choice.
    bool CanOfferMakerImport(const fs::path &source, const fs::path &library);
    void ImportMakerResources(const fs::path &source, const fs::path &library, Progress progress = {},
                              std::stop_token cancellation = {});
}
