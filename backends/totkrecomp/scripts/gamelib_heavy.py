"""Write <gen>/heavy.txt: generated C files whose largest function has over 5000 labels.

Same rule as upstream android/build_gamelib.sh (awk), tightened from 15000 to 5000 for the OHOS clang build:
functions with 5000-15000 labels still take >10 minutes each at -O2 on this host. Listed files compile at -O0.
"""
import pathlib
import re
import sys

FUNC = re.compile(r"^[A-Za-z].*\bf_[0-9a-f]+\(.*\) \{$")
LABEL = re.compile(r"^L_[0-9a-f]+:")


def heavy(gen: pathlib.Path) -> list[str]:
    out = []
    for sub in ("main", "sdk"):
        for p in sorted((gen / sub).glob("*.c")):
            n = 0
            with p.open("r", encoding="utf-8", errors="replace") as f:
                for line in f:
                    if FUNC.match(line):
                        n = 0
                    elif LABEL.match(line):
                        n += 1
                        if n > 5000:
                            out.append(f"{sub}/{p.name}")
                            break
    return out


def main() -> int:
    gen = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else ".")
    files = heavy(gen)
    (gen / "heavy.txt").write_text("".join(x + "\n" for x in files), encoding="utf-8")
    print("heavy (at -O0): " + " ".join(files))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())