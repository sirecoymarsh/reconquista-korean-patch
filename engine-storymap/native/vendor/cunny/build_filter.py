"""Build the replaceable 네이티브 effect file native-filter/cunny-nvl.dat for ReconquistaHD.dll (Direct3D 11).

Copyright (C) 2026 the Reconquista Korean patch contributors.
This build adapter is free software: you can redistribute it and/or modify it under the terms of the GNU General Public
License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later
version. It is distributed WITHOUT ANY WARRANTY; see GPL-3.0.txt in this folder.

It is the adapter of 「어둠과 모자와 책의 여행자」's screen module (shader_build.py, 2026-12-14) with the paths, the file
name and the header changed. The two CuNNy NVL sources next to it (funnyplanter/CuNNy, commit
906031bb00c15dd6a6bbbaa21c0eb0b724ca8437, magpie/normal) are used unmodified; their headers say GPL version 3 or later.

Each Magpie //!PASS becomes a standalone cs_5_0 shader: the effect's COMMON part, a small interface (cbuffer b0 = input
size and texel size, samplers s0 point / s1 linear, the pass's textures as t0.. and u0..), the pass, and an entry point
with numthreads(64,1,1) where one group covers 8 x 8 input pixels. min16float is compiled as float.
The entry point runs the pass only over one rectangle (ReconquistaHD 1.4, 12-15: only what changed is run again): t15 is
a raw buffer with one entry per pass (16 bytes at (pass - 1) * 16: origin x, y and end x, y, exclusive, in the pixels
the pass writes), group (gx, gy) starts at origin + (gx, gy) * BLOCK_SIZE, and a thread whose pixel is not before the
end does nothing. Every pixel is computed as in a whole-frame run (the passes read no group memory), so a rectangle
gives the same bytes there. The file says, per pass, how far around a pixel the pass reads (radius, in its input
pixels); from that the DLL widens the rectangles.

File layout (little endian): b'CUNNYD12', then two filters (8x32 NVL: 800x600 -> 1600x1200, then 4x16 NVL: -> 3200x2400),
each: u32 pass count, u32 lanes (textures per bank = channels / 4), then per pass u32 BLOCK_SIZE (8, or 16 for the last
pass that writes the 2x output), u32 radius, u32 length + DXBC. (CUNNYD11, 12-15 first build: no region, no block/radius.)

Needs Python 3.10+ and fxc.exe of the Windows 10/11 SDK. Writes only below --out:
    python build_filter.py --out <folder>        ->  <folder>/native-filter/cunny-nvl.dat
To replace the effect, close the game and copy that one file into the game's native-filter folder.
"""
from pathlib import Path
import argparse, concurrent.futures, hashlib, os, re, shutil, struct, subprocess

here = Path(__file__).resolve().parent
MAGIC = b'CUNNYD12'
preamble = """
// Standalone D3D11 interface. Each dispatch covers a block of 8 x 8 input pixels.
cbuffer Extent : register(b0) { uint2 sourceSize; float2 pixelSize; }
SamplerState SP : register(s0);
SamplerState SL : register(s1);
uint2 GetInputSize(){return sourceSize;}
uint2 GetOutputSize(){return sourceSize*2;}
float2 GetInputPt(){return pixelSize;}
float2 GetOutputPt(){return pixelSize*.5;}
uint2 Rmp8x8(uint i){return uint2(i&7,i>>3);}
// ReconquistaHD: the rectangle each pass runs over (see main at the end)
ByteAddressBuffer NfRegion : register(t15);
"""


def find_fxc():
    if os.environ.get('FXC'):
        return os.environ['FXC']
    kits = Path(os.environ.get('ProgramFiles(x86)', 'C:/Program Files (x86)')) / 'Windows Kits/10/bin'
    return shutil.which('fxc.exe') or str(sorted(kits.glob('*/x64/fxc.exe'))[-1])


def u(n):
    return struct.pack('<I', n)


