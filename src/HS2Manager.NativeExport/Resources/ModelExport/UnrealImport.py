"""内部 UE5 材质构建器，由原生项目转换器调用。
入口为 import_character(folder, destination=None)。"""

import json
import re
from pathlib import Path

import unreal


def package_path(folder, relative):
    path = (folder / relative).resolve()
    if not path.is_relative_to(folder):
        raise ValueError("导出包文件不能指向角色文件夹之外：" + str(path))
    if not path.is_file():
        raise ValueError("找不到导出包文件：" + str(path))
    return path


def material_kind(record):
    if record.get("Kind"):
        return record["Kind"]
    shader = record.get("SourceShader", "").lower()
    for text, kind in (
        ("eyelash", "Eyelash"),
        ("eyeshadow", "EyeShadow"),
        ("namida", "Tearline"),
        ("hair", "Hair"),
        ("eye", "Eye"),
    ):
        if text in shader:
            return kind
    return "Skin" if "skin" in shader and record.get("Role") in ("body", "head") else "Surface"


def import_asset(filename, destination, name, options=None, factory=None):
    task = unreal.AssetImportTask()
    for key, value in dict(
        filename=str(filename),
        destination_path=destination,
        destination_name=name,
        automated=True,
        replace_existing=False,
        save=False,
    ).items():
        task.set_editor_property(key, value)
    if options:
        task.set_editor_property("options", options)
    if factory:
        task.set_editor_property("factory", factory)
    unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
    assets = [unreal.load_asset(path) for path in task.get_editor_property("imported_object_paths")]
    if not assets:
        raise RuntimeError("UE 导入失败：" + str(filename))
    return assets


def import_texture(folder, record, key, destination):
    relative = record.get(key)
    if not relative:
        return None
    texture = next(
        (
            a
            for a in import_asset(package_path(folder, relative), destination, "T_" + record["Id"] + "_" + key)
            if isinstance(a, unreal.Texture2D)
        ),
        None,
    )
    if texture is None:
        raise RuntimeError("贴图导入结果为空：" + relative)
    normal = key == "Normal"
    color = key in ("BaseColor", "Emission")
    texture.set_editor_property("srgb", color)
    texture.set_editor_property(
        "compression_settings",
        (
            unreal.TextureCompressionSettings.TC_NORMALMAP
            if normal
            else unreal.TextureCompressionSettings.TC_DEFAULT if color else unreal.TextureCompressionSettings.TC_MASKS
        ),
    )
    if normal:
        texture.set_editor_property("flip_green_channel", "+Y" in record.get("NormalConvention", "OpenGL +Y"))
    # 保留头发和睫毛各级贴图的透明度覆盖率；
    # 标量贴图及带透明度的基础颜色不得使用法线压缩。
    if key == "BaseColor" and material_kind(record) in ("Hair", "Eyelash"):
        texture.set_editor_property("do_scale_mips_for_alpha_coverage", True)
        texture.set_editor_property(
            "alpha_coverage_thresholds", unreal.Vector4(0, 0, 0, record.get("AlphaCutoff", 0.5))
        )
    return texture


