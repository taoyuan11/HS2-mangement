#include "Preview/NativePreview.h"
#include "Character/CharacterFraming.h"
#include "Common/ProgressRange.h"
#include "Editor/NativeEditor.h"
#include <Shobjidl.h>
#include <cmath>
#include <fstream>
#include <microsoft.ui.xaml.media.dxinterop.h>
#include <winrt/Microsoft.UI.Input.h>
using namespace winrt;
using namespace winrt::Microsoft::UI::Xaml;
using namespace winrt::Microsoft::UI::Xaml::Controls;

namespace hs2::ui
{
    namespace
    {
        constexpr double Pi = 3.14159265358979323846;

        std::string JoinLines(std::vector<std::string> const &lines)
        {
            std::string result;
            for (auto const &line : lines)
            {
                if (!result.empty())
                    result += '\n';
                result += line;
            }
            return result;
        }
    } // 命名空间

    std::shared_ptr<NativePreview> NativePreview::Create(std::shared_ptr<NativeWindow> const &owner)
    {
        auto self = std::shared_ptr<NativePreview>(new NativePreview(owner));
        self->Initialize();
        return self;
    }

    NativePreview::NativePreview(std::shared_ptr<NativeWindow> const &owner) : owner_(owner)
    {
    }

    NativePreview::~NativePreview()
    {
        Stop();
    }

