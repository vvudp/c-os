"""Fetch and configure the optional RV64 tools in the ignored build tree."""

from hashlib import sha256
from pathlib import Path
import shutil
import subprocess
import tempfile


BUILD = Path("build/ports")
DIST = BUILD / "dist"
SRC = BUILD / "src"
SOURCES = {
    "musl": (
        "https://codeload.github.com/ifduyue/musl/tar.gz/refs/tags/v1.2.5",
        "83ff394502d1c334b040ea9bc66ec48bba453585e25b05f4bde3741d8245d883",
        "COPYRIGHT",
        {"rv64/musl.mak": "config.mak", "rv64/syscall_arch.h": "arch/riscv64/syscall_arch.h"},
    ),
    "rt": (
        "https://github.com/llvm/llvm-project/releases/download/llvmorg-19.1.7/"
        "compiler-rt-19.1.7.src.tar.xz",
        "c12b6e764202c615c1a3af9a13d477846878757ae0e29e5f8979215a6958fffc",
        "LICENSE.TXT",
        {},
    ),
    "tcc": (
        "https://codeload.github.com/TinyCC/tinycc/tar.gz/f2486b0e42e03cbd5d73e0f1ead1b7ec629dfe8b",
        "87b555fcc599b7e047dd440df5a0a38be46e3119b0bdc2b8a270b342e634aead",
        "COPYING",
        {"tcc_config.h": "config.h"},
    ),
    "vim": (
        "https://codeload.github.com/vim/vim/tar.gz/refs/tags/v9.1.0000",
        "8d2a74e358be9cf260174e15e2e29dba4773f2670718b5bf728db6f54b90e25d",
        "LICENSE",
        {"vim_config.h": "src/auto/config.h"},
    ),
}


def archive(name, url, digest):
    path = DIST / (name + (".tar.xz" if url.endswith(".xz") else ".tar.gz"))
    if path.exists():
        if sha256(path.read_bytes()).hexdigest() != digest:
            raise SystemExit(f"Invalid SHA-256 for cached {path}. Replace it with {url}")
        return path
    with tempfile.TemporaryDirectory(dir=DIST) as tmp:
        download = Path(tmp) / path.name
        subprocess.run(["curl", "--proto", "=https", "-fLsS", "--retry", "2",
                        "-o", download, url], check=True)
        if sha256(download.read_bytes()).hexdigest() != digest:
            raise SystemExit(f"Invalid SHA-256 for {url}")
        download.replace(path)
    return path


def prepare(name, url, digest, license_file, configs):
    package = archive(name, url, digest)
    patch = Path("ports/rv64") / (name + ".patch")
    key = sha256(digest.encode())
    for source in configs:
        key.update((Path("ports") / source).read_bytes())
    if patch.exists():
        key.update(patch.read_bytes())
    dest = SRC / name
    stamp = dest / ".prepared"
    if not stamp.exists() or stamp.read_text() != key.hexdigest():
        print(f"Preparing {name}", flush=True)
        with tempfile.TemporaryDirectory(dir=SRC) as tmp:
            tree = Path(tmp) / name
            tree.mkdir()
            subprocess.run(["tar", "-xf", package, "--strip-components=1", "-C", tree], check=True)
            for source, target in configs.items():
                (tree / target).parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(Path("ports") / source, tree / target)
            if name == "vim":
                (tree / "src/auto/osdef.h").touch()
            if patch.exists():
                subprocess.run(["patch", "--batch", "--fuzz=0", "-s", "-p1", "-d", tree],
                               input=patch.read_bytes(), check=True)
            (tree / ".prepared").write_text(key.hexdigest())
            if dest.exists():
                dest.rename(Path(tmp) / "previous")
            tree.rename(dest)
    shutil.copyfile(dest / license_file, BUILD / "licenses" / name)


if __name__ == "__main__":
    for directory in (DIST, SRC, BUILD / "licenses"):
        directory.mkdir(parents=True, exist_ok=True)
    for package_name, config in SOURCES.items():
        prepare(package_name, *config)