class Graph:
    def __init__(self, material):
        self.material = material
        self.count = 0

    def node(self, name, description, **properties):
        node = unreal.MaterialEditingLibrary.create_material_expression(
            self.material,
            getattr(unreal, "MaterialExpression" + name),
            -1000 + (self.count % 3) * 260,
            (self.count // 3) * 210,
        )
        self.count += 1
        if node is None:
            raise RuntimeError("不能创建材质节点：" + name)
        node.set_editor_property("desc", description)
        for key, value in properties.items():
            node.set_editor_property(key, value)
        return node

    def link(self, source, target, input_name, output=""):
        if not unreal.MaterialEditingLibrary.connect_material_expressions(source, output, target, input_name):
            raise RuntimeError("材质节点连接失败：" + input_name)

    def output(self, source, property_name, output=""):
        if not unreal.MaterialEditingLibrary.connect_material_property(
            source, output, getattr(unreal.MaterialProperty, "MP_" + property_name)
        ):
            raise RuntimeError("材质输入连接失败：" + property_name)

    def scalar(self, name, value):
        return self.node("ScalarParameter", name, parameter_name=name, default_value=value)


def make_material(folder, record, destination):
    ident, kind = record["Id"], material_kind(record)
    material = unreal.AssetToolsHelpers.get_asset_tools().create_asset(
        "M_" + ident, destination + "/Materials", unreal.Material, unreal.MaterialFactoryNew()
    )
    if material is None:
        raise RuntimeError("不能创建材质：" + ident)
    graph = Graph(material)
    material.set_editor_property("two_sided", record.get("DoubleSided", False) or kind in ("Hair", "Eyelash"))
    material.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    mode = record.get("AlphaMode", "Opaque")
    # AIT 眼球包含烘焙后的虹膜和巩膜，半透明会暴露眼窝背面；
    # 头发通过写入深度的覆盖方式保证排序稳定。
    if kind == "Eye":
        mode = "Opaque"
    elif kind in ("Hair", "Eyelash"):
        mode = "Mask"
    elif kind == "Tearline":
        mode = "Blend"
    material.set_editor_property(
        "blend_mode",
        {
            "Opaque": unreal.BlendMode.BLEND_OPAQUE,
            "Mask": unreal.BlendMode.BLEND_MASKED,
            "Blend": unreal.BlendMode.BLEND_TRANSLUCENT,
        }[mode],
    )
    material.set_editor_property("opacity_mask_clip_value", record.get("AlphaCutoff", 0.5))
    if kind == "Hair":
        material.set_editor_property("dither_opacity_mask", True)
    if mode == "Blend" and kind != "EyeShadow":
        material.set_editor_property(
            "translucency_lighting_mode", unreal.TranslucencyLightingMode.TLM_SURFACE_PER_PIXEL_LIGHTING
        )
    samples = {}
    for key in ("BaseColor", "Normal", "Metallic", "Roughness", "Occlusion", "Emission", "HairStreakMask"):
        texture = import_texture(folder, record, key, destination + "/Textures")
        if texture:
            sampler = (
                unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL
                if key == "Normal"
                else (
                    unreal.MaterialSamplerType.SAMPLERTYPE_COLOR
                    if key in ("BaseColor", "Emission")
                    else unreal.MaterialSamplerType.SAMPLERTYPE_MASKS
                )
            )
            samples[key] = graph.node(
                "TextureSampleParameter2D", key, parameter_name=key, texture=texture, sampler_type=sampler
            )
    if kind == "EyeShadow":
        # 导出的 RGB 为乘数，白色表示保持原值，并非反照率。
        material.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
        material.set_editor_property(
            "translucency_lighting_mode", unreal.TranslucencyLightingMode.TLM_VOLUMETRIC_NON_DIRECTIONAL
        )
        material.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MODULATE)
        material.set_editor_property("translucency_pass", unreal.MaterialTranslucencyPass.MTP_BEFORE_DOF)
        graph.output(samples["BaseColor"], "EMISSIVE_COLOR", "RGB")
    else:
        for key, prop, channel in (
            ("BaseColor", "BASE_COLOR", "RGB"),
            ("Normal", "NORMAL", "RGB"),
            ("Metallic", "METALLIC", "R"),
            ("Roughness", "ROUGHNESS", "R"),
            ("Occlusion", "AMBIENT_OCCLUSION", "R"),
            ("Emission", "EMISSIVE_COLOR", "RGB"),
        ):
            if key in samples:
                if key == "Emission" and record.get("EmissionStrength", 1.0) != 1.0:
                    light = graph.node("Multiply", "Emission gain")
                    graph.link(samples[key], light, "A", channel)
                    graph.link(graph.scalar("Emission strength", record["EmissionStrength"]), light, "B")
                    graph.output(light, prop)
                else:
                    graph.output(samples[key], prop, channel)
        if "HairStreakMask" in samples:
            uv = graph.node("TextureCoordinate", "Hair streak UV", coordinate_index=record.get("HairStreakUv", 1))
            graph.link(uv, samples["HairStreakMask"], "UVs")
            strength = graph.node("Multiply", "Hair streak strength")
            graph.link(samples["HairStreakMask"], strength, "A", "R")
            graph.link(graph.scalar("Hair streak strength", record.get("HairStreakStrength", 1.0)), strength, "B")
            tint = graph.node(
                "VectorParameter",
                "Hair streak color",
                parameter_name="Hair streak color",
                default_value=unreal.LinearColor(*record.get("HairStreakColor", (1, 1, 1, 1))),
            )
            blend = graph.node("LinearInterpolate", "Hair streak")
            graph.link(samples["BaseColor"], blend, "A", "RGB")
            graph.link(tint, blend, "B")
            graph.link(strength, blend, "Alpha")
            graph.output(blend, "BASE_COLOR")
        if mode != "Opaque":
            graph.output(samples["BaseColor"], "OPACITY_MASK" if mode == "Mask" else "OPACITY", "A")
        if kind == "Skin":
            material.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_SUBSURFACE)
            scatter = graph.node(
                "VectorParameter",
                "Skin scatter tint",
                parameter_name="Skin scatter tint",
                default_value=unreal.LinearColor(0.18, 0.055, 0.03, 1),
            )
            graph.output(scatter, "SUBSURFACE_COLOR")
            graph.output(graph.scalar("Skin density", 0.9), "OPACITY")
            graph.output(graph.scalar("Skin specular", 0.35), "SPECULAR")
        elif kind == "Hair":
            graph.output(graph.scalar("Hair anisotropy", 0.45), "ANISOTROPY")
            # 切线输入与法线使用相同空间；
            # 使用切线空间法线贴图时，(0,1,0) 表示导出 UV 的 V 轴及发丝方向。
            flow = graph.node(
                "VectorParameter",
                "Hair strand direction (tangent-space V)",
                parameter_name="Hair flow direction",
                default_value=unreal.LinearColor(0, 1, 0, 1),
            )
            graph.output(flow, "TANGENT")
            if record.get("SourceShader") in ("Shader Forge/hair_07", "Shader Forge/hair_08"):
                fresnel = graph.node("Fresnel", "Hair viewing angle", exponent=1.0, base_reflect_fraction=0.0)
                smooth = graph.node("OneMinus", "Hair smoothness")
                graph.link(samples["Roughness"], smooth, "", "R")
                extra = graph.node("Max", "Hair extra gloss")
                graph.link(smooth, extra, "A")
                graph.link(graph.scalar("Hair extra gloss", record.get("HairExtraGloss", 0) * 0.8), extra, "B")
                # 原始着色器公式：saturate(1.3 - 2*(1-saturate(N.V)))。
                angle = graph.node("Multiply", "Hair gloss angle", const_b=-2.0)
                graph.link(fresnel, angle, "A")
                offset = graph.node("Add", "Hair angular gloss", const_b=1.3)
                graph.link(angle, offset, "A")
                clamp = graph.node("Clamp", "Hair gloss limit", min_default=0.0, max_default=1.0)
                graph.link(offset, clamp, "")
                multiply = graph.node("Multiply", "Hair angular smoothness")
                graph.link(extra, multiply, "A")
                graph.link(clamp, multiply, "B")
                rough = graph.node("OneMinus", "Hair angular roughness")
                graph.link(multiply, rough, "")
                graph.output(rough, "ROUGHNESS")
                metallic_angle = graph.node("Add", "Hair metallic angle", const_b=1.9)
                graph.link(angle, metallic_angle, "A")
                metallic_clamp = graph.node("Clamp", "Hair metallic limit", min_default=0.0, max_default=1.0)
                graph.link(metallic_angle, metallic_clamp, "")
                metallic_extra = graph.node("Max", "Hair extra metallic")
                graph.link(samples["Metallic"], metallic_extra, "A", "R")
                graph.link(
                    graph.scalar("Hair extra metallic", record.get("HairExtraGloss", 0) * 0.5), metallic_extra, "B"
                )
                metallic = graph.node("Multiply", "Hair angular metallic")
                graph.link(metallic_extra, metallic, "A")
                graph.link(metallic_clamp, metallic, "B")
                graph.output(metallic, "METALLIC")
        elif kind == "Eye":
            graph.output(graph.scalar("Eye specular", 0.65), "SPECULAR")
        elif kind == "Tearline":
            graph.output(graph.scalar("Tear roughness", 0.08), "ROUGHNESS")
            graph.output(graph.scalar("Tear specular", 0.5), "SPECULAR")
    unreal.MaterialEditingLibrary.set_material_usage(material, unreal.MaterialUsage.MATUSAGE_SKELETAL_MESH)
    unreal.MaterialEditingLibrary.layout_material_expressions(material)
    unreal.MaterialEditingLibrary.recompile_material(material)
    unreal.EditorAssetLibrary.set_metadata_tag(material, "HS2_Kind", kind)
    unreal.EditorAssetLibrary.set_metadata_tag(material, "HS2_Id", ident)
    return material