    void NativePreview::Initialize()
    {
        auto owner = owner_.lock();
        std::weak_ptr<NativePreview> weak = shared_from_this();
        auto queue = owner->dispatcher_;
        auto epoch = ++epoch_;
        auto delivery = delivery_ = std::make_shared<PreviewReadyDelivery>();
        PreviewCallbacks callbacks;
        callbacks.PrepareView =
            [weak, queue, epoch](uint64_t generation, NativeRendererBounds body, NativeRendererBounds face)
        {
            queue.TryEnqueue(
                [weak, epoch, generation, body, face]
                {
                    if (auto self = weak.lock())
                        if (self->epoch_ == epoch && self->generation_ == generation && self->panel_ && self->worker_)
                        {
                            self->UpdateBounds(body, face);
                            self->first_ = false;
                            self->worker_->ConfirmView(generation, self->camera_);
                        }
                });
        };
        callbacks.Ready = [weak, queue, epoch, delivery](PreviewReady result)
        {
            if (!delivery->Publish(std::move(result)))
                return;
            if (!queue.TryEnqueue(
                    [weak, epoch, delivery]()
                    {
                        auto ready = delivery->Take();
                        if (!ready)
                            return;
                        auto &result = *ready;
                        if (auto self = weak.lock())
                            if (auto owner = self->owner_.lock())
                                if (self->epoch_ == epoch && self->generation_ == result.Generation && self->panel_)
                                {
                                    try
                                    {
                                        check_hresult(
                                            self->panel_.as<ISwapChainPanelNative>()->SetSwapChain(result.Chain.Get()));
                                        if (self->editor_ && owner->editor_)
                                            owner->editor_->Definition(result.Definition);
                                        self->body_ = result.Body;
                                        self->face_ = result.Face;
                                        self->Motions(result);
                                        owner->model_->Put(L"PreviewProgress", 100.0);
                                        owner->model_->Put(L"PreviewBusy", false);
                                        owner->model_->Put(L"CanControlPreview", true);
                                        if (owner->temporaryPreview_)
                                            result.Diagnostics.insert(result.Diagnostics.end(),
                                                                      owner->temporaryPreview_->Warnings.begin(),
                                                                      owner->temporaryPreview_->Warnings.end());
                                        owner->model_->Text(L"PreviewWarnings", JoinLines(result.Diagnostics));
                                        owner->model_->Put(L"HasPreviewWarnings", !result.Diagnostics.empty() ||
                                                                                       !owner->model_->String(L"PreviewResources").empty());
                                    }
                                    catch (hresult_error const &e)
                                    {
                                        owner->model_->Put(L"PreviewBusy", false);
                                        owner->model_->Text(L"PreviewError", to_string(e.message()));
                                        owner->model_->Put(L"HasPreviewError", true);
                                    }
                                }
                    }))
                delivery->Close();
        };
        callbacks.Resources = [weak, queue, epoch](uint64_t generation, const std::vector<ResourceResolution> &resources)
        {
            int originals = 0, manual = 0, named = 0, substitutes = 0, missing = 0, hidden = 0, partial = 0;
            std::vector<std::string> issues, matches;
            for (auto &r : resources)
            {
                const bool model = r.Role != "texture" && r.Role != "plugin";
                if (model && r.Display == ResourceDisplay::Original)
                    ++originals;
                if (model && r.Display == ResourceDisplay::Named)
                    ++named;
                if (model && r.Display == ResourceDisplay::Manual)
                    ++manual;
                if (model && r.Display == ResourceDisplay::Substitute)
                    ++substitutes;
                if (r.State == ResourceState::UnsupportedPlugin || r.Display == ResourceDisplay::Partial)
                    ++partial;
                if (r.Display == ResourceDisplay::Hidden)
                    ++hidden;
                if (r.Missing())
                    ++missing;
                auto &group = r.Missing() || r.Display == ResourceDisplay::NotShown ||
                                  r.State == ResourceState::UnsupportedPlugin || r.Display == ResourceDisplay::Partial
                                  ? issues : matches;
                group.push_back("\n" + (r.Original.Guid.empty() ? "" : r.Original.Guid + "\n") + r.Detail() + "\n");
            }
            auto summary = "独立预览 · 原配模型 " + std::to_string(originals) +
                           " · 按名匹配 " + std::to_string(named) + " · 手动指定 " + std::to_string(manual) +
                           " · 内置替代 " +
                           std::to_string(substitutes) + " · 素材缺失 " + std::to_string(missing) +
                           " · 未完全应用的扩展 " + std::to_string(partial) + " · 手动隐藏 " + std::to_string(hidden);
            auto text = JoinLines(issues) + JoinLines(matches);
            queue.TryEnqueue([weak, epoch, generation, summary = std::move(summary), text = std::move(text)]
            {
                if (auto self = weak.lock(); self && self->epoch_ == epoch && self->generation_ == generation)
                    if (auto owner = self->owner_.lock(); owner && !owner->closing_)
                    {
                        owner->model_->Text(L"PreviewStatus", summary);
                        owner->model_->Text(L"PreviewResources", text);
                        if (!text.empty())
                            owner->model_->Put(L"HasPreviewWarnings", true);
                    }
            });
        };
        callbacks.Progress = [weak, queue, epoch](uint64_t generation, WorkProgress progress)
        {
            queue.TryEnqueue(
                [weak, epoch, generation, progress = std::move(progress)]
                {
                    if (auto self = weak.lock())
                        if (self->epoch_ == epoch && self->generation_ == generation)
                            if (auto owner = self->owner_.lock())
                            {
                                auto start = self->progressStart_;
                                auto value = start + (100.0 - start) * ProgressFraction(progress);
                                owner->model_->Put(L"PreviewProgress", value);
                                owner->model_->Text(L"PreviewStatus", progress.Message);
                            }
                });
        };
        callbacks.Failure = [weak, queue, epoch](uint64_t generation, std::string message)
        {
            queue.TryEnqueue(
                [weak, epoch, generation, message = std::move(message)]
                {
                    if (auto self = weak.lock())
                        if (self->epoch_ == epoch && self->generation_ == generation)
                            if (auto owner = self->owner_.lock())
                            {
                                owner->model_->Put(L"PreviewBusy", false);
                                owner->model_->Put(L"CanControlPreview", false);
                                owner->model_->Text(L"PreviewError", message);
                                owner->model_->Put(L"HasPreviewError", true);
                                owner->model_->Put(L"PreviewStatus", L"预览未就绪，可重试");
                                fs::create_directories(owner->dataDirectory_ / L"Logs");
                                std::ofstream(owner->dataDirectory_ / L"Logs" / L"native-preview.log", std::ios::app)
                                    << message << '\n';
                            }
                });
        };
        callbacks.Screenshot = [weak, queue, epoch](fs::path path, std::string error)
        {
            queue.TryEnqueue(
                [weak, epoch, path = std::move(path), error = std::move(error)]
                {
                    if (auto self = weak.lock())
                        if (self->epoch_ == epoch)
                            if (auto owner = self->owner_.lock())
                                owner->Report(error.empty() ? "截图已保存：" + Utf8(path) : "截图未保存：" + error);
                });
        };
        callbacks.VisibilityBounds = [weak, queue, epoch](uint64_t generation, NativeRendererBounds body,
                                                          NativeRendererBounds face)
        {
            queue.TryEnqueue([weak, epoch, generation, body, face]
            {
                if (auto self = weak.lock(); self && self->epoch_ == epoch && self->generation_ == generation)
                    self->UpdateBounds(body, face);
            });
        };
        callbacks.MotionChanged = [weak, queue, epoch](uint64_t generation, int requested, int selected,
                                                       NativeRendererBounds body, NativeRendererBounds face,
                                                       std::string error)
        {
            queue.TryEnqueue(
                [weak, epoch, generation, requested, selected, body, face, error = std::move(error)]
                {
                    if (auto self = weak.lock(); self && self->epoch_ == epoch && self->generation_ == generation)
                        if (auto owner = self->owner_.lock())
                        {
                            self->UpdateBounds(body, face);
                            if (!error.empty() &&
                                unbox_value_or<int>(owner->model_->Get(L"PreviewMotionIndex"), -1) == requested)
                            {
                                self->syncingMotions_ = true;
                                owner->model_->Put(L"PreviewMotionIndex", selected);
                                self->syncingMotions_ = false;
                                owner->Report(error);
                            }
                        }
                });
        };
        worker_ = std::make_unique<NativePreviewWorker>(Path(owner->settings_.GamePath), owner->dataDirectory_,
                                                        ExecutableDirectory() / L"classdata.tpk", std::move(callbacks));
    }

