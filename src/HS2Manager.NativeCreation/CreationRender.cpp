#include "SharedAssets.h"
#include "CreationRender.h"
#include "Pipeline/NativeFramePipeline.h"
#include "Runtime/CharacterRuntime.h"
#include "Images/ImageFiles.h"
#include <cmath>
#include <map>
#include <set>

namespace hs2::creation
{
    namespace
    {
        constexpr float RadiansPerDegree = .0174532925199433f;

        struct ViewCameraAdjustments
        {
            std::optional<float> Yaw, Pitch, FieldOfView;
            float Zoom = 1, HorizontalOffset = 0, VerticalOffset = 0;
        };

        std::map<std::string, ViewCameraAdjustments> ReadViewCameras(const Json &cameras,
                                                                     const std::set<std::string> &views)
        {
            if (!cameras.is_object())
                throw std::invalid_argument("view_cameras 必须是按视图名称索引的对象");
            std::map<std::string, ViewCameraAdjustments> result;
            for (const auto &[view, fields] : cameras.items())
            {
                if (!views.contains(view) || !fields.is_object() || fields.empty())
                    throw std::invalid_argument("view_cameras 必须使用本次渲染视图及非空参数对象");
                auto &camera = result[view];
                for (const auto &[field, value] : fields.items())
                {
                    if (!value.is_number())
                        throw std::invalid_argument("view_cameras 参数必须为数值");
                    auto number = value.get<float>();
                    auto limit = [&](float minimum, float maximum)
                    {
                        if (!std::isfinite(number) || number < minimum || number > maximum)
                            throw std::invalid_argument("view_cameras." + view + "." + field + " 超出允许范围");
                        return number;
                    };
                    if (field == "yaw")
                        camera.Yaw = limit(-180, 180);
                    else if (field == "pitch")
                        camera.Pitch = limit(-75, 75);
                    else if (field == "field_of_view")
                        camera.FieldOfView = limit(10, 90);
                    else if (field == "zoom")
                        camera.Zoom = limit(.2f, 5);
                    else if (field == "horizontal_offset")
                        camera.HorizontalOffset = limit(-1, 1);
                    else if (field == "vertical_offset")
                        camera.VerticalOffset = limit(-1, 1);
                    else
                        throw std::invalid_argument("未知 view_cameras 参数 " + field);
                }
            }
            return result;
        }
    }

    Json RenderCharacter(const fs::path &game, const fs::path &data, const fs::path &runtimeDirectory,
                         const CharacterDocument &document, const Json &args, const fs::path &output,
                         PreviewResources resources, std::stop_token token)
    {
        return CharacterRenderBatch(game, data, runtimeDirectory, std::move(resources))
            .Render(document, args, output, token);
    }

    CharacterRenderBatch::CharacterRenderBatch(const fs::path &game, const fs::path &data, const fs::path &runtime,
                                               PreviewResources resources)
        : service_(game, data, runtime / "classdata.tpk", std::move(resources)), runtimeDirectory_(runtime)
    {
    }

