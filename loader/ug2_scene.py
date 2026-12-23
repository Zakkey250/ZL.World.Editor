"""Stage Y-up scene geometry for the UG2 section compiler."""
from collections import defaultdict
from pathlib import Path
import struct
import sys

import numpy as np
from PIL import Image

from editor_mesh import read_editor_mesh


def write_obj(source, destination):
    meshes, _, materials, physics, _, _ = read_editor_mesh(source)
    with destination.with_suffix(".contacts").open("wb") as output:
        if physics is not None:
            triangles, walls, surfaces = physics
            if len(triangles) > 24000:
                raise ValueError("UG2 contact export is limited to 24000 triangles per package.")
            for triangle, wall, road in zip(triangles, walls, surfaces):
                xyz = triangle[:, [2, 0, 1]] * [1, -1, 1]
                output.write(struct.pack("<9fBB", *xyz.ravel(), int(wall), int(road)))
    with destination.with_suffix(".mtl").open("w", encoding="ascii") as mtl:
        for key, data in materials.items():
            width, height = np.frombuffer(data[:8], "<u4")
            filename = f"texture-{key}.png"
            Image.frombytes("RGBA", (int(width), int(height)), data[20:]).save(destination.parent / filename)
            mtl.write(f"newmtl tex{key}\nKd 1 1 1\nmap_Kd {filename}\n")
    buckets = defaultdict(list)
    for _, key, vertices, faces in meshes:
        centers = vertices[faces][:, :, (0, 2)].mean(axis=1)
        cells = np.floor(centers / 160).astype(int)
        groups = defaultdict(list)
        for index, cell in enumerate(cells):
            groups[tuple(cell)].append(index)
        for cell, group in groups.items():
            buckets[cell].append((key, vertices, faces[group]))
    count = 1
    with destination.open("w", encoding="ascii", newline="\n") as obj:
        obj.write(f"mtllib {destination.with_suffix('.mtl').name}\n")
        for number, groups in enumerate(buckets.values()):
            for group_index, (key, vertices, faces) in enumerate(groups):
                for part, lower in enumerate(range(0, len(faces), 16000)):
                    chunk = faces[lower:lower + 16000]
                    unique, local = np.unique(chunk, return_inverse=True)
                    obj.write(f"o ZL_{number}_{group_index}_{part}\n")
                    for x, y, z, u, v in vertices[unique, :5]:
                        obj.write(f"v {x:.6f} {y:.6f} {z:.6f}\nvt {u:.6f} {1-v:.6f}\n")
                    obj.write(f"usemtl tex{key}\n")
                    for face in local.reshape(-1, 3) + count:
                        obj.write("f " + " ".join(f"{i}/{i}" for i in face) + "\n")
                    count += len(unique)


if __name__ == "__main__":
    write_obj(Path(sys.argv[1]), Path(sys.argv[2]))