    void NativePreview::Attach(FrameworkElement view, bool editor)
    {
        if (worker_)
            worker_->Quiesce();
        for (auto &undo : unbind_)
            undo();
        unbind_.clear();
        if (panel_)
            check_hresult(panel_.as<ISwapChainPanelNative>()->SetSwapChain(nullptr));
        view_ = view;
        editor_ = editor;
        viewport_ = view.FindName(editor ? L"EditorViewport" : L"Viewport").as<FrameworkElement>();
        panel_ = view.FindName(editor ? L"EditorCompositionViewport" : L"CompositionViewport").as<SwapChainPanel>();
        std::weak_ptr<NativePreview> weak = shared_from_this();
        auto viewport = viewport_;
        auto size = viewport.SizeChanged(
            [weak](auto &&, auto &&)
            {
                if (auto self = weak.lock())
                    self->Resize();
            });
        unbind_.push_back(
            [viewport, size]
            {
                viewport.SizeChanged(size);
            });
        auto loaded = viewport.Loaded(
            [weak](auto &&, auto &&)
            {
                if (auto self = weak.lock())
                    self->Resize();
            });
        unbind_.push_back(
            [viewport, loaded]
            {
                viewport.Loaded(loaded);
            });
        auto pressed = viewport.PointerPressed(
            [weak](auto &&, Input::PointerRoutedEventArgs const &args)
            {
                if (auto self = weak.lock())
                {
                    auto point = args.GetCurrentPoint(self->viewport_);
                    self->dragging_ = true;
                    self->pan_ =
                        point.Properties().IsRightButtonPressed() || point.Properties().IsMiddleButtonPressed();
                    self->pointer_ = point.Position();
                    self->viewport_.CapturePointer(args.Pointer());
                    self->Camera();
                    args.Handled(true);
                }
            });
        unbind_.push_back(
            [viewport, pressed]
            {
                viewport.PointerPressed(pressed);
            });
        auto released = [weak](auto &&, Input::PointerRoutedEventArgs const &args)
        {
            if (auto self = weak.lock())
            {
                self->dragging_ = false;
                self->viewport_.ReleasePointerCapture(args.Pointer());
                self->Camera();
                args.Handled(true);
            }
        };
        auto up = viewport.PointerReleased(released);
        unbind_.push_back(
            [viewport, up]
            {
                viewport.PointerReleased(up);
            });
        auto lost = viewport.PointerCaptureLost(released);
        unbind_.push_back(
            [viewport, lost]
            {
                viewport.PointerCaptureLost(lost);
            });
        auto cancelled = viewport.PointerCanceled(released);
        unbind_.push_back(
            [viewport, cancelled]
            {
                viewport.PointerCanceled(cancelled);
            });
        auto moved = viewport.PointerMoved(
            [weak](auto &&, Input::PointerRoutedEventArgs const &args)
            {
                if (auto self = weak.lock())
                    if (self->dragging_)
                    {
                        auto point = args.GetCurrentPoint(self->viewport_).Position();
                        auto dx = point.X - self->pointer_.X, dy = point.Y - self->pointer_.Y;
                        self->pointer_ = point;
                        self->frame_ = false;
                        if (self->pan_)
                        {
                            using namespace DirectX;
                            auto forward = XMVector3Normalize(XMVectorSubtract(XMLoadFloat3(&self->camera_.Target),
                                                                               XMLoadFloat3(&self->camera_.Position)));
                            auto up = XMLoadFloat3(&self->camera_.Up);
                            // 视图矩阵镜像了 X 轴，平移基底也必须使用画面中的右方向。
                            auto right = XMVector3Normalize(XMVector3Cross(up, forward));
                            up = XMVector3Cross(forward, right);
                            auto units = 2 * self->distance_ * std::tan(35 * Pi / 360) * self->aspect_ / self->width_;
                            auto center = XMVectorAdd(XMLoadFloat3(&self->center_),
                                                      XMVectorAdd(XMVectorScale(right, static_cast<float>(-dx * units)),
                                                                  XMVectorScale(up, static_cast<float>(dy * units))));
                            XMStoreFloat3(&self->center_, center);
                        }
                        else
                        {
                            self->yaw_ += dx * .45;
                            self->pitch_ = std::clamp(self->pitch_ + dy * .3, -80.0, 80.0);
                        }
                        self->Camera();
                        args.Handled(true);
                    }
            });
        unbind_.push_back(
            [viewport, moved]
            {
                viewport.PointerMoved(moved);
            });
        auto wheel = viewport.PointerWheelChanged(
            [weak](auto &&, Input::PointerRoutedEventArgs const &args)
            {
                if (auto self = weak.lock())
                {
                    auto delta = args.GetCurrentPoint(self->viewport_).Properties().MouseWheelDelta();
                    self->distance_ = std::clamp(self->distance_ * std::exp(-delta / 120.0 * .12), .1, 500.0);
                    self->frame_ = false;
                    self->Camera();
                    args.Handled(true);
                }
            });
        unbind_.push_back(
            [viewport, wheel]
            {
                viewport.PointerWheelChanged(wheel);
            });
        auto doubleTap = viewport.DoubleTapped(
            [weak](auto &&, Input::DoubleTappedRoutedEventArgs const &args)
            {
                if (auto self = weak.lock())
                {
                    self->Frame();
                    args.Handled(true);
                }
            });
        unbind_.push_back(
            [viewport, doubleTap]
            {
                viewport.DoubleTapped(doubleTap);
            });
        Resize();
    }

