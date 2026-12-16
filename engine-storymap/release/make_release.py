"""레콩키스타 한국어 패치 배포 꾸러미 만들기 (Claude, 2026-11-21).

길티 크라운 PC 패치(Y:\\AI\\gclx-release-1121)와 같은 꼴: 게임 폴더에 압축을 풀고 한국어패치_설치.bat.
  - 바뀐 원본 6개(exe·scenario.arc·data.arc·data1.arc·fastdata.arc·movie\\Recon_OP800_H.mpg)는 xdelta3 차분과 되돌림 차분.
    (data1.arc 는 1.2 부터: 떠오르는 대사 그림 9장, tools/floating_text)
    원작 자료를 통째로 싣지 않는다. 원본 크기가 다르면 경고만 하고 시도한다(사용자 방침).
  - 새 파일(DLL·글꼴·이야기 지도·새 연표·사용 허락 문서)은 KoreanPatch\\files 에서 복사.
  - 4K 그림(hires*·hires-sprites.txt·prefetch.bin)은 「고화질 묶음」 따로. 없어도 DLL은 1배 그림을 키워 쓴다.
  - 개인·개발 파일은 싣지 않는다: savedata, storymap-read.bin, review-unlock.enabled(검수용 개방은 꺼진 채 시작),
    *.ini(없으면 기본값: CG 4K·새 연표 모양), 로그, BUILD-IDENTITY, hires-manifest.
  - 설정 저장 자리(REG_LOCAL)는 ReconquistaKR(시제품 사본 이름 대신). 원작 키를 쓰면 원작의 글꼴 설정이 섞인다.
  - hires\\ PNG 는 JXL 이 없는 것만(JXL 이 있으면 DLL 이 JXL 을 읽는다).

python make_release.py --src <실행본> --dll <ReconquistaHD.dll> --ver 1.0 --out Y:\\AI\\reconquista-release\\<이름>
"""
import argparse, hashlib, json, os, re, shutil, struct, subprocess, sys, time, zipfile, zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent
PROJ = HERE.parent
sys.path.insert(0, str(PROJ / 'tools'))
sys.dont_write_bytecode = True
import make_runtime as M  # noqa: E402

ORIG = Path(r'P:\AI\Codex\projects\migrated-from-c\onedrive-chatgpt\레콘퀴스타\research\disc')   # 디스크 원본 그대로
XDELTA = Path(r'P:\AI\demonbane-ps2-kr\release\pkg\tools\xdelta3.exe')                         # 3.2.0, Apache-2.0
JXL_SRC = Path(r'P:\AI\Codex\projects\reconquista_flowchart_20261024\build\src-libjxl\libjxl')   # the DLL's libjxl source (its licenses)
NF_VENDOR = PROJ / 'native' / 'vendor' / 'cunny'   # 1.4 cunny: 네이티브 효과의 고치지 않은 원본 셰이더·빌드 도구·사용 허가서·고지(GPL 3 이상)
FONT_LICENSE = Path(r'P:\AI\Codex\projects\migrated-from-c\onedrive-chatgpt\레콘퀴스타\builds\body-ui-20261023-v16-ui-rest\font\LICENSE.txt')
EXE = 'レコンキスタ.exe'
REG = 'ReconquistaKR'
# (게임 폴더 안 이름, 원본 경로, 차분 이름)
TARGETS = [(EXE, ORIG / 'bin' / EXE, 'exe'), ('scenario.arc', ORIG / 'scenario.arc', 'scenario'), ('data.arc', ORIG / 'data.arc', 'data'),
           ('data1.arc', ORIG / 'data1.arc', 'data1'),
           ('fastdata.arc', ORIG / 'fastdata.arc', 'fastdata'), ('movie\\Recon_OP800_H.mpg', ORIG / 'movie' / 'Recon_OP800_H.mpg', 'movie')]
UNCHANGED = ['data2.arc', 'slowdata.arc', 'stream.arc', 'voice.arc']
HD_ITEMS = ['hires-jxl', 'hires-patch', 'hires-sprites.txt', 'prefetch.bin']
# 1.4 (12-15 사용자): 실시간 업스케일링의 타이틀. 1배 타이틀의 작은 글씨(한 글자 약 11점)는 업스케일러가 획을 지어내므로
# 그 타이틀 하나만 고화질 묶음과 같은 4K 파일을 본패치의 native-title 에 싣는다(DLL: 묶음이 없으면 이 폴더의 그림만 4K 판을
# 갖고, 실시간 업스케일링은 4K 판을 보여 준다. 묶음이 있으면 아무것도 바뀌지 않는다). 세 장(메뉴 칸만 다름) 가운데 c1e942c6.
NATIVE_TITLE = ['c1e942c6']


def sha(p):
    h = hashlib.sha256()
    with open(p, 'rb') as f:
        for b in iter(lambda: f.read(1 << 22), b''):
            h.update(b)
    return h.hexdigest()


def xd(*args):
    r = subprocess.run([str(XDELTA), *map(str, args)], capture_output=True, text=True)
    if r.returncode:
        raise RuntimeError(f'xdelta3 {args}: {r.stderr}')


def window(*paths):
    n = max(os.path.getsize(p) for p in paths)
    b = 1 << 20
    while b < n:
        b <<= 1
    return min(b, 1 << 30)


def cp949(text):
    return text.replace('\r\n', '\n').replace('\n', '\r\n').encode('cp949')


