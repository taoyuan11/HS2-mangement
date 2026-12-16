#pragma once
#include "Common/Core.h"

namespace hs2::ui
{
    inline bool LibraryItem(const CardRecord &card)
    {
        return card.Status == CardStatus::Valid || card.Status == CardStatus::ImageOnly;
    }

    inline bool LibraryIssue(const CardRecord &card)
    {
        return !LibraryItem(card) || card.Availability != FileAvailability::Available;
    }

    inline bool CanRenderCharacter(const CardRecord &card)
    {
        return card.Status == CardStatus::Valid && card.Availability == FileAvailability::Available;
    }
}
