#pragma once
#include "Character/CharacterPreparation.h"
#include "Device/GraphicsDevice.h"

namespace hs2::creation
{
    // One worker and one resource set. The first document sets the framing for its slider variants.
    class CharacterRenderBatch
    {
    public:
        CharacterRenderBatch(const fs::path &game, const fs::path &data, const fs::path &runtime,
                             PreviewResources resources);
        Json Render(const CharacterDocument &document, const Json &args, const fs::path &output, std::stop_token token);

    private:
        struct Bounds
        {
            Vector3 Min, Max, FaceMin, FaceMax;
        };

        NativeCharacterService service_;
        fs::path runtimeDirectory_;
        GraphicsDevice graphics_;
        PreparedCharacter prepared_;
        std::optional<Bounds> framing_;
    };
}