def checked_story_files(src):
    """Validate the map, voice identifiers and each pair of checkpoint files before packing."""
    story = (src / 'storymap.bin').read_bytes()
    scenario = (src / 'scenario.arc').read_bytes()
    crc = zlib.crc32(story)
    voices = (src / 'storymap-voice.bin').read_bytes()
    magic, voice_crc, count = struct.unpack_from('<8sII', voices)
    if magic != b'RKSV0001' or voice_crc != crc or not count:
        raise ValueError('storymap-voice.bin 음성 표와 storymap.bin CRC가 다릅니다.')
    offset, previous = 16, -1
    for _ in range(count):
        order, length = struct.unpack_from('<iB', voices, offset)
        offset += 5
        if order <= previous or not length or offset + length > len(voices):
            raise ValueError('음성 표의 순번 또는 길이가 올바르지 않습니다.')
        voices[offset:offset + length].decode('cp932')
        previous = order
        offset += length
    if offset != len(voices):
        raise ValueError('음성 표 길이가 다릅니다.')

    folder = src / 'storymap-seeds'
    blob = (folder / 'seeds.idx').read_bytes()
    header, sc_len, sc_crc, map_len, map_crc, total = struct.unpack_from('<8s5I', blob)
    if (header != b'RKSD0003' or blob[-8:] != b'RKSDEND!' or len(blob) != 36 + total * 88 or
            (sc_len, sc_crc, map_len, map_crc) != (len(scenario), zlib.crc32(scenario), len(story), crc)):
        raise ValueError('seeds.idx와 시나리오 또는 지도가 일치하지 않습니다.')
    ids, files = set(), {'seeds.idx'}
    for i in range(total):
        row = struct.unpack_from('<6I', blob, 28 + 88 * i)
        ids.add(row[0])
        for j, letter in ((0, 's'), (3, 'p')):
            name = f'{letter}{row[j]}.sav'
            data = (folder / name).read_bytes()
            if (len(data), zlib.crc32(data)) != row[j + 1:j + 3]:
                raise ValueError(f'저장지점 파일이 인덱스와 다릅니다. {name}')
            files.add(name)
    if len(ids) != total or not total:
        raise ValueError('저장지점 수가 일치하지 않습니다.')
    return sorted(files), {'map_crc': f'{crc:08x}', 'scenario_crc': f'{sc_crc:08x}', 'voices': count, 'seeds': total}


def caption_files(src):
    """Only Korean PNGs used by this build, including the voice and music cue tables."""
    found = {p.name: p for p in (src / 'ko-cards').glob('*.png')
             if re.fullmatch(r'(?:[0-9a-f]{8}|voice-\d{2,3})\.png', p.name)}
    required = set()
    for name in ('caption-data.inc', 'gallery.inc'):
        source = (PROJ / 'native' / name).read_text('utf-8-sig')
        pages = re.findall(r'\{\s*\d+\s*,\s*\d+\s*,\s*\d+\s*,\s*(\d+)\s*,\s*\d+\s*,\s*\d+\s*\}', source)
        if not pages:
            raise ValueError(f'{name}에서 자막 표를 읽을 수 없습니다.')
        required.update(f'voice-{int(n):02d}.png' for n in pages)
    code = (PROJ / 'native' / 'ReconquistaHD.cpp').read_text('utf-8-sig')
    # The switch tables use the same CRC-32 file keys as LoadHD.
    for func in ('RkEDAsset', 'RkDialogueCard'):
        table = code.split('static bool ' + func + '(uint32_t k){', 1)[1].split('default:', 1)[0]
        required.update(k + '.png' for k in re.findall(r'case 0x([0-9a-f]{8})u:', table))
    if required != set(found):
        raise ValueError(f'ko-cards 구성 불일치. 누락 {sorted(required - set(found))}, 추가 {sorted(set(found) - required)}')
    for name in sorted(found):
        with found[name].open('rb') as h:
            if h.read(8) != b'\x89PNG\r\n\x1a\n':
                raise ValueError(name)
    return [found[name] for name in sorted(found)]


def member_hashes(files, hd, generated):
    basic = {name: sha(p) if p else hashlib.sha256(generated[name]).hexdigest() for name, p in files.items()}
    artwork = {name: sha(p) for name, p in hd.items()}
    return basic, artwork