    void NativePreview::Load(CardRecord card, FrameworkElement view, bool editor,
                             std::optional<CharacterDocument> draft, CharacterPreviewVisibility visibility,
                             bool preserveView, PreviewResources resources, double progressStart)
    {
        auto owner = owner_.lock();
        card_ = std::move(card);
        resources_ = std::move(resources);
        draft_ = std::move(draft);
        visibility_ = visibility;
        if (!preserveView)
        {
            first_ = true;
            playing_ = true;
            frame_ = true;
            frameFace_ = false;
            yaw_ = 0;
            owner->model_->Put(L"PreviewLightIntensity", 1.0);
            owner->model_->Put(L"PreviewBackgroundIndex", 0);
        }
        owner->model_->Put(L"IsPreview", true);
        owner->model_->Put(L"ShowNativeViewport", true);
        if (editor || (!view_ && !preserveView))
            owner->model_->Put(L"ShowPreviewRail", false);
        progressStart_ = progressStart;
        owner->model_->Put(L"PreviewProgress", progressStart_);
        owner->model_->Put(L"PreviewBusy", true);
        owner->model_->Put(L"CanControlPreview", false);
        syncingMotions_ = true;
        motions_.clear();
        owner->model_->Set(L"PreviewMotions", single_threaded_observable_vector<Object>(), false);
        owner->model_->Put(L"PreviewMotionIndex", -1);
        syncingMotions_ = false;
        owner->model_->Put(L"HasPreviewError", false);
        owner->model_->Put(L"HasPreviewWarnings", false);
        owner->model_->Put(L"PreviewError", L"");
        owner->model_->Put(L"PreviewWarnings", L"");
        owner->model_->Put(L"PreviewResources", L"");
        owner->model_->Put(L"PreviewStatus", L"正在读取人物资源…");
        owner->model_->Put(L"PlaybackLabel", playing_ ? L"暂停" : L"播放");
        owner->model_->Text(L"PreviewName", card_.Name);
        owner->model_->Text(L"PreviewFileName", card_.FileName());
        owner->model_->Text(L"PreviewFilePath", card_.Path);
        Attach(view, editor);
        Environment();
        worker_->Paused(!playing_);
        generation_ = worker_->Load(card_, draft_, visibility_, false, resources_);
        // 切卡时只同步选中项，保留用户当前浏览位置。
        SyncRail();
    }