    Json CharacterRenderBatch::Render(const CharacterDocument &document, const Json &args, const fs::path &output,
                                      std::stop_token token)
    {
        auto views = args.value("views", Json::array({"front", "side", "back", "face"}));
        if (!views.is_array() || views.empty() || views.size() > 6)
            throw std::invalid_argument("视图数量必须为 1 到 6");
        const std::set<std::string> validViews{"front", "side", "back", "face", "face_side", "three_quarter"};
        std::set<std::string> seenViews;
        for (const auto &value : views)
        {
            auto view = value.get<std::string>();
            if (!validViews.contains(view))
                throw std::invalid_argument("未知视图");
            if (!seenViews.insert(view).second)
                throw std::invalid_argument("视图不能重复");
        }
        auto viewCameras = ReadViewCameras(args.value("view_cameras", Json::object()), seenViews);
        const auto fixedCameras = args.value("fixed_cameras", Json::object());
        if (args.contains("fixed_cameras"))
            for (const auto &view : seenViews)
                if (!fixedCameras.contains(view))
                    throw std::invalid_argument("CAMERA_REFERENCE_MISSING：参考渲染缺少视图 " + view);
        CardRecord card;
        card.Path = Utf8(document.SourcePath());
        card.Sex = document.Sex();
        CharacterPreviewVisibility visibility;
        visibility.Clothing = args.value("clothing_state", 0);
        prepared_ =
            service_.Prepare(card, &document, visibility, {}, token, false, prepared_.Scene ? &prepared_ : nullptr);
        NativeCharacterRuntime runtime(prepared_.Scene, prepared_.Assets, runtimeDirectory_ / "native/win-x64");
        runtime.Update(0);
        float sampleTime = args.value("sample_time", 0.f);
        if (!std::isfinite(sampleTime) || sampleTime < 0 || sampleTime > 5)
            throw std::invalid_argument("sample_time 必须介于 0 到 5 秒");
        for (float time = 1.f / 30; time <= sampleTime; time += 1.f / 30)
        {
            CheckCancelled(token);
            runtime.Update(time);
        }
        PoseCharacterFace(*prepared_.Scene, 1);
        NativeFrameOptions options;
        options.StaticReference = true;
        auto background = args.value("background", "game");
        if (background != "game" && background != "neutral")
            throw std::invalid_argument("background 必须为 game/neutral");
        if (background == "neutral")
        {
            options.UseGameBackground = false;
            options.Background = Vector4{.72f, .72f, .72f, 1};
        }
        auto side = args.value("side", "right");
        if (side != "left" && side != "right")
            throw std::invalid_argument("side 必须为 left/right");
        NativeFramePipeline pipeline(graphics_, *prepared_.Scene, *prepared_.Assets, options);
        Vector3 lo{INFINITY, INFINITY, INFINITY}, hi{-INFINITY, -INFINITY, -INFINITY};
        Vector3 faceLo = lo, faceHi = hi;
        for (auto &renderer : prepared_.Scene->Renderers)
            if (renderer->Visible() && renderer->HasGeometry())
            {
                // Unity 的保守蒙皮包围盒可能远大于可见人物；用实际形变顶点取景。
                auto deformed = renderer->Deform();
                auto world = renderer->Node->WorldMatrix();
                for (auto &vertex : deformed.Positions)
                {
                    auto point = TransformPoint(vertex, world);
                    if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z))
                        throw std::runtime_error("形变产生非有限坐标");
                    lo = {(std::min)(lo.x, point.x), (std::min)(lo.y, point.y), (std::min)(lo.z, point.z)};
                    hi = {(std::max)(hi.x, point.x), (std::max)(hi.y, point.y), (std::max)(hi.z, point.z)};
                    if (renderer->Node->Name == "o_head" || renderer->Role == "head")
                    {
                        faceLo = {(std::min)(faceLo.x, point.x), (std::min)(faceLo.y, point.y),
                                  (std::min)(faceLo.z, point.z)};
                        faceHi = {(std::max)(faceHi.x, point.x), (std::max)(faceHi.y, point.y),
                                  (std::max)(faceHi.z, point.z)};
                    }
                }
            }
        if (!std::isfinite(lo.y) || hi.y <= lo.y)
            throw std::runtime_error("人物没有可渲染几何");
        if (!framing_)
            framing_ = Bounds{lo, hi, faceLo, faceHi};
        else
        {
            lo = framing_->Min;
            hi = framing_->Max;
            faceLo = framing_->FaceMin;
            faceHi = framing_->FaceMax;
        }
        int width = (std::clamp)(args.value("width", 512), 128, 2048);
        int height = (std::clamp)(args.value("height", 640), 128, 2048);
        auto directory = output;
        fs::create_directories(directory);
        Json images = Json::array();
        for (const auto &v : views)
        {
            CheckCancelled(token);
            auto view = v.get<std::string>();
            auto adjustment = viewCameras.find(view);
            auto custom = adjustment == viewCameras.end() ? ViewCameraAdjustments{} : adjustment->second;
            NativeRenderCamera camera;
            Json cameraReport;
            if (fixedCameras.contains(view))
            {
                cameraReport = fixedCameras.at(view);
                const auto position = cameraReport.at("position").get<std::array<float, 3>>();
                const auto target = cameraReport.at("target").get<std::array<float, 3>>();
                camera.Position = {position[0], position[1], position[2]};
                camera.Target = {target[0], target[1], target[2]};
                camera.FieldOfView = cameraReport.at("field_of_view").get<float>();
                camera.Far = cameraReport.at("far_plane").get<float>();
            }
            else
            {
                float angle = view == "side" || view == "face_side" ? (side == "left" ? -1.5707963f : 1.5707963f)
                              : view == "back"                      ? 3.1415926f
                              : view == "three_quarter"             ? .7853982f
                                                                    : 0.f;
                if (custom.Yaw)
                    angle = *custom.Yaw * RadiansPerDegree;
                float pitch = custom.Pitch.value_or(0.f) * RadiansPerDegree;
                float sinYaw = std::sin(angle), cosYaw = std::cos(angle);
                float sinPitch = std::sin(pitch), cosPitch = std::cos(pitch);
                camera.Target = {(lo.x + hi.x) * .5f, (lo.y + hi.y) * .5f, (lo.z + hi.z) * .5f};
                bool closeup = view == "face" || view == "face_side";
                Vector3 dimensions{hi.x - lo.x, hi.y - lo.y, hi.z - lo.z};
                if (closeup)
                {
                    if (!std::isfinite(faceLo.y))
                        throw std::runtime_error("无法定位头部几何");
                    camera.Target = {(faceLo.x + faceHi.x) * .5f, (faceLo.y + faceHi.y) * .5f,
                                     (faceLo.z + faceHi.z) * .5f};
                    dimensions = {faceHi.x - faceLo.x, faceHi.y - faceLo.y, faceHi.z - faceLo.z};
                }
                float size = dimensions.y, span = (std::max)(dimensions.x, dimensions.z), depth = dimensions.z;
                if (closeup)
                {
                    size *= 1.25f;
                    span = (view == "face_side" ? dimensions.z : dimensions.x) * 1.25f;
                    depth = view == "face_side" ? dimensions.x : dimensions.z;
                }
                if (custom.Yaw || custom.Pitch)
                {
                    // Project the bounds onto the tilted camera axes before choosing the viewing distance.
                    float padding = closeup ? 1.25f : 1.f;
                    float forwardSpan = std::abs(sinYaw) * dimensions.x + std::abs(cosYaw) * dimensions.z;
                    size = (cosPitch * dimensions.y + std::abs(sinPitch) * forwardSpan) * padding;
                    span = (std::abs(cosYaw) * dimensions.x + std::abs(sinYaw) * dimensions.z) * padding;
                    depth = std::abs(sinPitch) * dimensions.y + cosPitch * forwardSpan;
                }
                camera.FieldOfView = custom.FieldOfView.value_or(args.value("field_of_view", 35.f));
                if (!std::isfinite(camera.FieldOfView) || camera.FieldOfView < 10 || camera.FieldOfView > 90)
                    throw std::invalid_argument("视角必须介于 10 和 90 度");
                float distance =
                    (std::max)(size, span * height / width) / (2 * std::tan(camera.FieldOfView * .008726646f)) * 1.12f +
                    depth * .5f;
                float zoom = args.value("zoom", 1.f), offset = args.value("vertical_offset", 0.f);
                if (!std::isfinite(zoom) || zoom < .2f || zoom > 5 || !std::isfinite(offset) || std::abs(offset) > 10)
                    throw std::invalid_argument("封面取景参数超出范围");
                if (closeup)
                {
                    float faceZoom = args.value("face_zoom", 1.f), faceOffset = args.value("face_vertical_offset", 0.f);
                    if (!std::isfinite(faceZoom) || faceZoom < .5f || faceZoom > 2.5f || !std::isfinite(faceOffset) ||
                        std::abs(faceOffset) > .5f)
                        throw std::invalid_argument(
                            "face_zoom 需介于 0.5 到 2.5，face_vertical_offset 需介于 -0.5 到 0.5");
                    // 头部网格还包含后脑和颈部；允许将五官对照中心移至眉眼到下颌区域。
                    zoom *= faceZoom;
                    offset += faceOffset * dimensions.y;
                }
                distance /= zoom * custom.Zoom;
                camera.Target.y += offset;
                float panRight = custom.HorizontalOffset * dimensions.y, panUp = custom.VerticalOffset * dimensions.y;
                camera.Target.x -= cosYaw * panRight + sinYaw * sinPitch * panUp;
                camera.Target.y += cosPitch * panUp;
                camera.Target.z += sinYaw * panRight - cosYaw * sinPitch * panUp;
                camera.Position = {camera.Target.x + sinYaw * cosPitch * distance,
                                   camera.Target.y + sinPitch * distance,
                                   camera.Target.z + cosYaw * cosPitch * distance};
                if (adjustment != viewCameras.end())
                    camera.IncludeBounds({(lo.x + hi.x) * .5f, (lo.y + hi.y) * .5f, (lo.z + hi.z) * .5f},
                                         {(hi.x - lo.x) * .5f, (hi.y - lo.y) * .5f, (hi.z - lo.z) * .5f});
                cameraReport = {{"field_of_view", camera.FieldOfView},
                                {"side", side},
                                {"target", {camera.Target.x, camera.Target.y, camera.Target.z}},
                                {"position", {camera.Position.x, camera.Position.y, camera.Position.z}},
                                {"far_plane", camera.Far},
                                {"distance", distance}};
                if (adjustment != viewCameras.end())
                {
                    cameraReport["yaw"] = custom.Yaw.value_or(angle / RadiansPerDegree);
                    cameraReport["pitch"] = custom.Pitch.value_or(0.f);
                    cameraReport["view_adjustments"] = args.at("view_cameras").at(view);
                }
            }
            pipeline.ResetHistory();
            auto &frame = pipeline.Draw(camera, width, height, sampleTime);
            auto pixels = graphics_.Readback(frame.Texture.Get());
            std::set<std::uint32_t> colors;
            for (size_t p = 0; p < pixels.size(); p += 4)
            {
                pixels[p + 3] = 255;
                if (colors.size() < 64)
                    colors.insert((pixels[p] << 16) | (pixels[p + 1] << 8) | pixels[p + 2]);
            }
            if (colors.size() < 64)
                throw std::runtime_error("渲染结果为空或缺少有效颜色");
            auto imagePath = directory / Path(view + ".png");
            SavePng(imagePath, width, height, pixels);
            images.push_back(
                {{"path", Utf8(imagePath)}, {"mime_type", "image/png"}, {"view", view}, {"camera", cameraReport}});
        }
        Json result{{"images", images},
                    {"diagnostics", prepared_.Scene->Diagnostics},
                    {"width", width},
                    {"height", height},
                    {"background", background},
                    {"clothing_state", visibility.Clothing},
                    {"sample_time", sampleTime}};
        return result;
    }
}
