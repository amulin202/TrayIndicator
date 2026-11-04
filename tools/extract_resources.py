"""Recover the exact native resources from an ASPack-unpacked memory image."""
from pathlib import Path
import argparse
import hashlib
import json
import struct

ROOT = Path(__file__).resolve().parents[1]


def quote(value):
    if isinstance(value, int):
        return str(value)
    return '"' + value.replace('\\', '\\\\').replace('"', '\\"') + '"'


def dialog_rc(rid, spec):
    lines = [f'{rid} DIALOGEX {spec["x"]}, {spec["y"]}, {spec["cx"]}, {spec["cy"]}',
             f'STYLE 0x{spec["style"]:08x}', f'EXSTYLE 0x{spec["exstyle"]:08x}']
    if spec['title']:
        lines.append(f'CAPTION {quote(spec["title"])}')
    if 'font' in spec:
        point, weight, italic, charset, name = spec['font']
        lines.append(f'FONT {point}, {quote(name)}, {weight}, {italic}, {charset}')
    lines.append('BEGIN')
    classes = {128: 'Button', 129: 'Edit', 130: 'Static', 131: 'ListBox', 132: 'ScrollBar', 133: 'ComboBox'}
    for c in spec['controls']:
        cid = -1 if c['id'] == 0xffffffff else c['id']
        klass = classes.get(c['window_class'], c['window_class'])
        lines.append(f'    CONTROL {quote(c["title"])}, {cid}, {quote(klass)}, 0x{c["style"]:08x}, '
                     f'{c["x"]}, {c["y"]}, {c["cx"]}, {c["cy"]}, 0x{c["exstyle"]:08x}')
    lines.append('END')
    return lines


def dialog(data):
    pos = 0

    def take(fmt):
        nonlocal pos
        value = struct.unpack_from('<' + fmt, data, pos)
        pos += struct.calcsize('<' + fmt)
        return value[0] if len(value) == 1 else value

    def text():
        nonlocal pos
        first = take('H')
        if first == 0xffff:
            return take('H')
        if first == 0:
            return ''
        start = pos - 2
        while take('H'):
            pass
        return data[start:pos - 2].decode('utf-16le')

    version, signature, help_id, exstyle, style, count, x, y, cx, cy = take('HHIIIHhhhh')
    assert (version, signature) == (1, 0xffff)
    result = dict(help_id=help_id, exstyle=exstyle, style=style, x=x, y=y,
                  cx=cx, cy=cy, menu=text(), window_class=text(), title=text())
    if style & 0x40:
        point, weight, italic, charset = take('HHBB')
        result['font'] = [point, weight, italic, charset, text()]
    controls = []
    for _ in range(count):
        pos = (pos + 3) & ~3
        help_id, exstyle, style, x, y, cx, cy, control_id = take('IIIhhhhI')
        control_class, title = text(), text()
        extra = take('H')
        assert extra == 0, extra
        controls.append(dict(help_id=help_id, exstyle=exstyle, style=style,
                             x=x, y=y, cx=cx, cy=cy, id=control_id,
                             window_class=control_class, title=title))
    result['controls'] = controls
    return result


