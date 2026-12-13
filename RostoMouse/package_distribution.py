"""Build the GitHub Actions Windows ZIP without relocating NVIDIA DLLs on disk."""
from __future__ import annotations

import os
from pathlib import Path, PurePosixPath
import site
import sys
import zipfile


def main() -> None:
    app = Path(os.environ["ROSTOMOUSE_APP_DIR"])
    site_roots = [Path(os.environ["ROSTOMOUSE_SITE_PACKAGES"])] if os.environ.get("ROSTOMOUSE_SITE_PACKAGES") else [Path(p) for p in site.getsitepackages()]
    site_roots.extend(Path(p) for p in sys.path if p)
    site_roots = list(dict.fromkeys(site_roots))
    output = Path(os.environ["ROSTOMOUSE_ZIP"])
    if not app.is_dir():
        raise FileNotFoundError(f"Published app directory missing: {app}")

    nvidia_roots = [root / "nvidia" for root in site_roots if (root / "nvidia").is_dir()]
    cuda_dlls = [(root, dll) for root in nvidia_roots for dll in root.rglob("*.dll")]
    if not cuda_dlls:
        searched = ", ".join(str(root / "nvidia") for root in site_roots)
        raise RuntimeError(f"No CUDA/cuDNN DLLs found under NVIDIA package paths. Searched: {searched}")

    output.parent.mkdir(parents=True, exist_ok=True)
    names: set[str] = set()
    with zipfile.ZipFile(output, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=1, allowZip64=True) as archive:
        for path in app.rglob("*"):
            if path.is_file():
                name = path.relative_to(app).as_posix()
                archive.write(path, name)
                names.add(name.casefold())

        for root, path in cuda_dlls:
            name = (PurePosixPath("cuda-runtime") / path.relative_to(root)).as_posix()
            if name.casefold() not in names:
                archive.write(path, name)
                names.add(name.casefold())

        # Keep NVIDIA wheel notices/licenses with the redistributable DLLs.
        for site_root in site_roots:
            for package in site_root.glob("nvidia_*.dist-info"):
                for path in package.iterdir():
                    if path.is_file() and any(word in path.name.upper() for word in ("LICENSE", "COPYING", "NOTICE")):
                        name = (PurePosixPath("THIRD-PARTY-CUDA-LICENSES") / package.name / path.name).as_posix()
                        if name.casefold() not in names:
                            archive.write(path, name)
                            names.add(name.casefold())

    print(f"Created {output} ({output.stat().st_size:,} bytes), model and {len(cuda_dlls)} CUDA/cuDNN DLLs included")


if __name__ == "__main__":
    try:
        main()
    except Exception as error:
        message = f"{type(error).__name__}: {error}".replace("\n", " ")
        print(f"::error title=Windows package staging::{message}")
        raise