def convert(key, out, fxc, env):
    stem = 'CuNNy-' + key + '-NVL'
    src = (here / (stem + '.hlsl')).read_text('utf-8-sig')
    pieces = re.split(r'(?=^//!PASS \d+\s*$)', src, flags=re.M)
    common = pieces[0].split('//!COMMON\n', 1)[1].split('//!TEXTURE', 1)[0]
    copy = src.split('//!MAGPIE EFFECT')[0]
    assert len(pieces) > 2
    root = out / 'passes' / key
    root.mkdir(parents=True, exist_ok=True)

    def single(idx):
        part = pieces[idx]

        def names(tag):
            return re.search('//!' + tag + ' (.*)', part).group(1).strip().split(', ')
        read = names('IN')
        write = names('OUT')
        size = int(re.search('//!BLOCK_SIZE (.*)', part).group(1))
        assert size in [8, 16] and len(write) <= 8 and len(read) <= 9
        assert (size == 16) == (idx == len(pieces) - 1), (key, idx, size)     # the last pass alone writes the 2x output
        # how far around its pixel the pass reads: the offsets of its point samples (L*(x, y) / O(t, x, y), in input
        # pixels), and 1 for the linear sample of the input the last pass adds (between the input pixels next to it)
        offs = [abs(float(v)) for m in re.finditer(r'\b(?:L\d+\(|O\(\w+, )(-?\d+(?:\.\d+)?), (-?\d+(?:\.\d+)?)\)', part) for v in m.groups()]
        assert offs and '.Load(' not in part and 'Gather' not in part and 'groupshared' not in part, (key, idx)
        assert part.count('SampleLevel(') == part.count('SampleLevel(SL, '), (key, idx)
        radius = max(int(-(-max(offs) // 1)), 1 if 'SampleLevel(SL, ' in part else 0)
        assert 1 <= radius <= 4, (key, idx, radius)
        interface = ''.join(f'Texture2D<float4> {s} : register(t{i});\n' for i, s in enumerate(read)) + \
            ''.join(f'RWTexture2D<float4> {s} : register(u{i});\n' for i, s in enumerate(write))
        ending = (f'\n[numthreads(64,1,1)] void main(uint3 tid:SV_GroupThreadID,uint3 group:SV_GroupID){{\n'
                  f'\tuint4 r = NfRegion.Load4({(idx - 1) * 16});\n'
                  f'\tuint2 start = r.xy + group.xy * {size};\n'
                  f'\tuint2 p = start + Rmp8x8(tid.x) * {size // 8};\n'
                  f'\tif (p.x >= r.z || p.y >= r.w) return;\n'
                  f'\tPass{idx}(start, tid);\n}}\n')
        h = (copy + preamble + interface + common + part + ending).replace('min16float', 'float')
        target = root / ('pass%d.hlsl' % idx)
        dest = target.with_suffix('.cso')
        if not (dest.exists() and target.exists() and target.read_text('utf8') == h):
            target.write_text(h, encoding='utf8', newline='\n')
            proc = subprocess.run([str(fxc), '/nologo', '/T', 'cs_5_0', '/E', 'main', '/O3', '/Qstrip_debug', '/Qstrip_reflect',
                                   '/Qstrip_priv', '/Fo', str(dest), str(target)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env)
            if proc.returncode:
                raise RuntimeError(proc.stdout.decode('cp949', 'replace')[:900])
        blob = dest.read_bytes()
        assert blob[:4] == b'DXBC' and len(blob) < 524288
        return u(size) + u(radius) + u(len(blob)) + blob
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        result = list(pool.map(single, range(1, len(pieces))))
    data = u(len(result)) + u(int(key.split('x')[-1]) // 4) + b''.join(result)
    print(key, len(result), 'passes,', len(data), 'bytes', hashlib.sha256(data).hexdigest()[:16], 'block/radius',
          [struct.unpack_from('<2I', r)[:2] for r in result], flush=True)
    return data


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--out', required=True, help='a writable folder outside the game and the source tree')
    a = ap.parse_args()
    out = Path(a.out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ)
    tmp = out / 'temp'
    tmp.mkdir(exist_ok=True)
    env['TEMP'] = env['TMP'] = str(tmp)
    fxc = find_fxc()
    data = MAGIC + convert('8x32', out, fxc, env) + convert('4x16', out, fxc, env)
    folder = out / 'native-filter'
    folder.mkdir(exist_ok=True)
    p = folder / 'cunny-nvl.dat'
    p.write_bytes(data)
    print(p, len(data), hashlib.sha256(data).hexdigest(), 'fxc', fxc)


if __name__ == '__main__':
    main()
