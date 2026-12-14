"""The story map's node -> voice table for the new 기록's voice replay (1.4 d2dbacklog, 설계 6.5): storymap-voice.bin.

python build_voice_index.py <storymap.bin> <out storymap-voice.bin>

The same model as build_storymap.py: Codex's catalogue (candidates/flowchart-v1/catalogue.json) and the base scripts it
was made from (core.BASE scenario.arc; the catalogue's node index is the instruction index in that script, as
build_storymap.page_text reads it). A page's voice is the script's $user_voice@KOEKOE call (callp 0x812afdf0 with its
ldstr argument, yazlib.mjo: it stores the name and calls the $voice syscall) between the previous message's end and the
page's text, or else inside the page's own message before its ctrl w.

storymap.bin (RKSM0002) is not changed. The table is keyed by the map's node order and carries storymap.bin's CRC-32:
the DLL uses it only when that CRC is the file it loaded (a rebuilt map has new orders).

Format (little endian): b'RKSV0001', u32 storymap.bin crc32, u32 count, then count x (i32 order, u8 n, n bytes cp932 name),
orders ascending.
"""
import json
import struct
import sys
import zlib
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import codex_model as CM  # noqa: E402

core = CM.core
USER_VOICE = 0x812afdf0          # $user_voice@KOEKOE (yazlib.mjo)
EXEC = 0x718ef651                # $exec
BACK = 60                        # instructions looked at before a page's text


def scripts():
    cat = core.load(CM.CODEX / 'candidates' / 'flowchart-v1' / 'catalogue.json')
    arc_path = core.BASE / 'scenario.arc'
    assert core.sha(arc_path) == cat['base_scenario_sha256'], 'catalogue is not of this base scenario'
    arc = core.Arc(arc_path)
    raw = arc.path.read_bytes()
    payload = {e['name']: raw[e['offset']:e['offset'] + e['size']] for e in arc.entries}
    cache = {}

    def ins(cid):
        if cid not in cache:
            s, _ = core.b.decode(payload[cid + '.mjo'])
            cache[cid] = s.instructions
        return cache[cid]
    return cat, ins


def voice_at(ins, i):
    """The voice of the message whose text starts at instruction i, or None (and where it was found)."""
    def arg(j):
        k = j - 1
        while k >= 0 and ins[k].opcode.mnemonic == 'line':
            k -= 1
        return ins[k].string if k >= 0 and ins[k].opcode.mnemonic == 'ldstr' else None
    for j in range(i - 1, max(-1, i - BACK - 1), -1):
        x = ins[j]
        mn = x.opcode.mnemonic
        if mn in ('callp', 'call') and x.hash == USER_VOICE:
            return arg(j), 'before'
        if mn == 'text' or mn == 'ret' or (mn == 'ctrl' and x.string in ('w', 'p')) or (mn == 'syscallp' and x.hash == EXEC):
            break
    for j in range(i, len(ins)):
        x = ins[j]
        mn = x.opcode.mnemonic
        if mn in ('callp', 'call') and x.hash == USER_VOICE:
            return arg(j), 'inside'
        if (mn == 'ctrl' and x.string == 'w') or mn in ('ret', 'br', 'brfalse', 'brtrue', 'br.case', 'bne.case') or (mn == 'syscallp' and x.hash == EXEC):
            break
    return None, None


def main():
    smap, out = Path(sys.argv[1]), Path(sys.argv[2])
    cat, ins = scripts()
    rows, where, per_chapter, empty = [], {'before': 0, 'inside': 0}, {}, 0
    chapter_of = {c['id']: k for k, c in enumerate(cat['chapters'])}
    for n in cat['nodes']:
        if n['kind'] != 'page':
            continue
        name, at = voice_at(ins(n['chapter']), n['index'])
        if name is None:
            continue
        if not name:
            empty += 1
            continue
        b = name.encode('cp932')
        assert 0 < len(b) < 256, name
        rows.append((n['order'], b))
        where[at] += 1
        ch = chapter_of[n['chapter']]
        per_chapter[ch] = per_chapter.get(ch, 0) + 1
    rows.sort()
    crc = zlib.crc32(smap.read_bytes())
    blob = b'RKSV0001' + struct.pack('<II', crc, len(rows)) + b''.join(struct.pack('<iB', o, len(b)) + b for o, b in rows)
    tmp = out.with_suffix('.tmp')
    tmp.write_bytes(blob)
    tmp.replace(out)
    pages = sum(1 for n in cat['nodes'] if n['kind'] == 'page')
    # 이름은 적지 않는다(도입부 밖 인물 이름이 섞인다): 수·장 번호·CRC 만
    print(json.dumps({'out': str(out), 'bytes': len(blob), 'map_crc': f'{crc:08x}', 'pages': pages, 'voiced': len(rows),
                      'found': where, 'empty_arg': empty, 'intro_chapters': {k: per_chapter.get(k, 0) for k in (0, 3, 6)},
                      'chapters_with_voice': len(per_chapter)}, ensure_ascii=False))


if __name__ == '__main__':
    main()
