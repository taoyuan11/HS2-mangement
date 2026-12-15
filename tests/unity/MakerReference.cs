// Test only. Load in a disposable Prepare-GameSandbox copy, never in the application.
using System;
using System.Collections;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Runtime.Serialization.Json;
using System.Security.Cryptography;
using AIChara;
using BepInEx;
using UnityEngine;
using UnityEngine.Rendering;

namespace HS2Manager.Checks
{
    [BepInPlugin("local.hs2manager.makercheck", "Maker image comparison", "1.0")]
    [BepInProcess("HoneySelect2.exe")]
    public sealed class MakerReference : BaseUnityPlugin
    {
        [Serializable] public class View
        {
            public string Name;
            public Vector3 Position, Target;
            public float Fov;
        }

        [Serializable] public class Fixture
        {
            public View[] Views;
            public string CardHash, Motion;
            public int Width = 1280, Height = 720, Frames = 48;
            public float Near, Far;
            [System.Runtime.Serialization.OptionalField] public int Quality;
            [System.Runtime.Serialization.OptionalField] public int ScreenWidth, ScreenHeight;
            [System.Runtime.Serialization.OptionalField] public bool FixedShaderTime;
            [System.Runtime.Serialization.OptionalField] public bool PortraitOnly;
            [System.Runtime.Serialization.OptionalField] public bool ContinuousViews;
        }

        private ChaControl character;
        private FaceBlendShape face;
        private int idle;
        private string output;

        private IEnumerator Start()
        {
            output = Environment.GetEnvironmentVariable("HS2_REFERENCE_OUTPUT");
            string card = Environment.GetEnvironmentVariable("HS2_REFERENCE_CARD");
            if (String.IsNullOrEmpty(output) || String.IsNullOrEmpty(card) ||
                !File.Exists("creation-sandbox.json")) yield break;
            Directory.CreateDirectory(output);
            Time.captureFramerate = 30;
            QualitySettings.vSyncCount = 0;
            Application.runInBackground = true;
            Application.targetFrameRate = -1;
            var run = Capture(card);
            for (;;)
            {
                try { if (!run.MoveNext()) break; }
                catch (Exception e)
                {
                    File.WriteAllText(Path.Combine(output, "error.txt"), e.ToString());
                    Shutdown(1);
                    yield break;
                }
                yield return run.Current;
            }
            Shutdown(0);
        }

        static void Shutdown(int status)
        {
            Application.Quit(status);
            // Some maker builds intercept Quit with a modal prompt in batch mode.
            if (File.Exists("creation-sandbox.json"))
                new System.Threading.Thread(() =>
                {
                    System.Threading.Thread.Sleep(3000);
                    // This is the disposable player process itself. No other instance is targeted.
                    System.Diagnostics.Process.GetCurrentProcess().Kill();
                }) { IsBackground = true }.Start();
        }

        void Update()
        {
            if (face == null) return;
            character.animBody.speed = 0;
            character.animBody.Play(idle, 0, 0);
            character.animBody.Update(0);
        }

        void LateUpdate()
        {
            if (face == null) return;
            face.EyebrowCtrl.CalcBlend(1);
            face.EyesCtrl.CalcBlend(1);
            face.MouthCtrl.CalcBlend(0);
        }

        static Bounds GeometryBounds(Renderer[] renderers)
        {
            Bounds result = new Bounds();
            bool started = false;
            foreach (var r in renderers.Where(r => r.enabled && r.gameObject.activeInHierarchy &&
                                                   !r.name.StartsWith("O_hit_", StringComparison.OrdinalIgnoreCase)))
            {
                var skin = r as SkinnedMeshRenderer;
                var filter = r.GetComponent<MeshFilter>();
                Mesh mesh = skin ? new Mesh() : filter ? filter.sharedMesh : null;
                if (!mesh) continue;
                if (skin) skin.BakeMesh(mesh);
                var vertices = mesh.vertices;
                foreach (int index in mesh.triangles.Distinct())
                {
                    var p = r.transform.TransformPoint(vertices[index]);
                    if (!started) { result = new Bounds(p, Vector3.zero); started = true; }
                    else result.Encapsulate(p);
                }
                if (skin) Destroy(mesh);
            }
            if (result.size.y < 1) throw new IOException("No visible character");
            return result;
        }

