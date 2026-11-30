#!/usr/bin/env python3
"""Рендер 24 кадров оборота модели из .glb для приложения «Блоб»: python3 tools/render_blob.py model.glb
Нужно: pip install trimesh pyrender pillow "pyopengl==3.1.6"; запуск с PYOPENGL_PLATFORM=egl (без окна)."""
import sys, trimesh, pyrender, numpy as np
from PIL import Image, ImageEnhance
s = trimesh.load(sys.argv[1])
scene = pyrender.Scene.from_trimesh_scene(s, bg_color=[0, 0, 0, 0], ambient_light=[0.55] * 3)
nodes = list(scene.mesh_nodes); S = 320
cp = np.eye(4); cp[2, 3] = 3.8
scene.add(pyrender.PerspectiveCamera(yfov=np.radians(32)), pose=cp)
scene.add(pyrender.DirectionalLight(color=[1, 1, 1], intensity=3.0),
          pose=trimesh.transformations.rotation_matrix(np.radians(-25), [1, 0, 0]))
r = pyrender.OffscreenRenderer(S, S)
for i in range(24):
    R = trimesh.transformations.rotation_matrix(2 * np.pi * i / 24, [0, 1, 0])
    for n in nodes: scene.set_pose(n, R)
    c, _ = r.render(scene)
    ImageEnhance.Brightness(Image.fromarray(c[:, :, :3])).enhance(1.45).save(
        f"assets/blob/f{i:02d}.jpg", quality=80, progressive=False)
