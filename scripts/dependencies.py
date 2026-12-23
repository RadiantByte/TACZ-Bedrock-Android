import concurrent.futures
import hashlib
from pathlib import Path
import subprocess
import sys
import tarfile
from urllib.request import urlretrieve

CODES = "https://codeload.github.com/"
SOURCES = {
    "preloader-android": ("LiteLDev/preloader-android/tar.gz/cc08b40a31471d3e2dedb267f5f17b28da2b0604", "7cde0b815f91e1d428f8164f1bd5ea802dc96a07f1e0705140539eaf4838cb7a"),
    "pfr": ("boostorg/pfr/tar.gz/refs/tags/boost-1.88.0", "56104541553dddb94079f66376a38b965cb2d9fc3e3b15fc0ea0fbfdfc56a6e6"),
    "magic_enum": ("Neargye/magic_enum/tar.gz/refs/tags/v0.9.7", "b403d3dad4ef542fdc3024fa37d3a6cedb4ad33c72e31b6d9bab89dcaf69edf7"),
    "lunasvg": ("sammycage/lunasvg/tar.gz/refs/tags/v3.5.0", "1abf1472ee6c4d19797916e8cc3c2e4b628e0d81178ffac60bdb0d457e32c690"),
    "preloader_fmt": ("fmtlib/fmt/tar.gz/refs/tags/11.2.0", "bc23066d87ab3168f27cef3e97d545fa63314f5c79df5ea444d41d56f962c6af"),
    "preloader_json": ("nlohmann/json/tar.gz/refs/tags/v3.11.3", "0d8ef5af7f9794e3263480193c491549b2ba6cc74bb018906202ada498a79406"),
    "json": ("nlohmann/json/tar.gz/refs/tags/v3.12.0", "4b92eb0c06d10683f7447ce9406cb97cd4b453be18d7279320f7b2f025c10187"),
    "glm": ("g-truc/glm/tar.gz/refs/tags/1.0.1", "9f3174561fd26904b23f0db5e560971cbf9b3cbda0b280f04d5c379d03bf234c"),
    "sol2": ("ThePhD/sol2/tar.gz/refs/tags/v3.5.0", "86c0f6d2836b184a250fc2907091c076bf53c9603dd291eaebade36cc342e13c"),
    "stb": ("nothings/stb/tar.gz/21866938dc8288aec83f31bb02e655a0d3847cd7", "53acae7521c3456309e5ca44a738819040e2c458b1a8e808d2950abbea5e146c"),
    "lua": ("https://www.lua.org/ftp/lua-5.4.8.tar.gz", "4f18ddae154e793e46eeab727c59ef1c0c0c2b744e7b94219710d76f530629ae"),
}


def fetch(root, name, location, digest):
    destination = root / name
    if destination.is_dir():
        return
    url = location if location.startswith("https://") else CODES + location
    archive = root / f"{name}.download"
    staging = root / f"{name}.extract"
    urlretrieve(url, archive)
    if hashlib.sha256(archive.read_bytes()).hexdigest() != digest:
        raise RuntimeError(f"Invalid checksum for {name}")
    staging.mkdir(exist_ok=True)
    with tarfile.open(archive, "r:gz") as handle:
        handle.extractall(staging, filter="data")
    next(staging.iterdir()).rename(destination)
    staging.rmdir()
    archive.unlink()


def main():
    root, ndk = (Path(arg).resolve() for arg in sys.argv[1:])
    root.mkdir(parents=True, exist_ok=True)
    with concurrent.futures.ThreadPoolExecutor(max_workers=5) as pool:
        futures = [pool.submit(fetch, root, name, *data) for name, data in SOURCES.items()]
        for future in futures:
            future.result()
    build = root / "preloader-build"
    if (build / "libpreloader.so").is_file():
        return
    source = root / "preloader-android"
    local = {"NLOHMANN_JSON": "preloader_json", "BOOST_PFR": "pfr", "MAGIC_ENUM": "magic_enum",
             "FMT": "preloader_fmt", "LUNASVG": "lunasvg"}
    subprocess.run([
        "cmake", "-S", source, "-B", build, "-G", "Ninja",
        f"-DCMAKE_TOOLCHAIN_FILE={ndk / 'build/cmake/android.toolchain.cmake'}",
        "-DANDROID_ABI=arm64-v8a", "-DANDROID_PLATFORM=android-28", "-DANDROID_STL=c++_shared",
        "-DCMAKE_BUILD_TYPE=Release",
        *(f"-DFETCHCONTENT_SOURCE_DIR_{key}={root / val}" for key, val in local.items())
    ], check=True)
    subprocess.run(["cmake", "--build", build], check=True)


if __name__ == "__main__":
    main()
