"""Build the portable x64 MinGW package and test it without the build tools on PATH."""
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import zipfile


ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build" / "windows"
ARCHIVE = ROOT / "dist" / "Resonance-Windows-x64.zip"


def deploy_libraries(folder):
    # Follow imports from both programs and the Qt plugins. In particular,
    # windeployqt alone can miss libsndfile, its codecs and the MinGW runtime.
    bins = {Path(shutil.which(tool)).parent for tool in ("g++", "windeployqt")}
    for directory in os.get_exec_path():
        if (Path(directory) / "sndfile.dll").is_file():
            bins.add(Path(directory))
            break
    pending = [*folder.glob("*.exe"), *folder.rglob("*.dll")]
    while pending:
        binary = pending.pop()
        headers = subprocess.check_output(["objdump", "-p", binary])
        for name in re.findall(rb"DLL Name:\s*(\S+)", headers):
            dll = name.decode("ascii")
            if (folder / dll).exists():
                continue
            for directory in bins:
                if (directory / dll).is_file():
                    pending.append(shutil.copy2(directory / dll, folder / dll))
                    break


def main():
    subprocess.run(["cmake", "-S", ROOT, "-B", BUILD, "-G", "Ninja",
                    "-DCMAKE_BUILD_TYPE=Release", "-DBUILD_TESTING=OFF"], check=True)
    subprocess.run(["cmake", "--build", BUILD, "--target", "resonance",
                    "Scarlett-Check", "--parallel", "3"], check=True)
    ARCHIVE.parent.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=BUILD) as work:
        folder = Path(work) / "Resonance"
        folder.mkdir()
        for source in (BUILD / "resonance.exe", BUILD / "Scarlett-Check.exe",
                       ROOT / "LICENSE", ROOT / "Restart-Scarlett-Audio.cmd"):
            shutil.copy2(source, folder)
        subprocess.run(["windeployqt", "--release", "--no-translations",
                        "--no-compiler-runtime", "--no-opengl-sw", "--plugindir", folder,
                        folder / "resonance.exe"], check=True)
        (folder / "qt.conf").write_text("[Paths]\nPlugins=.\n", encoding="ascii")
        deploy_libraries(folder)
        licenses = Path(shutil.which("windeployqt")).parents[1] / "share" / "licenses"
        if licenses.is_dir():
            shutil.copytree(licenses, folder / "licenses")

        archive = Path(work) / ARCHIVE.name
        with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as package:
            for path in sorted(folder.rglob("*")):
                if path.is_file():
                    package.write(path, path.relative_to(folder))

        extracted = Path(work) / "extracted"
        with zipfile.ZipFile(archive) as package:
            package.extractall(extracted)
        env = {k: v for k, v in os.environ.items() if not k.startswith("QT_")}
        env["PATH"] = str(Path(os.environ["SystemRoot"]) / "System32")
        subprocess.run([extracted / "resonance.exe", "--check-install"],
                       cwd=extracted, env=env, timeout=30, check=True)
        archive.replace(ARCHIVE)
        print(f"Verified {ARCHIVE}")


if __name__ == "__main__":
    main()
