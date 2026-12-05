"""Build nbt_dtc's fault-code text table (dtc-texts.txt) from the user's own BMW data.

The texts are BMW's: the result goes to the user's own car (the installer's "Fault code texts" button) or to .local/,
never into the repository or a release. Inputs:
  diagdoc   ISTA's DiagDocDb.sqlite, readable as a plain SQLite file
  prg       the EDIABAS ECU folder with the .prg files (must contain t_grtb.prg)
ECU types: t_grtb.prg's ZUORDNUNGSTABELLEUDS (address + SGBD index from UDS 22 F150 -> ECU type; F, G and i series).
Per type: English name (XEP_ECUVARIANTS) and fault codes with English titles (XEP_FAULTCODES / XEP_FAULTLABELS); codes
and types ISTA lacks: the type's .prg FORTTEXTE (German). Output lines, in this order:
  U <address> <index> <type>      N <type>|<name>      C <type> <code>|<text>
"""
import re
import sqlite3
import struct
from pathlib import Path


class DtcTextsError(Exception):
    pass


def prg_table(path, want):
    """One table of an EDIABAS object file (directory offset at 0x84, contents XOR 0xF7, as EdiabasLib reads it)."""
    d = path.read_bytes()
    dec = lambda b: bytes(c ^ 0xF7 for c in b)
    off = struct.unpack_from('<I', d, 0x84)[0]
    for i in range(struct.unpack('<I', dec(d[off:off + 4]))[0]):
        e = dec(d[off + 4 + i * 0x50:off + 4 + (i + 1) * 0x50])
        if e[:0x40].split(b'\0')[0].decode('latin1') != want:
            continue
        toff, _, cols, rows = struct.unpack_from('<IIII', e, 0x40)
        cells, p = [], toff
        for _ in range((rows + 1) * cols):
            q = d.index(0xF7, p)
            cells.append(dec(d[p:q]).decode('latin1'))
            p = q + 1
        return [cells[r * cols:(r + 1) * cols] for r in range(rows + 1)]
    return None


def ista_texts(diagdoc, variant):
    """code hex -> English title for one ECU variant."""
    rows = diagdoc.execute(
        "select f.CODE, (select l.TITLE_ENGB from XEP_REFFAULTLABELS r join XEP_FAULTLABELS l on l.ID = r.LABELID"
        " where r.ID = f.ID and l.TITLE_ENGB is not null) from XEP_FAULTCODES f"
        " join XEP_ECUVARIANTS v on v.ID = f.ECUVARIANTID where v.NAME = ?", (variant,))
    return {'%06X' % int(code): title.strip() for code, title in rows if code and code.isdigit() and title}


def build(diagdoc_path, prg_dir, log=print):
    """dtc-texts.txt as text. Raises DtcTextsError with a plain message when an input is not what it should be."""
    diagdoc_path, prg_dir = Path(diagdoc_path), Path(prg_dir)
    if not diagdoc_path.is_file():
        raise DtcTextsError('DiagDocDb not found: %s' % diagdoc_path)
    files = {p.name.lower(): p for p in prg_dir.glob('*') if p.suffix.lower() == '.prg'} if prg_dir.is_dir() else {}
    if 't_grtb.prg' not in files:
        raise DtcTextsError('No t_grtb.prg in %s: pick the EDIABAS "Ecu" folder' % prg_dir)
    try:
        diagdoc = sqlite3.connect('file:%s?mode=ro' % diagdoc_path.as_posix(), uri=True)
        diagdoc.execute('select count(*) from XEP_ECUVARIANTS').fetchone()
    except sqlite3.DatabaseError as exc:
        raise DtcTextsError('%s does not open as a plain SQLite database (%s). An encrypted DiagDocDb from newer ISTA '
                            'versions does not work.' % (diagdoc_path.name, exc)) from exc
    log('Reading %s and %d .prg files ...' % (diagdoc_path.name, len(files)))
    units, german = [], {}
    for row in prg_table(files['t_grtb.prg'], 'ZUORDNUNGSTABELLEUDS')[1:]:
        m = re.fullmatch(r'([0-9A-F]{2}) ([0-9A-F]{6})', row[0].strip().upper())
        if m and row[1].strip():
            units.append((m.group(1), m.group(2), row[1].strip().lower()))
            german.setdefault(row[1].strip().lower(), row[4].strip())
    lines = ['U %s %s %s' % u for u in units]
    codes = []
    english = 0
    for variant in sorted(german):
        name = diagdoc.execute('select TITLE_ENGB from XEP_ECUVARIANTS where NAME = ? and TITLE_ENGB is not null',
                               (variant,)).fetchone()
        lines.append('N %s|%s' % (variant, (name[0] if name else german[variant]).strip().replace('|', '/')))
        texts = {}
        if variant + '.prg' in files:
            try:
                for row in (prg_table(files[variant + '.prg'], 'FORTTEXTE') or [])[1:]:
                    code = row[0].upper().replace('0X', '')
                    if len(code) == 6:
                        texts[code] = re.sub(r'^0x[0-9A-Fa-f]+\s+', '', row[1])
            except (ValueError, struct.error):
                pass
        ista = ista_texts(diagdoc, variant)
        english += len(ista)
        texts.update(ista)
        codes += ['C %s %s|%s' % (variant, code, texts[code].replace('|', '/')) for code in sorted(texts)]
    diagdoc.close()
    if not codes:
        raise DtcTextsError('No fault codes found: is this the right DiagDocDb and Ecu folder?')
    summary = '%d ECU types at %d addresses, %d codes (%d English)' % (
        len(german), len({u[0] for u in units}), len(codes), english)
    return '\n'.join(lines + codes) + '\n', summary