def pack_hd(src, main_zip, hd_zip, man):
    # Use the exact list from the main patch even when the two archives are made separately.
    if sha(main_zip) != man['zips'][main_zip.name]['sha256']:
        raise ValueError('본패치 ZIP이 바뀌었습니다.')
    with zipfile.ZipFile(main_zip) as z:
        records = z.read('KoreanPatch/files.sha256')
    if hashlib.sha256(records).hexdigest() != man['file_list_sha256']:
        raise ValueError('본패치의 고화질 파일 목록이 손상됐습니다.')
    hd = {}
    for line in records.decode('utf8').splitlines():
        kind, checksum, name = line.split('|')
        if kind != 'H':
            continue
        p = Path(name)
        if p.anchor or '..' in p.parts or ':' in name or p.parts[0] not in (*HD_ITEMS, 'hires', 'movie-hd') or name in hd:
            raise ValueError(name)
        hd[name] = checksum
    if len(hd) != man['hd_files'] or 'movie-hd\\Recon_OP800_H.mp4' not in hd:
        raise ValueError('고화질 묶음 파일 수 또는 오프닝을 확인하세요.')
    tmp = hd_zip.with_suffix('.zip.partial')
    with zipfile.ZipFile(tmp, 'w', zipfile.ZIP_STORED, allowZip64=True) as z:
        for name, checksum in hd.items():
            data = src / name
            if sha(data) != checksum:
                raise ValueError(f'본패치 작성 후 파일이 바뀌었습니다. {name}')
            z.write(data, name.replace('\\', '/'))
    os.replace(tmp, hd_zip)
    man['zips'][hd_zip.name] = {'bytes': hd_zip.stat().st_size, 'sha256': sha(hd_zip)}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--src', required=True)
    ap.add_argument('--dll', required=True)
    ap.add_argument('--ver', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--trial', action='store_true', help='시험 꾸러미: 읽어보기 맨 위에 배포 금지 표시')
    ap.add_argument('--part', choices=['both', 'main', 'hd'], default='both', help='본패치를 검증한 후 고화질 묶음을 따로 만들 수 있습니다.')
    a = ap.parse_args()
    src, out = Path(a.src), Path(a.out)
    work, dist = out / 'work', out / 'out'
    for d in (work / 'delta', work / 'patched', dist):
        d.mkdir(parents=True, exist_ok=True)
    t0 = time.time()
    tag = f'레콩키스타_한국어패치_{a.ver}'
    main_zip, hd_zip = dist / f'{tag}_본패치.zip', dist / f'{tag}_고화질묶음.zip'
    if a.part == 'hd':
        manifest = dist / 'manifest.json'
        man = json.loads(manifest.read_text('utf8'))
        if man['version'] != a.ver or man['files']['ReconquistaHD.dll'] != sha(a.dll):
            raise ValueError('본패치 버전 또는 DLL이 다릅니다.')
        pack_hd(src, main_zip, hd_zip, man)
        man['hd_seconds'] = round(time.time() - t0)
        manifest.write_text(json.dumps(man, ensure_ascii=False, indent=1), 'utf8')
        print(json.dumps(man['zips'], ensure_ascii=False, indent=1))
        return
    man = {'version': a.ver, 'made': time.strftime('%Y-%m-%d %H:%M'), 'source_runtime': str(src), 'registry_key': REG, 'targets': {}, 'files': {}}

    seed_names, man['story'] = checked_story_files(src)
    captions = caption_files(src)
    man['story']['caption_images'] = len(captions)
    if a.ver == '1.4' and (man['story']['seeds'], man['story']['voices']) != (263, 10327):
        raise ValueError('1.4 저장지점 또는 음성 표 수량이 다릅니다.')
    if sha(a.dll) != sha(src / 'ReconquistaHD.dll'):
        raise ValueError('검수한 실행본과 배포 DLL이 다릅니다.')
    for name in UNCHANGED:      # 원작 그대로여야 하는 묶음: 실행본과 디스크가 같은지
        assert sha(src / name) == sha(ORIG / name), name

    fast = work / 'patched' / 'fastdata.arc'
    M.env_fastdata(src / 'fastdata.arc', fast, {'REG_LOCAL': REG})
    patched = {EXE: src / EXE, 'scenario.arc': src / 'scenario.arc', 'data.arc': src / 'data.arc', 'data1.arc': src / 'data1.arc', 'fastdata.arc': fast,
               'movie\\Recon_OP800_H.mpg': src / 'movie' / 'Recon_OP800_H.mpg'}
    for name, orig, tag in TARGETS:
        new = patched[name]
        fwd, back = work / 'delta' / f'{tag}.vcdiff', work / 'delta' / f'{tag}.restore.vcdiff'
        B = window(orig, new)
        xd('-e', '-9', '-f', '-B', B, '-s', orig, new, fwd)
        xd('-e', '-9', '-f', '-B', B, '-s', new, orig, back)
        chk = work / 'chk.tmp'                       # 두 방향 모두 풀어서 바이트 대조
        xd('-d', '-f', '-B', B, '-s', orig, fwd, chk)
        assert sha(chk) == sha(new), name
        xd('-d', '-f', '-B', B, '-s', new, back, chk)
        assert sha(chk) == sha(orig), name
        chk.unlink()
        man['targets'][name] = {'original_size': orig.stat().st_size, 'original_sha256': sha(orig), 'patched_size': new.stat().st_size,
                                'patched_sha256': sha(new), 'delta_bytes': fwd.stat().st_size, 'restore_bytes': back.stat().st_size, 'window': B}
        print(f'delta {name}: {fwd.stat().st_size/1e6:.1f} MB (+ restore {back.stat().st_size/1e6:.1f} MB)', flush=True)

    # 본 패치에 들어갈 새 파일: 게임 폴더 안 이름 -> 원본 경로
    files = {'ReconquistaHD.dll': Path(a.dll), 'storymap.bin': src / 'storymap.bin',
             'storymap-voice.bin': src / 'storymap-voice.bin'}
    for name in seed_names:
        files['storymap-seeds\\' + name] = src / 'storymap-seeds' / name
    for p in captions:
        files['ko-cards\\' + p.name] = p
    for d, suffixes in [('font', {'.otf'}), ('storymap', {'.jpg', '.png'}), ('chronicle-new', {'.png', '.txt'})]:
        for p in sorted((src / d).rglob('*')):
            if p.is_file() and p.suffix.lower() in suffixes and '.bak' not in p.name.lower():
                files[str(p.relative_to(src))] = p
    files['font\\LICENSE.txt'] = None
    lic = {'licenses\\libjxl-LICENSE.txt': JXL_SRC / 'LICENSE', 'licenses\\libjxl-PATENTS.txt': JXL_SRC / 'PATENTS',
           'licenses\\brotli-LICENSE.txt': JXL_SRC / 'third_party' / 'brotli' / 'LICENSE',
           'licenses\\highway-LICENSE.txt': JXL_SRC / 'third_party' / 'highway' / 'LICENSE',
           'licenses\\highway-LICENSE-BSD3.txt': JXL_SRC / 'third_party' / 'highway' / 'LICENSE-BSD3',
           'licenses\\skcms-LICENSE.txt': JXL_SRC / 'third_party' / 'skcms' / 'LICENSE'}
    files.update(lic)
    # 1.4 6단계 cunny(설계 16.7): 네이티브 효과는 DLL 밖의 바꿔 끼울 수 있는 파일이다. 실행본의 native-filter\cunny-nvl.dat 과 함께
    # 그 소스 전부(고치지 않은 CuNNy NVL 셰이더 둘)·빌드 도구·GPL·LGPL 전문·고지를 native-filter\source 에 싣는다.
    eff = src / 'native-filter' / 'cunny-nvl.dat'
    assert eff.is_file() and eff.read_bytes()[:8] == b'CUNNYD12', f'네이티브 효과 파일이 없거나 틀림(CUNNYD12, 12-15 바뀐 칸 둘레만): {eff}'
    files['native-filter\\cunny-nvl.dat'] = eff
    for name, rel in (('CuNNy-8x32-NVL.hlsl', 'CuNNy-8x32-NVL.hlsl'), ('CuNNy-4x16-NVL.hlsl', 'CuNNy-4x16-NVL.hlsl'), ('build_filter.py', 'build_filter.py'),
                      ('GPL-3.0.txt', 'GPL-3.0.txt'), ('LGPL-3.0.txt', 'LICENSE'), ('필터저작권.txt', '필터저작권.txt')):
        assert (NF_VENDOR / rel).is_file(), rel
        files['native-filter\\source\\' + name] = NF_VENDOR / rel
    man['native_filter'] = {'bytes': eff.stat().st_size, 'sha256': sha(eff)}
    for key in NATIVE_TITLE:
        t = src / 'hires-jxl' / f'{key}.jxl'
        assert t.is_file(), f'실시간 업스케일링 타이틀의 4K 파일이 없음: {t}'
        files[f'native-title\\{key}.jxl'] = t
    man['native_title'] = {key: {'bytes': (src / 'hires-jxl' / f'{key}.jxl').stat().st_size, 'sha256': sha(src / 'hires-jxl' / f'{key}.jxl')} for key in NATIVE_TITLE}
    font_license = ('Reconquista KR / Reconquista KR Serif 글꼴은 Adobe 의 Source Han Sans · Source Han Serif 를 고친 것입니다.\n'
                    'Copyright 2014-2021 Adobe (http://www.adobe.com/), with Reserved Font Name \'Source\'.\n'
                    'Copyright 2017-2024 Adobe (http://www.adobe.com/), with Reserved Font Name \'Source\'.\n\n').encode('utf-8') + FONT_LICENSE.read_bytes()
    generated = {'font\\LICENSE.txt': font_license}

    # Distribution keeps the legacy movie delta, with the 4K viewing copy in the optional art pack.
    movie_hd = src / 'movie-hd' / 'Recon_OP800_H.mp4'
    if not movie_hd.is_file():
        raise FileNotFoundError(movie_hd)
    hd = {'movie-hd\\Recon_OP800_H.mp4': movie_hd}
    pngs_needed = 0
    jxl = {p.stem for p in (src / 'hires-jxl').glob('*.jxl')}
    for p in sorted((src / 'hires').glob('*.png')):
        if p.stem not in jxl:
            hd['hires\\' + p.name] = p
            pngs_needed += 1
    for item in HD_ITEMS:
        p = src / item
        if p.is_dir():
            for q in sorted(p.rglob('*')):
                if q.is_file() and q.suffix.lower() == '.jxl' and '.bak' not in q.name.lower():
                    hd[str(q.relative_to(src))] = q
        else:
            hd[item] = p
    man['hd_png_kept'] = pngs_needed

    man['files'], hd_hashes = member_hashes(files, hd, generated)
    # Relative paths and output hashes only. Never distribute development manifests or personal data.
    listing = [(k, name, checksum) for k, group in [('M', man['files']), ('H', hd_hashes)]
               for name, checksum in sorted(group.items())]
    listing += [('T', name, info['patched_sha256']) for name, info in man['targets'].items()]
    records = ''.join(f'{kind}|{checksum}|{name}\n' for kind, name, checksum in listing).encode('utf8')
    man['file_list_sha256'] = hashlib.sha256(records).hexdigest()
    texts = make_texts(a.ver, a.trial, man)
    with zipfile.ZipFile(main_zip, 'w', zipfile.ZIP_DEFLATED, compresslevel=6) as z:
        for name, data in texts.items():
            z.writestr(name, data)
        z.write(XDELTA, 'KoreanPatch/tools/xdelta3.exe')
        z.writestr('KoreanPatch/files.sha256', records)
        z.write(JXL_SRC / 'third_party' / 'highway' / 'LICENSE', 'KoreanPatch/tools/Apache-2.0.txt')
        for _, _, key in TARGETS:
            for ending in ('.vcdiff', '.restore.vcdiff'):
                f = work / 'delta' / (key + ending)
                z.write(f, 'KoreanPatch/delta/' + f.name, compress_type=zipfile.ZIP_STORED)
        for name, p in files.items():
            arc = 'KoreanPatch/files/' + name.replace('\\', '/')
            if p is None:
                z.writestr(arc, generated[name])
            else:
                z.write(p, arc)
    print(f'본패치 {main_zip.stat().st_size:,} bytes', flush=True)
    man['hd_files'] = len(hd)
    man['zips'] = {main_zip.name: {'bytes': main_zip.stat().st_size, 'sha256': sha(main_zip)}}
    if a.part == 'both':
        pack_hd(src, main_zip, hd_zip, man)
    man['seconds'] = round(time.time() - t0)
    (dist / 'manifest.json').write_text(json.dumps(man, ensure_ascii=False, indent=1), 'utf-8')
    print(json.dumps(man['zips'], ensure_ascii=False, indent=1))


def file_action(mode, checksum):
    """Hash only shipped files. In remove mode, keep edits and prune empty directories only."""
    # A single Windows PowerShell process handles the full list.
    # No additional installer or scripts, no policy changes, and no machine-specific absolute paths.
    script = r"""
$ErrorActionPreference='Stop'
$base=[IO.Path]::GetFullPath((Get-Location).Path).TrimEnd('\')+'\'
$sha=[Security.Cryptography.SHA256]::Create()
function SumFile([string]$f){$s=[IO.File]::OpenRead($f);try{[BitConverter]::ToString($sha.ComputeHash($s)).Replace('-','')}finally{$s.Dispose()}}
$lst=$base+'KoreanPatch\files.sha256'
if((SumFile $lst) -ne 'CHECKSUM'){throw '패치 파일 목록이 없거나 손상됐습니다. 본패치 압축을 다시 풀어 주세요.'}
$dirs=[Collections.Generic.HashSet[string]]::new()
$remove=REMOVE
$checked=0
foreach($row in [IO.File]::ReadAllLines($lst,[Text.Encoding]::UTF8)){
 $kind,$expected,$name=$row.Split('|')
 if(($remove -and $kind -eq 'T') -or (!$remove -and $kind -eq 'H')){continue}
 if($name -match '(^[\\/]|:|(^|[\\/])\.\.([\\/]|$))'){throw '파일 목록의 상대 경로가 올바르지 않습니다.'}
 $file=[IO.Path]::GetFullPath($base+$name)
 if(!$file.StartsWith($base,[StringComparison]::OrdinalIgnoreCase)){throw '게임 폴더를 벗어난 경로가 있습니다.'}
 if(![IO.File]::Exists($file)){if($remove){continue};throw ('설치한 파일을 찾을 수 없습니다. '+$name)}
 $dir=[IO.Path]::GetDirectoryName($file)
 $link=([IO.File]::GetAttributes($file) -band 1024)
 while($dir -and ($dir+'\') -ne $base){
  if([IO.File]::GetAttributes($dir) -band 1024){$link=1;break}
  $dir=[IO.Path]::GetDirectoryName($dir)
 }
 if($link){if($remove){continue};throw ('패치 파일이 다른 위치로 연결돼 있습니다. '+$name)}
 if((SumFile $file) -ne $expected){if($remove){Write-Host ('직접 수정한 파일을 남겨 두었습니다. '+$name);continue};throw ('설치 결과가 예상과 다릅니다. '+$name)}
 if($remove){
  [IO.File]::Delete($file)
  $dir=[IO.Path]::GetDirectoryName($file)
  while($dir -and ($dir+'\') -ne $base){$null=$dirs.Add($dir);$dir=[IO.Path]::GetDirectoryName($dir)}
 }
 $checked++
}
if(!$remove -and $checked -lt 1){throw '설치된 패치 파일을 찾을 수 없습니다.'}
if($remove){foreach($dir in ($dirs | Sort-Object Length -Descending)){if([IO.Directory]::Exists($dir) -and !([IO.File]::GetAttributes($dir) -band 1024) -and [IO.Directory]::GetFileSystemEntries($dir).Length -eq 0){[IO.Directory]::Delete($dir,$false)}}}
""".strip()
    script = ';'.join(v.strip() for v in script.splitlines() if v.strip()).replace('{;', '{').replace(';}', '}')
    script = script.replace('CHECKSUM', checksum).replace('REMOVE', '$true' if mode == 'remove' else '$false')
    assert len(script) < 7000 and '"' not in script and '%' not in script
    return r'"%S32%\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -NonInteractive -Command "' + script + '"'


def make_texts(ver, trial, man):
    check = file_action('check', man['file_list_sha256'])
    clean = file_action('remove', man['file_list_sha256'])
    t = {k: v['original_size'] for k, v in man['targets'].items()}
    checks = '\n'.join(f'if not exist "{n}" set "MISSING=%MISSING% {n}"' for n in [*t, *UNCHANGED])
    size_checks = '\n'.join(f'if exist "{n}" for %%A in ("{n}") do if not "%%~zA"=="{s}" echo [주의] {n} 크기가 원본과 다릅니다(%%~zA 바이트). 다른 판본일 수 있지만 그대로 시도합니다.'
                            for n, s in t.items())
    applies = '\n'.join(f'call :apply "{n}" "{tag}"' for n, _, tag in TARGETS)
    install = f'''@echo off
setlocal EnableExtensions DisableDelayedExpansion
chcp 949 >nul
cd /d "%~dp0"
set "P=KoreanPatch"
set "XD=%P%\\tools\\xdelta3.exe"
set "BK=%P%\\backup"
set "S32=%SystemRoot%\\System32"
set "EXE={EXE}"
set "FAILED="
echo ============================================================
echo  레콩키스타 한국어 패치 {ver} 설치
echo ============================================================
echo.
set "MISSING="
{checks}
if defined MISSING goto :notgame
if not exist "%P%\\files.sha256" goto :nopatch
if not exist "%XD%" goto :nopatch
"%S32%\\tasklist.exe" /fi "imagename eq %EXE%" 2>nul | "%S32%\\find.exe" /i "%EXE%" >nul
if not errorlevel 1 goto :running
if exist "%BK%\\installed.txt" goto :already
set "ACP="
for /f "tokens=3" %%A in ('%S32%\\reg.exe query "HKLM\\SYSTEM\\CurrentControlSet\\Control\\Nls\\CodePage" /v ACP 2^>nul ^| %S32%\\find.exe "ACP"') do set "ACP=%%A"
if not "%ACP%"=="949" echo [주의] Windows 「유니코드를 지원하지 않는 프로그램용 언어」가 한국어가 아닙니다(%ACP%). 일부 창·메뉴 글자가 깨질 수 있습니다.
{size_checks}
if not exist "%P%\\files\\storymap-voice.bin" goto :nopatch
if not exist "%P%\\files\\ko-cards\\voice-01.png" goto :nopatch
if not exist "%BK%" mkdir "%BK%"
if not exist "%BK%" goto :partial

echo [1/2] 바뀌는 원본 파일 {len(TARGETS)}개를 고치는 중... 몇 분 걸리고 빈 공간이 1GB 이상 필요합니다.
{applies}
if defined FAILED goto :partial
if not exist "%BK%\\applied.txt" goto :partial

echo [2/2] 한국어 파일을 넣는 중...
"%S32%\\robocopy.exe" "%P%\\files" "." /E /R:1 /W:1 /NJH /NJS /NFL /NDL /NP >nul
if errorlevel 8 set "FAILED=%FAILED% 한국어파일"

if defined FAILED goto :partial
echo 설치한 파일을 확인하는 중...
{check}
if errorlevel 1 goto :partial
echo installed {ver} %DATE% %TIME%> "%BK%\\installed.txt"
if not exist "%BK%\\installed.txt" goto :partial
echo.
echo 설치를 마쳤습니다.
goto :done
:partial
if defined FAILED echo [알림] 다음 파일에 패치를 적용하지 못했습니다. %FAILED%
echo 설치가 끝나지 않았습니다. 파일과 빈 공간을 확인한 뒤 다시 실행해 주세요.
echo 중간에 바뀐 파일은 한국어패치_제거.bat 으로 되돌릴 수 있습니다.
pause
exit /b 1
:done
echo 평소처럼 %EXE% 로 실행하면 됩니다. 원래처럼 디스크(또는 디스크 이미지)가 드라이브에 있어야 합니다.
echo 고화질 묶음은 이 폴더에 압축을 풀면 됩니다. 되돌리려면 한국어패치_제거.bat 을 실행하세요.
pause
exit /b 0

:apply
if exist "%BK%\\applied.txt" (
  "%S32%\\findstr.exe" /l /x /c:"%~1|%~2" "%BK%\\applied.txt" >nul && exit /b 0
)
if not exist "%~1" (
  set "FAILED=%FAILED% %~1"
  exit /b 0
)
copy /y "%P%\\delta\\%~2.restore.vcdiff" "%BK%\\%~2.restore.vcdiff" >nul
if errorlevel 1 (
  set "FAILED=%FAILED% %~1"
  exit /b 0
)
"%XD%" -d -f -B 1073741824 -s "%~1" "%P%\\delta\\%~2.vcdiff" "%~1.kr_tmp"
if errorlevel 1 (
  if exist "%~1.kr_tmp" del "%~1.kr_tmp"
  set "FAILED=%FAILED% %~1"
  exit /b 0
)
move /y "%~1.kr_tmp" "%~1" >nul
if errorlevel 1 (
  set "FAILED=%FAILED% %~1"
  exit /b 0
)
echo %~1^|%~2>> "%BK%\\applied.txt"
exit /b 0

:notgame
echo [오류] 다음 원본 파일을 찾지 못했습니다.
echo %MISSING%
echo 게임을 설치한 폴더에 본패치를 풀어 주세요. 원본 파일이 빠졌다면 게임을 다시 설치한 뒤 시도해 주세요.
pause
exit /b 1
:nopatch
echo [오류] KoreanPatch 안에 필요한 파일이 없습니다. 본패치 ZIP을 통째로 게임 폴더에 다시 풀어 주세요.
pause
exit /b 1
:running
echo [오류] 게임이 켜져 있습니다. 게임을 끄고 다시 실행해 주세요.
pause
exit /b 1
:already
echo 이미 설치되어 있습니다. 다시 설치하려면 먼저 한국어패치_제거.bat 을 실행하세요.
pause
exit /b 1
'''
    remove = f'''@echo off
setlocal EnableExtensions DisableDelayedExpansion
chcp 949 >nul
cd /d "%~dp0"
set "P=KoreanPatch"
set "XD=%P%\\tools\\xdelta3.exe"
set "BK=%P%\\backup"
set "S32=%SystemRoot%\\System32"
set "EXE={EXE}"
set "FAILED="
echo ============================================================
echo  레콩키스타 한국어 패치 제거
echo ============================================================
echo.
if not exist "%BK%\\installed.txt" if not exist "%BK%\\applied.txt" goto :notinstalled
"%S32%\\tasklist.exe" /fi "imagename eq %EXE%" 2>nul | "%S32%\\find.exe" /i "%EXE%" >nul
if not errorlevel 1 goto :running
if not "%RECON_KR_NOASK%"=="1" (
  "%S32%\\choice.exe" /c YN /m "한국어 패치와 고화질 묶음을 지우고 원래 게임으로 되돌릴까요"
  if errorlevel 2 exit /b 0
)

echo [1/2] 고친 원본 파일을 되돌리는 중... 몇 분 걸립니다.
if exist "%BK%\\applied.left" del "%BK%\\applied.left"
if exist "%BK%\\applied.txt" for /f "usebackq tokens=1,2 delims=|" %%A in ("%BK%\\applied.txt") do call :restore "%%A" "%%B"
if exist "%BK%\\applied.txt" del "%BK%\\applied.txt"
if exist "%BK%\\applied.left" move /y "%BK%\\applied.left" "%BK%\\applied.txt" >nul

echo [2/2] 패치가 더한 파일을 지우는 중...
rem storymap-voice.bin, ko-cards, storymap-seeds and movie-hd are in the exact shipped-file list.
{clean}
if errorlevel 1 set "FAILED=%FAILED% 한국어파일"
if not defined FAILED if exist "%BK%\\installed.txt" del "%BK%\\installed.txt"
if not defined FAILED for %%D in (exe scenario data data1 fastdata movie) do if exist "%BK%\\%%D.restore.vcdiff" del /q "%BK%\\%%D.restore.vcdiff" 2>nul
echo.
if defined FAILED goto :partial
echo 원래 게임으로 되돌렸습니다. 세이브는 그대로 두었습니다. 이제 KoreanPatch 폴더와 한국어패치 파일들은 지워도 됩니다.
goto :done
:partial
echo [알림] 다음 파일은 복원하지 못했습니다. %FAILED%
echo        설치 기록은 남겨 두었습니다. 수정본은 따로 보관한 뒤 설치 직후 상태로 돌려놓고 다시 실행하면 남은 파일만 복원합니다.
pause
exit /b 1
:done
pause
exit /b 0

:restore
set "TARGETFILE=%~1"
"%S32%\\WindowsPowerShell\\v1.0\\powershell.exe" -NoProfile -NonInteractive -Command "$ErrorActionPreference='Stop';$n=$env:TARGETFILE;$s=[Security.Cryptography.SHA256]::Create();$f=[IO.File]::OpenRead($n);try{{$h=[BitConverter]::ToString($s.ComputeHash($f)).Replace('-','').ToLowerInvariant()}}finally{{$f.Dispose()}};if([IO.File]::ReadAllLines('KoreanPatch\\files.sha256',[Text.Encoding]::UTF8) -notcontains ('T|'+$h+'|'+$n)){{exit 1}}"
if errorlevel 1 (
  echo [알림] 설치 후 변경됐거나 확인할 수 없어 보존했습니다. %~1
  set "FAILED=%FAILED% %~1"
  echo %~1^|%~2>> "%BK%\\applied.left"
  exit /b 1
)
set "RD=%P%\\delta\\%~2.restore.vcdiff"
if exist "%BK%\\%~2.restore.vcdiff" set "RD=%BK%\\%~2.restore.vcdiff"
"%XD%" -d -f -B 1073741824 -s "%~1" "%RD%" "%~1.orig_tmp"
if errorlevel 1 (
  if exist "%~1.orig_tmp" del "%~1.orig_tmp"
  set "FAILED=%FAILED% %~1"
  echo %~1^|%~2>> "%BK%\\applied.left"
  exit /b 0
)
move /y "%~1.orig_tmp" "%~1" >nul
if errorlevel 1 (
  set "FAILED=%FAILED% %~1"
  echo %~1^|%~2>> "%BK%\\applied.left"
  exit /b 1
)
exit /b 0

:notinstalled
echo 설치 기록이 없습니다. 한국어패치_설치.bat 으로 설치한 폴더에서 실행해 주세요.
pause
exit /b 1
:running
echo [오류] 게임이 켜져 있습니다. 게임을 끄고 다시 실행해 주세요.
pause
exit /b 1
'''
    banner = '※ 시험 꾸러미입니다. 배포하지 마세요(번역·만든 사람 등은 아직 정해지지 않았습니다).\n\n' if trial else ''
    readme = f'''{banner}레콩키스타 한국어 패치 {ver}
================================================================

■ 대상
  코튼소프트 「レコンキスタ」(2007) PC판 정품을 설치한 폴더(실행 파일 이름: {EXE})용입니다.

■ 필요한 것
  - 원래처럼 게임 디스크(또는 디스크 이미지)가 드라이브에 들어 있어야 게임이 켜집니다.
  - Windows 설정의 「유니코드를 지원하지 않는 프로그램용 언어」가 한국어여야 일부 창·메뉴 글자가 깨지지 않습니다.
  - 설치 폴더에 쓸 수 있어야 합니다(세이브·설정 파일을 게임 폴더에 씁니다).

■ 설치
  1. 「본 패치」 압축을 게임 폴더({EXE} 가 있는 곳)에 그대로 풉니다.
  2. 한국어패치_설치.bat 을 두 번 눌러 실행합니다. 몇 분 걸리고 빈 공간이 1GB 이상 필요합니다.
     원본 파일이 예상과 다르면 [주의]가 뜨지만 그대로 진행합니다. 적용하지 못한 파일은 끝에 알려 줍니다.
  3. (선택) 「고화질 묶음」 압축을 같은 게임 폴더에 풉니다. 배경·CG·인물을 4배 해상도로 보여 주며
     4K 오프닝도 포함합니다. 본패치만 설치하면 기본 해상도의 한국어 오프닝을 재생합니다.
     없어도 대사·메뉴 글자와 화면은 고해상도 모니터에 맞춰 커집니다.

■ 이전 판에서 올리는 분
  1. 새 압축을 풀기 전에, 게임 폴더에 있는 지금 판의 한국어패치_제거.bat 을 먼저 실행합니다.
     기존 제거 프로그램은 그 판의 KoreanPatch 폴더에 든 파일로 되돌리므로, 새 압축을 먼저 풀어 덮으면
     되돌리기가 실패합니다. 그랬다면 쓰던 판의 압축을 다시 풀어 제거한 뒤 새 판을 풀어 주세요.
  2. 그다음 위 「설치」대로 합니다. 날짜 표시와 오프닝이 바뀌었으므로 고화질 묶음도 1.4를 사용하세요.
  3. 이전 판의 세이브는 대본이 바뀌어 진행 위치가 어긋날 수 있습니다.
     처음부터 새로 시작해 주세요. 세이브 파일은 지우지 않습니다.

■ 실행
  평소처럼 {EXE} 로 실행하면 됩니다.

■ 한국어판에서 더한 것
  - 고해상도: 4K 모니터까지 화면을 키우고 대사 글자를 4배로 또렷하게 그립니다.
    설정 화면의 「CG·메뉴」 단추로 CG·메뉴 그림을 고릅니다: 「원본」(원래 그림을 점 그대로 키움),
    「실시간 업스케일링」(원래 그림을 공개 업스케일러 CuNNy 로 4배 키움, native-filter 폴더의 효과 파일),
    「리마스터된 애셋」(고화질 묶음의 4K 그림).
    효과 파일이 없거나, 그래픽 카드가 쓰지 못하거나 너무 느리면 「실시간 업스케일링」은 선형으로 키운 그림(1.3 의 네이티브)입니다.
    고화질 묶음 없이 「실시간 업스케일링」을 쓰면, 타이틀 화면은 작은 글씨가 업스케일러로는 읽히지 않아
    다시 그린 4K 그림(native-title 폴더)을 씁니다.
  - 이야기 흐름: M 키(또는 F11, 대화창의 「흐름(M)」 단추, 설정 화면의 「이야기 흐름」 단추).
    날짜·갈래별 장 지도, 대사 찾기, 읽은 곳 표시. 진행한 만큼 열립니다.
    「이 대사부터 다시보기」는 그 장을 회상처럼 보여 주고 그 장이 끝나면(또는 Esc) 원래 자리로
    돌아옵니다. 다시보기 중에는 저장·불러오기를 할 수 없습니다.
    「여기서부터 본편으로」는 한 번 물은 뒤 그 자리까지 게임을 빠르게 돌려 이어 가며, 그때부터 게임을
    끌 때까지 저장은 savedata-review-… 폴더로 따로 갑니다(원래 세이브는 그대로).
  - 연표: 메뉴의 「연표 보기」를 빠르게 다시 그린 화면입니다. 왼쪽 위 [흐름|연표] 스위치로 이야기 흐름과 오갑니다.
  - 대화창 단축키: S 빈 칸에 바로 저장, Q 퀵 저장, W 퀵 로드, L 불러오기, A 자동 진행(누를수록 ×1~×5),
    PgUp 기록, Esc 설정. 기록에서 대사를 두 번 누르거나 Enter 로 그 대사로 돌아갑니다.
  - 음성 다시 듣기  기록에서 스피커 아이콘을 누르거나 대사를 고르고 Space를 누릅니다.
  - 오프닝·엔딩과 음악 감상실에 원문과 한국어 가사를 함께 표시합니다. 일부 가사는 음원을 듣고 옮겼습니다.
    엔딩 크레딧과 뒤이은 대사도 번역했습니다. 성경 인용은 개역한글을 따랐습니다.
  - 그림 속 글자: 장면 위에 떠오르는 대사, 시간 건너뛰기 카드, 손편지·안내문·표지판, 스태프룸 그림의
    일본어를 한국어로 다시 그렸습니다.
  - 모든 콘텐츠 개방(검수용): Ctrl+F10 또는 창 메뉴 「검수용 모든 콘텐츠 개방」. 원래 달성·CG 기록은
    바꾸지 않으며, 다시 누르면 원래 해금 상태로 돌아갑니다.

■ 되돌리기
  한국어패치_제거.bat 을 실행하면 원래 게임으로 돌아갑니다(고화질 묶음도 함께 지웁니다. 세이브는 남깁니다).

■ 알아 둘 것
  - 패치 파일을 설치 후 직접 편집하면 제거할 때 해당 파일을 남깁니다.
  - 설정은 레지스트리의 「ReconquistaKR」 자리에 따로 저장됩니다. 원래 게임 설정과 섞이지 않습니다.
  - 게임을 켤 때마다 게임 폴더에 hires-runtime.log(고해상도 층 기록)를 새로 씁니다.

■ 함께 넣은 공개 소프트웨어
  - Reconquista KR 글꼴(Source Han Sans · Source Han Serif 를 고친 것): SIL Open Font License 1.1 (font\\LICENSE.txt)
  - libjxl · brotli · highway · skcms: 각 라이선스(licenses 폴더)
  - CuNNy NVL(funnyplanter 와 기여자들): GNU GPL 버전 3 이상. 「실시간 업스케일링」 효과 native-filter\\cunny-nvl.dat 은
    DLL 과 따로인 바꿔 끼울 수 있는 파일이며, 고치지 않은 원본 셰이더·빌드 도구·사용 허가서 전문·고지를
    native-filter\\source 에 함께 넣었습니다(필터저작권.txt).
  - xdelta3 3.2.0, Copyright (C) Joshua MacDonald, Apache License 2.0 (KoreanPatch\\tools)

■ 원작
  코튼소프트
'''
    return {'한국어패치_설치.bat': cp949(install), '한국어패치_제거.bat': cp949(remove), '읽어보기.txt': '\ufeff'.encode('utf-8') + readme.replace('\n', '\r\n').encode('utf-8')}


if __name__ == '__main__':
    main()