    void NativePreview::Reload(bool preserveView)
    {
        // The worker caches the asset catalog. A newly imported rig also needs fresh camera bounds.
        auto view = view_;
        Stop();
        Initialize();
        Load(card_, view, editor_, draft_, visibility_, preserveView, resources_);
    }

    void NativePreview::SyncRail(bool reveal)
    {
        auto owner = owner_.lock();
        if (!owner || editor_)
            return;
        std::weak_ptr<NativePreview> weak = shared_from_this();
        owner->dispatcher_.TryEnqueue(winrt::Microsoft::UI::Dispatching::DispatcherQueuePriority::Low,
                                      [weak, reveal]
                                      {
                                          auto self = weak.lock();
                                          if (!self || self->editor_ || !self->worker_)
                                              return;
                                          auto owner = self->owner_.lock();
                                          if (!owner || !owner->model_->Bool(L"IsPreview"))
                                              return;
                                          auto rail = owner->Control<ListView>(L"PreviewRail");
                                          Object selected{nullptr};
                                          for (auto const &item : rail.Items())
                                              if (auto properties = item.try_as<data::ICustomPropertyProvider>())
                                                  if (to_string(get_self<Observable>(properties)->String(L"Id")) ==
                                                      self->card_.Id)
                                                  {
                                                      selected = item;
                                                      break;
                                                  }
                                          rail.SelectedItem(selected);
                                          if (reveal && selected && owner->model_->Bool(L"ShowPreviewRail"))
                                          {
                                              owner->root_.UpdateLayout();
                                              rail.ScrollIntoView(selected, ScrollIntoViewAlignment::Default);
                                          }
                                      });
    }

    void NativePreview::Update(CharacterDocument draft, CharacterPreviewVisibility visibility)
    {
        draft_ = std::move(draft);
        visibility_ = visibility;
        if (auto owner = owner_.lock())
        {
            owner->model_->Put(L"HasPreviewError", false);
        }
        worker_->Update(*draft_, visibility_);
    }

    void NativePreview::Visibility(CharacterPreviewVisibility visibility)
    {
        if (visibility_ == visibility)
            return;
        visibility_ = visibility;
        if (worker_)
            worker_->Visibility(visibility);
    }

    void NativePreview::InvalidateCallbacks()
    {
        ++epoch_;
        ++generation_;
        if (delivery_)
            delivery_->Close();
    }

    void NativePreview::Detach()
    {
        for (auto &undo : unbind_)
            undo();
        unbind_.clear();
        if (panel_)
        {
            try
            {
                check_hresult(panel_.as<ISwapChainPanelNative>()->SetSwapChain(nullptr));
            }
            catch (hresult_error const &)
            {
            }
            panel_ = nullptr;
        }
        view_ = nullptr;
        viewport_ = nullptr;
    }

    void NativePreview::Stop()
    {
        InvalidateCallbacks();
        if (worker_)
            worker_->Quiesce();
        Detach();
        worker_.reset();
    }

    winrt::Windows::Foundation::IAsyncAction NativePreview::StopAsync()
    {
        auto lifetime = shared_from_this();
        InvalidateCallbacks();
        auto worker = std::move(worker_);
        if (!worker)
            co_return;
        apartment_context ui;
        // 保持窗口和消息循环存活，Present 和驱动清理不得阻塞界面线程。
        co_await resume_background();
        worker->Quiesce();
        co_await ui;
        Detach();
        co_await resume_background();
        worker.reset();
        co_await ui;
    }