def import_character(directory, destination=None):
    folder = Path(directory).resolve()
    fbx = package_path(folder, "character.fbx")
    manifest = json.loads(package_path(folder, "materials.json").read_text(encoding="utf-8-sig"))
    records = manifest["Materials"]
    ids = [r["Id"] for r in records]
    if not ids or len(ids) != len(set(ids)) or any(not re.fullmatch(r"mat_\d+", ident) for ident in ids):
        raise ValueError("materials.json 材质编号为空、重复或无效。")
    for record in records:
        for key in ("BaseColor", "Normal", "Metallic", "Roughness", "Occlusion", "Emission", "HairStreakMask"):
            if record.get(key):
                package_path(folder, record[key])
        if not record.get("BaseColor"):
            raise ValueError("材质缺少 BaseColor：" + record["Id"])
    base = destination or "/Game/HS2Characters/" + (
        re.sub(r"[^A-Za-z0-9_]", "_", folder.name).strip("_") or "Character"
    )
    if not re.fullmatch(r"/Game/[A-Za-z0-9_/]+", base) or "//" in base or base.endswith("/"):
        raise ValueError("UE 目标目录必须位于 /Game 下，使用字母、数字、下划线和斜杠。")
    target, number = base, 2
    while unreal.EditorAssetLibrary.does_directory_exist(target) or unreal.EditorAssetLibrary.does_asset_exist(target):
        target, number = base + "_" + str(number), number + 1
    unreal.EditorAssetLibrary.make_directory(target)
    options = unreal.FbxImportUI()
    for key, value in dict(
        automated_import_should_detect_type=False,
        import_mesh=True,
        import_as_skeletal=True,
        import_materials=False,
        import_textures=False,
        import_animations=False,
        create_physics_asset=False,
        mesh_type_to_import=unreal.FBXImportType.FBXIT_SKELETAL_MESH,
    ).items():
        options.set_editor_property(key, value)
    mesh_options = options.get_editor_property("skeletal_mesh_import_data")
    for key, value in dict(
        import_morph_targets=True,
        morph_threshold_position=0.00001,
        import_uniform_scale=1.0,
        convert_scene=True,
        convert_scene_unit=True,
        use_t0_as_ref_pose=False,
        normal_import_method=unreal.FBXNormalImportMethod.FBXNIM_IMPORT_NORMALS_AND_TANGENTS,
    ).items():
        mesh_options.set_editor_property(key, value)
    # 显式使用旧版导入工厂，避免 UE 5.5 及以上自动选择 Interchange 并忽略 FbxImportUI，从而改变骨架、比例或材质槽名称。
    assets = import_asset(fbx, target, "SK_Character", options, unreal.FbxFactory())
    meshes = [a for a in assets if isinstance(a, unreal.SkeletalMesh)]
    if not meshes:
        raise RuntimeError("没有导入 Skeletal Mesh；请检查 FBX 导入日志。")
    materials = {r["Id"]: make_material(folder, r, target) for r in records}
    for mesh in meshes:
        slots = mesh.get_editor_property("materials")
        for index, slot in enumerate(slots):
            ident = str(slot.get_editor_property("imported_material_slot_name"))
            if ident not in materials:
                ident = str(slot.get_editor_property("material_slot_name"))
            if ident not in materials:
                raise ValueError("FBX 材质槽在清单中不存在：" + ident)
            slot.set_editor_property("material_interface", materials[ident])
            slots[index] = slot
        mesh.set_editor_property("materials", slots)
    imported_ids = {
        str(slot.get_editor_property("imported_material_slot_name"))
        for mesh in meshes
        for slot in mesh.get_editor_property("materials")
    }
    missing_ids = set(ids) - imported_ids
    if missing_ids:
        raise RuntimeError("UE 丢失材质槽，请用新版 HS2 Manager 重新导出 FBX：" + ", ".join(sorted(missing_ids)))
    unreal.EditorAssetLibrary.save_directory(target, only_if_is_dirty=False, recursive=True)
    unreal.log("HS2 导入完成：" + target + "，材质 " + str(len(materials)) + "。头发抖动透明建议使用 TSR/TAA。")
    return {"destination": target, "meshes": meshes, "materials": materials}


if __name__ == "__main__":
    import_character(Path(__file__).resolve().parent)
