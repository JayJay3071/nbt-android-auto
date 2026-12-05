"""Build the fault-code text table for nbt_dtc (Car Panel -> Fault codes) from the user's own BMW data.

The texts are BMW's: the output goes to .local/ (git-ignored) and to the car only, never into the repository.
The installer's "Fault code texts ..." button does the same and uploads the result; this is the command-line way.
  python tools/build_dtc_texts.py --diagdoc <readable DiagDocDb.sqlite> --prg <folder with EDIABAS .prg files>
                                  [--out .local/dtc-texts.txt]
The work is done by installer/dtc_texts.py.
"""
import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / 'installer'))
from dtc_texts import DtcTextsError, build  # noqa: E402


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--diagdoc', type=Path, required=True)
    ap.add_argument('--prg', type=Path, required=True)
    ap.add_argument('--out', type=Path, default=Path(__file__).resolve().parent.parent / '.local' / 'dtc-texts.txt')
    args = ap.parse_args()
    try:
        text, summary = build(args.diagdoc, args.prg)
    except DtcTextsError as exc:
        sys.exit(str(exc))
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(text, encoding='utf-8')
    print('%s -> %s (%d KB)' % (summary, args.out, args.out.stat().st_size // 1024))


if __name__ == '__main__':
    main()
