# Blender без окна: чужая модель -> OBJ с картинками. Запускает SDK: blender ... --python to_obj.py -- откуда папка
import os
import sys
import bpy

source, folder = sys.argv[sys.argv.index("--") + 1:][:2]
ext = os.path.splitext(source)[1].lower()
if ext == ".blend":
    bpy.ops.wm.open_mainfile(filepath=source, load_ui=False, use_scripts=False)
else:
    bpy.ops.wm.read_factory_settings(use_empty=True)
    # Что умеет Blender, зависит от версии: берём первую команду, которая в нём есть.
    commands = {
        ".fbx": ("wm.fbx_import", "import_scene.fbx"),
        ".stl": ("wm.stl_import", "import_mesh.stl"),
        ".ply": ("wm.ply_import", "import_mesh.ply"),
        ".dae": ("wm.collada_import",),
        ".usd": ("wm.usd_import",), ".usda": ("wm.usd_import",), ".usdc": ("wm.usd_import",), ".usdz": ("wm.usd_import",),
        ".abc": ("wm.alembic_import",),
        ".glb": ("import_scene.gltf",), ".gltf": ("import_scene.gltf",),
    }
    for name in commands.get(ext, ()):
        group, command = name.split(".")
        if command in dir(getattr(bpy.ops, group)):
            getattr(getattr(bpy.ops, group), command)(filepath=source)
            break
    else:
        print("XRSDK: этот Blender не открывает " + ext + ", сохраните модель в FBX или GLB")
        sys.exit(3)
scene = bpy.context.scene
for o in [o for o in scene.objects if o.hide_render]:  # заготовки, которых не видно на картинке
    bpy.data.objects.remove(o)
if not any(o.type in {"MESH", "CURVE", "SURFACE", "FONT", "META"} for o in scene.objects):
    print("XRSDK: в файле нет моделей")
    sys.exit(3)


def picture_before(socket, seen):
    """Ближайшая картинка по проводам назад: цвет часто идёт не прямо из неё, а через смешивание."""
    for link in socket.links:
        if link.from_node in seen:
            continue
        seen.add(link.from_node)
        if link.from_node.type == "TEX_IMAGE" and link.from_node.image:
            return link.from_node
        for i in link.from_node.inputs:
            if found := picture_before(i, seen):
                return found
    return None


scene.view_settings.view_transform = "Standard"
saved = {}
for m in bpy.data.materials:
    if not m.node_tree:
        continue
    for node in m.node_tree.nodes:
        if node.type != "BSDF_PRINCIPLED":
            continue
        color = node.inputs["Base Color"]
        if not (found := picture_before(color, set())):
            continue
        m.node_tree.links.new(found.outputs["Color"], color)
        image = found.image
        if image in saved:
            continue
        # Картинка может лежать внутри самой модели или с битым путём: кладём свою копию рядом с OBJ.
        stem = os.path.splitext(os.path.basename(image.name.replace("\\", "/")))[0] or "picture"
        name = stem
        while name in saved.values():
            name += "_"
        try:
            scene.render.image_settings.file_format = "PNG"
            image.save_render(os.path.join(folder, name + ".png"), scene=scene)
            saved[image] = name
        except RuntimeError as e:
            print("картинка не сохранилась:", image.name, e)
            m.node_tree.links.remove(color.links[0])
for image, name in saved.items():
    copy = bpy.data.images.load(os.path.join(folder, name + ".png"))
    for m in bpy.data.materials:
        for node in m.node_tree.nodes if m.node_tree else ():
            if node.type == "TEX_IMAGE" and node.image == image:
                node.image = copy
bpy.ops.wm.obj_export(filepath=os.path.join(folder, "model.obj"), export_eval_mode="DAG_EVAL_RENDER", export_triangulated_mesh=True,
                      path_mode="RELATIVE", export_animation=False)