    void NativePreview::Resize()
    {
        if (!worker_ || !viewport_)
            return;
        auto width = viewport_.ActualWidth(), height = viewport_.ActualHeight();
        if (width <= 0 || height <= 0)
            return;
        width_ = width;
        aspect_ = width / height;
        auto scale = viewport_.XamlRoot() ? viewport_.XamlRoot().RasterizationScale() : 1;
        worker_->Resize({std::clamp(static_cast<int>(std::round(width * scale)), 1, 8192),
                         std::clamp(static_cast<int>(std::round(height * scale)), 1, 8192), static_cast<float>(scale)});
        if (frame_)
            Frame(frameFace_, yaw_);
    }

    void NativePreview::UpdateBounds(NativeRendererBounds body, NativeRendererBounds face)
    {
        // 自动取景跟随可见网格。缩放或平移后只跟随头部升降，保留用户选定的距离和构图。
        if (!first_ && !frame_ && face_.Extents.y > 0)
            center_.y += face.Center.y - face_.Center.y;
        body_ = body;
        face_ = face;
        if (first_ || frame_)
            Frame(frameFace_, yaw_);
        else
            Camera();
    }

    void NativePreview::Frame(bool face, double yaw)
    {
        auto b = face ? face_ : body_;
        if (b.Extents.x <= 0 || b.Extents.y <= 0)
            return;
        center_ = b.Center;
        if (std::abs(yaw) == 90)
            std::swap(b.Extents.x, b.Extents.z);
        distance_ = CharacterDistance(b, float(aspect_), face);
        yaw_ = yaw;
        pitch_ = 0;
        frame_ = true;
        frameFace_ = face;
        Camera();
    }

    void NativePreview::Camera()
    {
        if (!worker_)
            return;
        auto yaw = yaw_ * Pi / 180, pitch = pitch_ * Pi / 180;
        camera_.Target = center_;
        camera_.Position = {center_.x + static_cast<float>(std::sin(yaw) * std::cos(pitch) * distance_),
                            center_.y + static_cast<float>(std::sin(pitch) * distance_),
                            center_.z + static_cast<float>(std::cos(yaw) * std::cos(pitch) * distance_)};
        camera_.FieldOfView = 35;
        camera_.IncludeBounds(body_.Center, body_.Extents);
        worker_->View(camera_, dragging_);
    }

    void NativePreview::Environment()
    {
        if (!worker_)
            return;
        if (auto owner = owner_.lock())
        {
            auto light = unbox_value_or<double>(owner->model_->Get(L"PreviewLightIntensity"), 1);
            auto index = unbox_value_or<int>(owner->model_->Get(L"PreviewBackgroundIndex"), 0);
            Vector4 color = index == 2   ? Vector4{105 / 255.f, 108 / 255.f, 112 / 255.f, 1}
                            : index == 3 ? Vector4{220 / 255.f, 223 / 255.f, 225 / 255.f, 1}
                                         : Vector4{41 / 255.f, 44 / 255.f, 48 / 255.f, 1};
            NativeFrameOptions options;
            options.UseGameBackground = index == 0;
            options.Background = color;
            options.KeyLightMultiplier = static_cast<float>(light);
            worker_->Environment(options);
        }
    }

    void NativePreview::Motions(PreviewReady const &ready)
    {
        if (motions_ == ready.Motions)
            return;
        if (auto owner = owner_.lock())
        {
            syncingMotions_ = true;
            motions_ = ready.Motions;
            auto choices = single_threaded_observable_vector<Object>();
            for (auto const &name : motions_)
            {
                // MOD 可以有同名动作。每行保留独立对象身份，避免 WinUI 将等值字符串
                // 合并到同一自动化节点，滚动后遍历兄弟节点时形成循环并卡死界面。
                // https://github.com/microsoft/microsoft-ui-xaml/issues/11226
                auto choice = make_self<Observable>();
                choice->Text(L"Name", name);
                choices.Append(choice.as<data::ICustomPropertyProvider>());
            }
            owner->model_->Set(L"PreviewMotions", choices, false);
            owner->model_->Put(L"PreviewMotionIndex", ready.MotionIndex);
            syncingMotions_ = false;
        }
    }

    void NativePreview::Motion()
    {
        if (!worker_ || syncingMotions_)
            return;
        if (auto owner = owner_.lock())
        {
            auto index = unbox_value_or<int>(owner->model_->Get(L"PreviewMotionIndex"), -1);
            if (index >= 0 && static_cast<size_t>(index) < motions_.size())
                worker_->Motion(generation_, index);
        }
    }