        static void Configure(Camera cam, View view)
        {
            cam.transform.position = view.Position;
            cam.transform.LookAt(view.Target);
            cam.fieldOfView = view.Fov;
            foreach (var item in cam.GetComponents<MonoBehaviour>().Where(item => item))
            {
                var flags = BindingFlags.Instance | BindingFlags.NonPublic;
                if (item.GetType().Name == "CTAA_PC")
                {
                    item.GetType().GetField("frameCounter", flags).SetValue(item, 0);
                    item.GetType().GetField("firstFrame", flags).SetValue(item, true);
                    item.GetType().GetField("swap", flags).SetValue(item, true);
                }
                if (item.GetType().Name == "PostProcessLayer")
                {
                    var d = item.GetType().GetField("dithering", flags).GetValue(item);
                    if (d != null)
                    {
                        d.GetType().GetField("m_Random", flags).SetValue(d, new System.Random(1979));
                        d.GetType().GetField("m_NoiseTextureIndex", flags).SetValue(d, 0);
                    }
                    item.GetType().GetMethod("ResetHistory").Invoke(item, null);
                }
            }
        }

        void Save(RenderTexture target, string name)
        {
            var previous = RenderTexture.active;
            var image = new Texture2D(target.width, target.height, TextureFormat.RGB24, false);
            try
            {
                RenderTexture.active = target;
                image.ReadPixels(new Rect(0, 0, target.width, target.height), 0, 0);
                image.Apply();
                File.WriteAllBytes(Path.Combine(output, name + ".png"), image.EncodeToPNG());
            }
            finally { RenderTexture.active = previous; Destroy(image); }
        }

