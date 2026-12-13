"""Build the GitHub Actions Windows ZIP without relocating NVIDIA DLLs on disk."""
from __future__ import annotations

import os
from pathlib import Path, PurePosixPath
import site
import zipfile


def main() -> None:
    app = Path(os.environ["ROSTOMOUSE_APP_DIR"])
    site_packages = Path(os.environ.get("ROSTOMOUSE_SITE_PACKAGES") or site.getsitepackages()[0])
    output = Path(os.environ["ROSTOMOUSE_ZIP"])
    nvidia = site_packages / "nvidia"
    if not app.is_dir():
        raise FileNotFoundError(f"Published app directory missing: {app}")
    if not nvidia.is_dir():
        raise FileNotFoundError(f"NVIDIA runtime directory missing: {nvidia}")

    cuda_dlls = list(nvidia.rglob("*.dll"))
    if not cuda_dlls:
        raise RuntimeError(f"No CUDA/cuDNN DLLs found under {nvidia}")

    output.parent.mkdir(parents=True, exist_ok=True)
    names: set[str] = set()
    with zipfile.ZipFile(output, "w", compression=zipfile.ZIP_STORED, allowZip64=True) as archive:
        for path in app.rglob("*"):
            if path.is_file():
                name = path.relative_to(app).as_posix()
                archive.write(path, name)
                names.add(name.casefold())

        for path in cuda_dlls:
            name = (PurePosixPath("cuda-runtime") / path.relative_to(nvidia)).as_posix()
            if name.casefold() not in names:
                archive.write(path, name)
                names.add(name.casefold())

        # Keep NVIDIA wheel notices/licenses with the redistributable DLLs.
        for package in site_packages.glob("nvidia_*.dist-info"):
            for path in package.iterdir():
                if path.is_file() and any(word in path.name.upper() for word in ("LICENSE", "COPYING", "NOTICE")):
                    name = (PurePosixPath("THIRD-PARTY-CUDA-LICENSES") / package.name / path.name).as_posix()
                    archive.write(path, name)

    print(f"Created {output} ({output.stat().st_size:,} bytes), model and {len(cuda_dlls)} CUDA/cuDNN DLLs included")


if __name__ == "__main__":
    main()