def main():
    import pefile
    ap = argparse.ArgumentParser()
    ap.add_argument('image', type=Path)
    args = ap.parse_args()
    pe = pefile.PE(str(args.image))
    assets = ROOT / 'assets'
    assets.mkdir(exist_ok=True)
    records, dialogs, entries = [], {}, {}
    for typ in pe.DIRECTORY_ENTRY_RESOURCE.entries:
        for name in typ.directory.entries:
            for lang in name.directory.entries:
                item = lang.data.struct
                data = pe.get_data(item.OffsetToData, item.Size)
                entries[typ.id, name.id, lang.id] = data
    rc = ['// Recovered original dialogs, artwork, icons and version metadata.',
          '#pragma code_page(65001)', '#include <windows.h>', 'LANGUAGE 0, 0']
    for (typ, rid, lang), data in entries.items():
        filename = f'{typ}_{rid}_{lang}.bin'
        (assets / filename).write_bytes(data)
        if typ not in (3, 5, 14, 16):
            resource_file = f'bitmap_{rid}.bmp' if typ == 2 else filename
            rc += [f'LANGUAGE {lang & 1023}, {lang >> 10}',
                   f'{rid} {typ} "assets/{resource_file}"']
        record = dict(type=typ, id=rid, language=lang, size=len(data),
                      sha256=hashlib.sha256(data).hexdigest(), file=filename)
        if typ == 2:
            size = struct.unpack_from('<I', data)[0]
            colors = struct.unpack_from('<I', data, 32)[0] if size >= 40 else 0
            bpp = struct.unpack_from('<H', data, 14)[0]
            if bpp <= 8 and not colors:
                colors = 1 << bpp
            offset = 14 + size + colors * 4
            bmp = struct.pack('<2sIHHI', b'BM', len(data) + 14, 0, 0, offset) + data
            (assets / f'bitmap_{rid}.bmp').write_bytes(bmp)
        if typ == 5:
            dialogs[str(rid)] = dialog(data)
            rc += [f'LANGUAGE {lang & 1023}, {lang >> 10}']
            rc += dialog_rc(rid, dialogs[str(rid)])
        if typ == 14:
            reserved, kind, count = struct.unpack_from('<HHH', data)
            header, body = bytearray(struct.pack('<HHH', reserved, kind, count)), bytearray()
            for i in range(count):
                fields = struct.unpack_from('<BBBBHHIH', data, 6 + i * 14)
                icon = entries[3, fields[-1], lang]
                header += struct.pack('<BBBBHHII', *fields[:6], len(icon), 6 + count * 16 + len(body))
                body += icon
            (assets / f'icon_{rid}.ico').write_bytes(header + body)
        records.append(record)
    # RC assigns RT_ICON ordinals in declaration order, matching the original.
    for typ, rid, lang in sorted(entries):
        if typ == 14:
            rc += [f'LANGUAGE {lang & 1023}, {lang >> 10}',
                   f'{rid} ICON "assets/icon_{rid}.ico"']
    info = pe.VS_FIXEDFILEINFO[0]
    version = lambda hi, lo: f'{hi >> 16}, {hi & 65535}, {lo >> 16}, {lo & 65535}'
    rc += ['LANGUAGE 4, 2', '1 VERSIONINFO',
           ' FILEVERSION ' + version(info.FileVersionMS, info.FileVersionLS),
           ' PRODUCTVERSION ' + version(info.ProductVersionMS, info.ProductVersionLS),
           f' FILEFLAGSMASK 0x{info.FileFlagsMask:x}', f' FILEFLAGS 0x{info.FileFlags:x}',
           f' FILEOS 0x{info.FileOS:x}', f' FILETYPE 0x{info.FileType:x}',
           f' FILESUBTYPE 0x{info.FileSubtype:x}', 'BEGIN']
    for block in pe.FileInfo[0]:
        if block.Key == b'StringFileInfo':
            rc += [' BLOCK "StringFileInfo"', ' BEGIN']
            for table in block.StringTable:
                rc += [f'  BLOCK "{table.LangID.decode()}"', '  BEGIN']
                for key, val in table.entries.items():
                    rc.append(f'   VALUE {quote(key.decode())}, {quote(val.decode())} "\\0"')
                rc += ['  END']
            rc += [' END']
        if block.Key == b'VarFileInfo':
            rc += [' BLOCK "VarFileInfo"', ' BEGIN', '  VALUE "Translation", 0, 1200', ' END']
    rc += ['END']
    (ROOT / 'resources.rc').write_text('\n'.join(rc) + '\n', encoding='utf-8')
    (assets / 'manifest.json').write_text(json.dumps(records, indent=2), encoding='utf-8')
    (ROOT / 'analysis' / 'dialogs.json').write_text(json.dumps(dialogs, ensure_ascii=False, indent=2), encoding='utf-8')
    print(f'Extracted {len(records)} resources; {len(dialogs)} dialogs; resource bytes {sum(x["size"] for x in records)}.')
    for rid, spec in dialogs.items():
        print(rid, spec)


if __name__ == '__main__':
    main()
