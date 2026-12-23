"""Convert an editor placement GLB into an offline W2C/MW geometry page using Blender."""
import argparse
import hashlib
import json
import math
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

import bpy


def require(ok, why):
    if not ok:
        raise ValueError(why)


def bank_for(index_path, material):
    with index_path.open("rb") as stream:
        head = stream.read(256)
        require(head[:8] == b"W2SRCI1\0", "Select the W2C World/L5RA.w2i index")
        start, count, blocks, block_table = struct.unpack_from("<QIIQ", head, 40)
        require(start == 256 and count <= 250000 and blocks <= 1000000, "Invalid W2C index")
        entries = stream.read(128 * count)
        require(len(entries) == 128 * count, "Incomplete W2C index")
        bank = texture = None
        if len(material) == 8:
            try:
                texture = int(material, 16)
            except ValueError:
                pass
        for offset in range(0, len(entries), 128):
            kind = struct.unpack_from("<I", entries, offset + 32)[0]
            if kind != 11 and (texture is not None or kind != 32):
                continue
            pos, size = struct.unpack_from("<QI", entries, offset + 64)
            require(0 < size <= 65536, "Invalid material metadata")
            stream.seek(pos)
            meta = json.loads(stream.read(size))
            if kind == 11 and meta["sourceKey"] == "effective-materials":
                bank = entries[offset:offset + 128]
            elif kind == 32 and not meta.get("variant"):
                name = meta.get("source", {}).get("texture", {}).get("Name", "")
                if name.upper() == material.upper():
                    texture = int(meta["sourceTextureHash"], 16)
        require(bank is not None and texture is not None, "Texture or effective material bank not found: "+material)
        first, n = struct.unpack_from("<II", bank, 48)
        require(first + n <= blocks, "Invalid material block list")
        out = bytearray()
        for i in range(first, first + n):
            stream.seek(block_table + i * 64)
            row = stream.read(64)
            pos, stored, decoded, codec, role = struct.unpack_from("<QIIHH", row)
            require(codec == 0 and stored == decoded and stored <= 16777216 and role in (2, 3), "Unsupported W2C block")
            volume = "STREAML5RA.w2d" if role == 2 else "L5RA.w2m"
            with index_path.with_name(volume).open("rb") as data:
                volume_head = data.read(256)
                require(volume_head[96:192] == head[96:192], "Mixed W2C generations")
                data.seek(pos)
                chunk = data.read(stored)
            require(len(chunk) == stored and hashlib.sha256(chunk).digest() == row[32:64], "Damaged W2C material block")
            out.extend(chunk)
        require(hashlib.sha256(out).digest() == bank[88:120] and out[:8] == b"W2MATB1\0", "Damaged material bank")
    count = struct.unpack_from("<I",out,12)[0]
    require(any(struct.unpack_from("<I",out,p)[0] == texture and
                struct.unpack_from("<I",out,p+4)[0] != 1 and struct.unpack_from("<I",out,p+8)[0] == 0
                for p in range(128,128+88*count,88)), "An opaque W2C material is required")
    return out, texture


def geometry():
    vertices, indices, unique = bytearray(), bytearray(), {}
    lo, hi = [math.inf]*3, [-math.inf]*3
    graph = bpy.context.evaluated_depsgraph_get()
    for ob in bpy.context.scene.objects:
        if ob.type != "MESH":
            continue
        evaluated = ob.evaluated_get(graph)
        mesh = evaluated.to_mesh()
        try:
            mesh.calc_loop_triangles()
            uv = mesh.uv_layers.active
            colors = mesh.color_attributes.active_color
            matrix = evaluated.matrix_world
            normal_matrix = matrix.to_3x3().inverted().transposed()
            flipped = matrix.to_3x3().determinant() < 0
            for tri in mesh.loop_triangles:
                for loop_id in (reversed(tri.loops) if flipped else tri.loops):
                    vi = mesh.loops[loop_id].vertex_index
                    p = matrix @ mesh.vertices[vi].co
                    normal = (normal_matrix @ mesh.corner_normals[loop_id].vector).normalized()
                    require(all(math.isfinite(v) for v in (*p,*normal)), "Non-finite mesh transform")
                    tex = uv.data[loop_id].uv if uv else (p.x/4, p.y/4)
                    rgb = colors.data[loop_id if colors.domain == "CORNER" else vi].color_srgb[:3] if colors else (1,1,1)
                    color = 0xff000000 | sum(round(max(0,min(1,v))*255)<<shift for v,shift in zip(rgb,(16,8,0)))
                    record = struct.pack("<6fI3f",*p,*normal,color,tex[0],1-tex[1],1)
                    index = unique.get(record)
                    if index is None:
                        index = len(unique)
                        unique[record] = index
                        vertices.extend(record)
                        for j in range(3):
                            lo[j],hi[j] = min(lo[j],p[j]),max(hi[j],p[j])
                    indices.extend(struct.pack("<I",index))
        finally:
            evaluated.to_mesh_clear()
    require(indices, "No triangles to export")
    return vertices, indices, lo+hi


def export(glb, world_index, repacker, output, section, material):
    require(0 <= section <= 65535, "Section number outside range")
    bank,texture = bank_for(world_index,material)
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.gltf(filepath=str(glb))
    vb,ib,bounds = geometry()
    vc,ic = len(vb)//40,len(ib)//4
    head = bytearray(128)
    head[:8] = b"W2ORCL2\0"
    struct.pack_into("<12I6f",head,8,1,128,section,vc,ic,1,1,1,ic,1,1,0,*bounds)
    draw = struct.pack("<5I6f",texture,0,vc,0,ic,*bounds)
    with tempfile.TemporaryDirectory(prefix="zl-page-",dir=output.parent) as folder:
        tmp=Path(folder)
        oracle=tmp/"mesh.oracle"
        with oracle.open("wb") as f:
            for part in (head,vb,ib,draw,b"\xff"*64,bytes(4),ib,struct.pack("<4I",0,0,ic,0)):
                f.write(part)
        (tmp/"material.bank").write_bytes(bank)
        page=tmp/"section.w2p"
        proc=subprocess.run([str(repacker),str(oracle),str(tmp/"material.bank"),str(page),"--lz4"],capture_output=True,timeout=120)
        require(proc.returncode == 0, (proc.stderr or proc.stdout).decode(errors="replace")[-1200:])
        result=page.read_bytes()
        require(result[:8]==b"W2GPAGE2" and struct.unpack_from("<I",result,16)[0]==section and struct.unpack_from("<I",result,28)[0]==ic,"Page verification failed")
        require(result[136:168]==hashlib.sha256(oracle.read_bytes()).digest() and result[168:200]==hashlib.sha256(bank).digest(),"Page source mismatch")
        header=bytearray(result[:256])
        crc=struct.unpack_from("<I",header,200)[0]
        header[200:204]=bytes(4)
        require(zlib.crc32(header)==crc,"Page header CRC failed")
        page.replace(output)
    return {"section":section,"triangles":ic//3,"bounds":bounds,"texture":f"{texture:08X}"}


if __name__=="__main__":
    parser=argparse.ArgumentParser()
    for field in ("glb","world_index","repacker","output"):
        parser.add_argument(field,type=Path)
    parser.add_argument("section",type=int)
    parser.add_argument("material")
    args=parser.parse_args(sys.argv[sys.argv.index("--")+1:])
    print("ZL_RESULT "+json.dumps(export(**vars(args))))