        IEnumerator Capture(string path)
        {
            while (!Singleton<Manager.Character>.IsInstance() || Manager.Character.Instance.chaListCtrl == null ||
                   UnityEngine.SceneManagement.SceneManager.GetActiveScene().name != "Title") yield return null;
            var dhh = FindObjectsOfType<MonoBehaviour>().FirstOrDefault(c => c && c.GetType().Name == "DHH_Main");
            if (dhh)
            {
                var flags = BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic;
                var ready = dhh.GetType().GetField("AssetsLoaded", flags);
                var progress = dhh.GetType().GetField("loadingProgress", flags);
                var limit = Time.realtimeSinceStartup + 30;
                while (!(bool)ready.GetValue(dhh))
                {
                    if (Time.realtimeSinceStartup > limit)
                        throw new IOException("DHH asset load stalled at " + progress.GetValue(dhh));
                    yield return null;
                }
            }
            yield return new WaitForSecondsRealtime(5);
            var card = new ChaFileControl();
            if (!card.LoadCharaFile(path)) throw new IOException("Card rejected");
            var fixture = new Fixture();
            fixture.PortraitOnly = Environment.GetEnvironmentVariable("HS2_REFERENCE_PORTRAIT_ONLY") == "1";
            if (Environment.GetEnvironmentVariable("HS2_REFERENCE_HEIGHT") == "1080")
            {
                fixture.Width = 1920;
                fixture.Height = 1080;
            }
            if (Environment.GetEnvironmentVariable("HS2_REFERENCE_HEIGHT") == "2160")
            {
                fixture.Width = 3840;
                fixture.Height = 2160;
            }
            using (var hash = SHA256.Create())
                fixture.CardHash = BitConverter.ToString(hash.ComputeHash(File.ReadAllBytes(path))).Replace("-", "");
            CharaCustom.CharaCustom.modeNew = false;
            CharaCustom.CharaCustom.modeSex = card.parameter.sex;
            CharaCustom.CharaCustom.editCharaFileName = path;
            Manager.Character.Instance.DeleteCharaAll();
            Manager.Scene.LoadReserve(new Manager.Scene.Data { levelName = "CharaCustom", isFade = false }, true);
            while (!Singleton<CharaCustom.CustomBase>.IsInstance() ||
                   !(character = Singleton<CharaCustom.CustomBase>.Instance.chaCtrl) || !character.objTop)
                yield return null;
            yield return new WaitForSecondsRealtime(5);
            if (!fixture.PortraitOnly && (!character.objClothes[0] || character.fileStatus.clothesState[0] != 0 ||
                !character.objClothes[1] || character.fileStatus.clothesState[1] != 0))
                throw new IOException("Missing outfit");
            var cam = Camera.main;
            if (dhh)
            {
                var flags = BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic;
                if (!(bool)dhh.GetType().GetField("postEffectInited", flags).GetValue(dhh))
                    throw new IOException("DHH has not initialized in the maker");
            }
            fixture.ScreenWidth = Screen.width;
            fixture.ScreenHeight = Screen.height;
            File.WriteAllLines(Path.Combine(output, "environment.txt"),
                cam.GetComponents<MonoBehaviour>().Where(c => c).Select(c => c.GetType().Name + " " + c.enabled)
                .Concat(FindObjectsOfType<MonoBehaviour>().Where(c => c && c.GetType().Name == "DHH_Main")
                .SelectMany(c => c.GetType().GetFields(BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic)
                    .Where(f => new[] { "SceneName", "AssetsLoaded", "postEffectInited", "loadingProgress", "GraphicEnable" }.Contains(f.Name))
                    .Select(f => f.Name + "=" + f.GetValue(c)))).ToArray());
            foreach (var canvas in FindObjectsOfType<Canvas>()) canvas.enabled = false;
            foreach (var item in cam.GetComponents<MonoBehaviour>())
                if (item && item.GetType().Name == "CameraControl_Ver2") item.enabled = false;
            character.ChangeEyesBlinkFlag(false);
            character.ChangeLookEyesPtn(0);
            character.ChangeLookNeckPtn(0);
            character.neckLookCtrl.neckLookScript.skipCalc = true;
            idle = character.animBody.GetCurrentAnimatorStateInfo(0).fullPathHash;
            fixture.Motion = String.Join(",", character.animBody.GetCurrentAnimatorClipInfo(0).Select(c => c.clip.name).ToArray());
            fixture.Quality = QualitySettings.GetQualityLevel();
            face = character.objHead.GetComponent<FaceBlendShape>();
            face.enabled = false;
            var frame = new WaitForEndOfFrame();
            for (int i = 0; i < 4; ++i) yield return frame;
            foreach (var component in character.objTop.GetComponentsInChildren<MonoBehaviour>(true))
            {
                if (!component || !new[] { "DynamicBone", "DynamicBone_Ver02" }.Contains(component.GetType().Name)) continue;
                foreach (var method in new[] { "InitTransforms", "ResetParticlesPosition" })
                {
                    var fn = component.GetType().GetMethod(method, BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance);
                    if (fn != null) fn.Invoke(component, null);
                }
            }
            character.ResetDynamicBoneAll(true);
            foreach (var cloth in character.objTop.GetComponentsInChildren<Cloth>(true).Where(c => c.enabled))
            {
                cloth.enabled = false;
                cloth.enabled = true;
                cloth.ClearTransformMotion();
            }
            cam.transform.position = new Vector3(0, 15.9255455f, 5.721683f);
            cam.transform.LookAt(new Vector3(0, 15.9255455f, -.2183166f));
            cam.fieldOfView = 35;
            fixture.Near = cam.nearClipPlane;
            fixture.Far = cam.farClipPlane;
            var target = new RenderTexture(fixture.Width, fixture.Height, 24, RenderTextureFormat.ARGB32);
            // Evaluate material animations at the same instant as the frozen idle pose.
            var clock = new CommandBuffer { name = "Static character sample" };
            clock.SetGlobalVector("_Time", Vector4.zero);
            clock.SetGlobalVector("_SinTime", Vector4.zero);
            clock.SetGlobalVector("_CosTime", Vector4.one);
            clock.SetGlobalVector("unity_DeltaTime", new Vector4(1f / 30, 30, 1f / 30, 30));
            var events = new[] { CameraEvent.BeforeGBuffer, CameraEvent.BeforeForwardOpaque,
                                 CameraEvent.BeforeForwardAlpha, CameraEvent.BeforeImageEffects };
            var lights = FindObjectsOfType<Light>();
            foreach (var pass in events) cam.AddCommandBuffer(pass, clock);
            foreach (var light in lights) light.AddCommandBuffer(LightEvent.BeforeShadowMap, clock);
            fixture.FixedShaderTime = true;
            target.Create();
            cam.targetTexture = target;
            cam.enabled = !Application.isBatchMode;
            for (int i = 0; i < 180; ++i) { yield return frame; if (Application.isBatchMode) cam.Render(); }
            var renderers = character.objTop.GetComponentsInChildren<Renderer>(true);
            var bounds = fixture.PortraitOnly ? new Bounds() : GeometryBounds(renderers);
            var center = bounds.center;
            float distance = Mathf.Max(bounds.size.y, Mathf.Max(bounds.size.x, bounds.size.z) * fixture.Height / fixture.Width)
                             * 1.12f / (2 * Mathf.Tan(17.5f * Mathf.Deg2Rad));
            var head = character.objTop.GetComponentsInChildren<Transform>(true).First(t => t.name == "cf_J_Head");
            var aim = head.position + new Vector3(0, .65f, .05f);
            fixture.Views = new[] {
                new View { Name = "front", Target = center, Position = center + Vector3.forward * distance, Fov = 35 },
                new View { Name = "side", Target = center, Position = center + Vector3.right * distance, Fov = 35 },
                new View { Name = "back", Target = center, Position = center - Vector3.forward * distance, Fov = 35 },
                new View { Name = "face", Target = aim, Position = aim + Vector3.forward * 5.94f, Fov = 35 }
            };
            if (fixture.PortraitOnly)
            {
                // Frame just the head in all four views. Keep the same lens and the original camera transforms
                // in the fixture, and label the series separately from a full-outfit comparison.
                var focus = head.position + new Vector3(0, .56f, .13f);
                var oblique = new Vector3(-.5f, 0, Mathf.Sqrt(.75f));
                fixture.Views = new[] {
                    new View { Name = "front", Target = focus, Position = focus + Vector3.forward * 4.12f, Fov = 35 },
                    new View { Name = "side", Target = focus, Position = focus + Vector3.right * 4.12f, Fov = 35 },
                    new View { Name = "back", Target = focus, Position = focus - Vector3.forward * 4.12f, Fov = 35 },
                    new View { Name = "face", Target = focus, Position = focus + oblique * 4.12f, Fov = 35 }
                };
            }
            // Also support taking the camera from an independent, already completed offline render.
            var cameras = Environment.GetEnvironmentVariable("HS2_REFERENCE_CAMERAS");
            if (!String.IsNullOrEmpty(cameras))
            {
                if (fixture.PortraitOnly) throw new IOException("Unexpected portrait camera override");
                Fixture preset;
                using (var stream = File.OpenRead(cameras))
                    preset = (Fixture)new DataContractJsonSerializer(typeof(Fixture)).ReadObject(stream);
                if (preset.CardHash != fixture.CardHash || preset.Width != fixture.Width ||
                    preset.Height != fixture.Height || preset.Frames != fixture.Frames ||
                    preset.Motion != fixture.Motion || preset.Near != fixture.Near || preset.Far != fixture.Far ||
                    !preset.Views.Select(v => v.Name).SequenceEqual(fixture.Views.Select(v => v.Name)) ||
                    preset.Views.Any(v => v.Fov != 35))
                    throw new IOException("Incompatible camera preset");
                fixture.Views = preset.Views;
            }
            // A second pass at the same cameras estimates internal repeatability, including cloth
            // motion after the static body pose has settled. Never select between passes for scoring.
            int passes = Environment.GetEnvironmentVariable("HS2_REFERENCE_REPEAT") == "1" ? 2 : 1;
            // Hiding and restoring the model can reset a skirt chain or snag loose sleeves.
            // Only hide it after all character views have been sampled.
            bool grouped = Environment.GetEnvironmentVariable("HS2_REFERENCE_CONTINUOUS") != "0";
            fixture.ContinuousViews = grouped;
            var visible = renderers.Where(r => r && r.enabled).ToArray();
            for (int phase = 0; phase < (grouped ? 2 : 1); ++phase)
            for (int passIndex = 0; passIndex < passes; ++passIndex)
            foreach (var view in fixture.Views)
            {
                string sample = (passIndex == 0 ? "" : "repeat-") + view.Name;
                Configure(cam, view);
                if (phase == 0)
                {
                    for (int i = 0; i < fixture.Frames; ++i) { yield return frame; if (Application.isBatchMode) cam.Render(); }
                    Save(target, sample);
                    if (sample == "face" && Environment.GetEnvironmentVariable("HS2_REFERENCE_IMAGES_ONLY") != "1")
                    {
                        var nodes = character.objTop.GetComponentsInChildren<Transform>(true);
                        File.WriteAllLines(Path.Combine(output, "transforms.tsv"), nodes.Select(t =>
                            t.name + "\t" + t.position.ToString("R") + "\t" + t.localPosition.ToString("R") +
                            "\t" + t.localRotation.ToString("R") + "\t" + t.lossyScale.ToString("R")).ToArray());
                    }
                    if (grouped) continue;
                }
                for (int i = 0; i < fixture.Frames; ++i)
                {
                    foreach (var r in visible) if (r) r.enabled = false;
                    yield return frame;
                    if (Application.isBatchMode) cam.Render();
                }
                Save(target, sample + "-background");
                if (!grouped)
                    foreach (var r in visible) if (r) r.enabled = true;
            }
            if (grouped)
                foreach (var r in visible) if (r) r.enabled = true;
            cam.targetTexture = null;
            foreach (var pass in events) cam.RemoveCommandBuffer(pass, clock);
            foreach (var light in lights) if (light) light.RemoveCommandBuffer(LightEvent.BeforeShadowMap, clock);
            clock.Release();
            target.Release();
            Destroy(target);
            using (var stream = File.Create(Path.Combine(output, "fixture.json")))
                new DataContractJsonSerializer(typeof(Fixture)).WriteObject(stream, fixture);
        }
    }
}
