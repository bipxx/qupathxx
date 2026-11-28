"""Create the pinned source input for a GUI build from one QuPathXX checkout."""
from argparse import ArgumentParser
from hashlib import sha256
from io import BytesIO
from pathlib import Path
from zipfile import ZipFile, ZipInfo


ROOT = Path(__file__).resolve().parents[2]
ARCHIVE = ROOT / "third_party/rmlui_visual-source.zip"
PIN = ARCHIVE.with_suffix(".sha256")
FILES = ("CMakeLists.txt", "README.md", "LICENSE")
DIRECTORIES = ("cmake", "examples", "include", "src", "third_party")


def source_archive(source: Path) -> bytes:
    selected = [source / name for name in FILES]
    for name in DIRECTORIES:
        directory = source / name
        if directory.is_symlink() or not directory.is_dir():
            raise ValueError(f"Expected a workbench source directory at {directory}")
        selected.extend(path for path in directory.rglob("*") if path.is_file() or path.is_symlink())
    data = BytesIO()
    with ZipFile(data, "w") as output:
        for path in sorted(selected, key=lambda p: p.relative_to(source).as_posix()):
            if path.is_symlink() or not path.is_file():
                raise ValueError(f"Expected a regular workbench source file at {path}")
            member = ZipInfo(path.relative_to(source).as_posix())
            member.create_system = 3
            member.external_attr = 0o100644 << 16
            output.writestr(member, path.read_bytes())
    return data.getvalue()


def main() -> None:
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, default=ROOT.parent / "rmlui_visual")
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    data = source_archive(args.source.resolve())
    pinned = (sha256(data).hexdigest() + "\n").encode("ascii")
    if args.check:
        if ARCHIVE.read_bytes() != data or PIN.read_bytes() != pinned:
            parser.exit(1, "The bundled workbench source differs from the supplied checkout.\n")
    else:
        ARCHIVE.write_bytes(data)
        PIN.write_bytes(pinned)
    print(f"{pinned.decode().strip()}  {ARCHIVE.relative_to(ROOT).as_posix()}")


if __name__ == "__main__":
    main()
