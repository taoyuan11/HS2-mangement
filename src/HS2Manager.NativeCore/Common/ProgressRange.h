#pragma once
#include "Common/Core.h"
#include <algorithm>
#include <utility>

namespace hs2
{
    inline double ProgressFraction(WorkProgress const &work)
    {
        return work.Total > 0 ? std::clamp(double(work.Completed) / work.Total, 0.0, 1.0) : 0.0;
    }

    // 把各阶段独立计数的工作量映射到整体进度（千分比）。总量未知时停在阶段起点。
    inline Progress ProgressRange(Progress report, int begin, int end)
    {
        if (!report)
            return {};
        return [report = std::move(report), begin, end](WorkProgress const &part)
        {
            int offset = static_cast<int>((end - begin) * ProgressFraction(part));
            report({begin + offset, 1000, part.Message});
        };
    }
}