    bool NativePreview::Action(std::wstring_view name, Object sender)
    {
        if (!worker_)
            return false;
        if (name == L"Angle_Click")
        {
            double yaw = std::stod(to_string(unbox_value<hstring>(sender.as<Button>().Tag())));
            if (frame_)
                Frame(frameFace_, yaw);
            else
            {
                // 用户已经手动调整了缩放或平移，切换正交方向时保持构图。
                yaw_ = yaw;
                pitch_ = 0;
                Camera();
            }
        }
        else if (name == L"FocusFace_Click" || name == L"Face_Click")
            Frame(true);
        else if (name == L"ResetCamera_Click" || name == L"Frame_Click")
            Frame();
        else if (name == L"Playback_Click" || name == L"Play_Click")
        {
            playing_ = !playing_;
            worker_->Paused(!playing_);
            if (auto owner = owner_.lock())
                owner->model_->Put(L"PlaybackLabel", playing_ ? L"暂停" : L"播放");
        }
        else if (name == L"RestoreEnvironment_Click" || name == L"Environment_Click")
        {
            if (auto owner = owner_.lock())
            {
                owner->model_->Put(L"PreviewLightIntensity", 1.0);
                owner->model_->Put(L"PreviewBackgroundIndex", 0);
            }
            Environment();
        }
        else if (name == L"RetryPreview_Click" || name == L"Retry_Click")
            Reload(true);
        else if (name == L"Screenshot_Click")
            Screenshot();
        else
            return false;
        return true;
    }

    ModelExportView NativePreview::ExportView() const
    {
        ModelExportView view;
        view.HasCamera = body_.Extents.y > 0;
        view.Position = camera_.Position;
        view.Target = camera_.Target;
        view.Up = camera_.Up;
        view.FieldOfView = camera_.FieldOfView;
        if (viewport_)
        {
            auto scale = viewport_.XamlRoot() ? viewport_.XamlRoot().RasterizationScale() : 1;
            view.Width = std::max(1, static_cast<int>(viewport_.ActualWidth() * scale));
            view.Height = std::max(1, static_cast<int>(viewport_.ActualHeight() * scale));
        }
        if (auto owner = owner_.lock())
        {
            view.KeyLightMultiplier =
                static_cast<float>(unbox_value_or<double>(owner->model_->Get(L"PreviewLightIntensity"), 1));
            auto index = unbox_value_or<int>(owner->model_->Get(L"PreviewBackgroundIndex"), 0);
            view.UseGameBackground = index == 0;
            view.Background = index == 2   ? Vector4{105 / 255.f, 108 / 255.f, 112 / 255.f, 1}
                              : index == 3 ? Vector4{220 / 255.f, 223 / 255.f, 225 / 255.f, 1}
                                           : Vector4{41 / 255.f, 44 / 255.f, 48 / 255.f, 1};
        }
        return view;
    }

    fire_and_forget NativePreview::Screenshot()
    {
        auto lifetime = shared_from_this();
        try
        {
            auto owner = owner_.lock();
            if (!owner || !worker_)
                co_return;
            winrt::Windows::Storage::Pickers::FileSavePicker picker;
            picker.SuggestedFileName(to_hstring(card_.Name + "-预览"));
            picker.FileTypeChoices().Insert(L"PNG 图片", single_threaded_vector<hstring>({L".png"}));
            check_hresult(picker.as<IInitializeWithWindow>()->Initialize(owner->Handle()));
            auto file = co_await picker.PickSaveFileAsync();
            if (file && worker_)
            {
                auto path = fs::path(file.Path().c_str());
                auto attrs = GetFileAttributesW(path.c_str());
                if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_REPARSE_POINT))
                    throw std::runtime_error("截图目标不能是链接。");
                ScreenshotTarget target{path, {}};
                if (fs::exists(path))
                    target.ExpectedHash = HashFile(path);
                worker_->Screenshot(std::move(target));
            }
        }
        catch (hresult_error const &e)
        {
            if (auto owner = owner_.lock())
                owner->Report(to_string(e.message()));
        }
        catch (std::exception const &e)
        {
            if (auto owner = owner_.lock())
                owner->Report(e.what());
        }
    }
} // 命名空间 hs2::ui
