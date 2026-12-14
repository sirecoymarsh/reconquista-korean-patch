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
import argparse, hashlib, json, os, shutil, subprocess, sys, time, zipfile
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


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--src', required=True)
    ap.add_argument('--dll', required=True)
    ap.add_argument('--ver', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--trial', action='store_true', help='시험 꾸러미: 읽어보기 맨 위에 배포 금지 표시')
    a = ap.parse_args()
    src, out = Path(a.src), Path(a.out)
    work, dist = out / 'work', out / 'out'
    for d in (work / 'delta', work / 'patched', dist):
        d.mkdir(parents=True, exist_ok=True)
    t0 = time.time()
    man = {'version': a.ver, 'made': time.strftime('%Y-%m-%d %H:%M'), 'source_runtime': str(src), 'registry_key': REG, 'targets': {}, 'files': {}}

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
    files = {'ReconquistaHD.dll': Path(a.dll), 'storymap.bin': src / 'storymap.bin'}
    for d in ('font', 'storymap', 'chronicle-new', 'storymap-seeds'):          # storymap-seeds: 1.4 seedjump 씨앗 묶음(없으면 건너뜀)
        for p in sorted((src / d).rglob('*')):
            if p.is_file() and not (d == 'storymap-seeds' and p.name == 'seeds-diag.tsv'):   # 생성기 진단 표는 묶지 않는다(s*.sav·짝 p*.sav·seeds.idx 만)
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

    hd = {}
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
                if q.is_file():
                    hd[str(q.relative_to(src))] = q
        else:
            hd[item] = p
    man['hd_png_kept'] = pngs_needed

    texts = make_texts(a.ver, a.trial, man)
    tag = f'레콩키스타_한국어패치_{a.ver}'
    main_zip, hd_zip = dist / f'{tag}_본패치.zip', dist / f'{tag}_고화질묶음.zip'
    with zipfile.ZipFile(main_zip, 'w', zipfile.ZIP_DEFLATED, compresslevel=6) as z:
        for name, data in texts.items():
            z.writestr(name, data)
        z.write(XDELTA, 'KoreanPatch/tools/xdelta3.exe')
        for f in sorted((work / 'delta').glob('*.vcdiff')):
            z.write(f, 'KoreanPatch/delta/' + f.name, compress_type=zipfile.ZIP_STORED)
        for name, p in files.items():
            arc = 'KoreanPatch/files/' + name.replace('\\', '/')
            if p is None:
                z.writestr(arc, generated[name])
                man['files'][name] = hashlib.sha256(generated[name]).hexdigest()
            else:
                z.write(p, arc)
                man['files'][name] = sha(p)
    with zipfile.ZipFile(hd_zip, 'w', zipfile.ZIP_STORED, allowZip64=True) as z:
        for name, p in hd.items():
            z.write(p, name.replace('\\', '/'))
    man['hd_files'] = len(hd)
    man['zips'] = {x.name: {'bytes': x.stat().st_size, 'sha256': sha(x)} for x in (main_zip, hd_zip)}
    man['seconds'] = round(time.time() - t0)
    (dist / 'manifest.json').write_text(json.dumps(man, ensure_ascii=False, indent=1), 'utf-8')
    print(json.dumps(man['zips'], ensure_ascii=False, indent=1))


def make_texts(ver, trial, man):
    t = {k: v['original_size'] for k, v in man['targets'].items()}
    size_checks = '\n'.join(f'if exist "{n}" for %%A in ("{n}") do if not "%%~zA"=="{s}" echo [주의] {n} 크기가 원본과 다릅니다(%%~zA 바이트). 다른 판본일 수 있지만 그대로 시도합니다.'
                            for n, s in t.items())
    applies = '\n'.join(f'call :apply "{n}" "{tag}"' for n, _, tag in TARGETS)
    install = f'''@echo off
setlocal EnableExtensions
chcp 949 >nul
cd /d "%~dp0"
set "P=%~dp0KoreanPatch"
set "XD=%P%\\tools\\xdelta3.exe"
set "BK=%P%\\backup"
set "S32=%SystemRoot%\\System32"
set "EXE={EXE}"
set "FAILED="
echo ============================================================
echo  레콩키스타 한국어 패치 {ver} 설치
echo ============================================================
echo.
if not exist "%EXE%" goto :notgame
if not exist "scenario.arc" goto :notgame
if not exist "data.arc" goto :notgame
if not exist "fastdata.arc" goto :notgame
if not exist "%XD%" goto :nopatch
"%S32%\\tasklist.exe" /fi "imagename eq %EXE%" 2>nul | "%S32%\\find.exe" /i "%EXE%" >nul
if not errorlevel 1 goto :running
if exist "%BK%\\installed.txt" goto :already
set "ACP="
for /f "tokens=3" %%A in ('%S32%\\reg.exe query "HKLM\\SYSTEM\\CurrentControlSet\\Control\\Nls\\CodePage" /v ACP 2^>nul ^| %S32%\\find.exe "ACP"') do set "ACP=%%A"
if not "%ACP%"=="949" echo [주의] Windows 「유니코드를 지원하지 않는 프로그램용 언어」가 한국어가 아닙니다(%ACP%). 일부 창·메뉴 글자가 깨질 수 있습니다.
{size_checks}
if not exist "movie\\Recon_OP800_H.mpg" echo [주의] movie\\Recon_OP800_H.mpg 가 없습니다. 오프닝 영상은 한국어판으로 바뀌지 않습니다.
if not exist "%BK%" mkdir "%BK%"

echo [1/2] 바뀌는 원본 파일 {len(TARGETS)}개를 고치는 중... 몇 분 걸리고 빈 공간이 1GB 이상 필요합니다.
{applies}

echo [2/2] 한국어 파일을 넣는 중...
"%S32%\\robocopy.exe" "%P%\\files" "." /E /NJH /NJS /NFL /NDL /NP >nul
if errorlevel 8 set "FAILED=%FAILED% 한국어파일"

echo installed {ver} %DATE% %TIME%> "%BK%\\installed.txt"
echo.
if defined FAILED goto :partial
echo 설치를 마쳤습니다.
goto :done
:partial
echo [알림] 다음은 적용하지 못했습니다:%FAILED%
echo        원본 파일이 이 패치가 기대하는 판과 다를 수 있습니다. 나머지는 설치되었습니다.
:done
echo 평소처럼 %EXE% 로 실행하면 됩니다. 원래처럼 디스크(또는 디스크 이미지)가 드라이브에 있어야 합니다.
echo 고화질 묶음은 이 폴더에 압축을 풀면 됩니다. 되돌리려면 한국어패치_제거.bat 을 실행하세요.
pause
exit /b 0

:apply
if exist "%BK%\\applied.txt" "%S32%\\findstr.exe" /l /x /c:"%~1|%~2" "%BK%\\applied.txt" >nul && exit /b 0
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
echo %~1^|%~2>> "%BK%\\applied.txt"
exit /b 0

:notgame
echo [오류] 게임 폴더, 곧 %EXE% 와 scenario.arc 가 있는 폴더에 압축을 풀어서 실행해야 합니다.
echo        지금 위치: %CD%
pause
exit /b 1
:nopatch
echo [오류] KoreanPatch 폴더가 없습니다. 압축을 통째로 게임 폴더에 풀어 주세요.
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
setlocal EnableExtensions
chcp 949 >nul
cd /d "%~dp0"
set "P=%~dp0KoreanPatch"
set "XD=%P%\\tools\\xdelta3.exe"
set "BK=%P%\\backup"
set "S32=%SystemRoot%\\System32"
set "EXE={EXE}"
set "FAILED="
echo ============================================================
echo  레콩키스타 한국어 패치 제거
echo ============================================================
echo.
if not exist "%BK%\\installed.txt" goto :notinstalled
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
for %%F in (ReconquistaHD.dll storymap.bin hires-sprites.txt prefetch.bin hires-runtime.log storymap-read.bin storymap-read.tmp storymap-defer.off storymap-se-mute.flag review-unlock.enabled chronicle-look.ini cg-quality.ini cg-quality.ini.new) do if exist "%%F" del /q "%%F"
for %%D in (storymap storymap-seeds chronicle-new native-filter native-title hires hires-jxl hires-patch licenses) do if exist "%%D" rd /s /q "%%D"
for %%F in (ReconquistaKR.otf ReconquistaKRLarge.otf ReconquistaKRSerif.otf ReconquistaKRSerifLarge.otf LICENSE.txt) do if exist "font\\%%F" del /q "font\\%%F"
rd "font" 2>nul
for /d %%D in (savedata-review-*) do rd /s /q "%%D"
if exist "savedata" for %%F in ("savedata\\fc_Reconquista KR*.fcd") do del /q "%%~F" 2>nul
if not defined FAILED del "%BK%\\installed.txt"
if not defined FAILED del /q "%BK%\\*.restore.vcdiff" 2>nul
echo.
if defined FAILED goto :partial
echo 원래 게임으로 되돌렸습니다. 세이브는 그대로 두었습니다. 이제 KoreanPatch 폴더와 한국어패치 파일들은 지워도 됩니다.
goto :done
:partial
echo [알림] 다음은 되돌리지 못했습니다:%FAILED%
echo        설치 기록은 남겨 두었습니다. 원인(디스크 공간 등)을 고친 뒤 이 파일을 다시 실행하면 남은 것만 되돌립니다.
:done
pause
exit /b 0

:restore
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
  3. (선택) 「고화질 묶음」 압축을 같은 게임 폴더에 풉니다. 배경·CG·인물을 4배 해상도로 보여 줍니다.
     없어도 대사·메뉴 글자와 화면은 고해상도 모니터에 맞춰 커집니다.

■ 이전 판(1.2 이하)에서 올리는 분
  1. 새 압축을 풀기 전에, 게임 폴더에 있는 지금 판의 한국어패치_제거.bat 을 먼저 실행합니다.
     1.2 이하의 제거는 그 판의 KoreanPatch 폴더에 든 파일로 되돌리므로, 새 압축을 먼저 풀어 덮으면
     되돌리기가 실패합니다. 그랬다면 쓰던 판의 압축을 다시 풀어 제거한 뒤 새 판을 풀어 주세요.
  2. 그다음 위 「설치」대로 합니다. 고화질 묶음은 1.2 와 같으니 갖고 있는 압축을 다시 풀면 됩니다.
  3. 1.2 이하에서 만든 세이브는 이 판에서 이어 할 수 없습니다. 대본이 바뀌어 세이브 속 자리가 어긋납니다.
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
  - 그림 속 글자: 장면 위에 떠오르는 대사, 시간 건너뛰기 카드, 손편지·안내문·표지판, 스태프룸 그림의
    일본어를 한국어로 다시 그렸습니다.
  - 모든 콘텐츠 개방(검수용): Ctrl+F10 또는 창 메뉴 「검수용 모든 콘텐츠 개방」. 원래 달성·CG 기록은
    바꾸지 않으며, 다시 누르면 원래 해금 상태로 돌아갑니다.

■ 되돌리기
  한국어패치_제거.bat 을 실행하면 원래 게임으로 돌아갑니다(고화질 묶음도 함께 지웁니다. 세이브는 남깁니다).

■ 알아 둘 것
  - 설정은 레지스트리의 「ReconquistaKR」 자리에 따로 저장됩니다. 원래 게임 설정과 섞이지 않습니다.
  - 게임을 켤 때마다 게임 폴더에 hires-runtime.log(고해상도 층 기록)를 새로 씁니다.

■ 함께 넣은 공개 소프트웨어
  - Reconquista KR 글꼴(Source Han Sans · Source Han Serif 를 고친 것): SIL Open Font License 1.1 (font\\LICENSE.txt)
  - libjxl · brotli · highway · skcms: 각 라이선스(licenses 폴더)
  - CuNNy NVL(funnyplanter 와 기여자들): GNU GPL 버전 3 이상. 「실시간 업스케일링」 효과 native-filter\\cunny-nvl.dat 은
    DLL 과 따로인 바꿔 끼울 수 있는 파일이며, 고치지 않은 원본 셰이더·빌드 도구·사용 허가서 전문·고지를
    native-filter\\source 에 함께 넣었습니다(필터저작권.txt).
  - xdelta3: Apache License 2.0 (KoreanPatch\\tools)

■ 만든 사람
  [만든 사람]
'''
    return {'한국어패치_설치.bat': cp949(install), '한국어패치_제거.bat': cp949(remove), '읽어보기.txt': '\ufeff'.encode('utf-8') + readme.replace('\n', '\r\n').encode('utf-8')}


if __name__ == '__main__':
    main()
