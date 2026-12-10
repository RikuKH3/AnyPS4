from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from test_guest_intel_trampolines import main_fixture
from test_guest_module_directories import module_with_symbol


def main():
    relinker = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory(prefix="anyps5-guest-dir-") as directory:
        work = Path(directory)

        def convert(case, options):
            (case / "sce_module").mkdir(parents=True, exist_ok=True)
            (case / "sce_module" / "bundled.prx").write_bytes(module_with_symbol(True))
            source = case / "input.elf"
            source.write_bytes(main_fixture())
            output = case / "output.exe"
            return subprocess.run([str(relinker), *options, str(source), str(output)], cwd=case, capture_output=True, text=True, timeout=30)

        # The converted modules go to the named directory beside the output, not under app0.
        case = work / "windows"
        result = convert(case, ["--windows", "--guest-dir", "guest"])
        assert result.returncode == 0, (result.stdout, result.stderr)
        artifact = case / "guest" / "bundled.prx.guest.prx"
        assert artifact.read_bytes().startswith(b"MZ"), artifact
        assert not (case / "app0").exists(), list(case.rglob("*.guest.prx"))
        assert list(case.rglob("*.guest.prx")) == [artifact]
        # The layout the relinker prints names that directory.
        assert "guest/bundled.prx.guest.prx" in result.stdout, result.stdout

        # Without the option the layout is unchanged.
        case = work / "default"
        result = convert(case, ["--windows"])
        assert result.returncode == 0, (result.stdout, result.stderr)
        assert (case / "app0" / "sce_module" / "bundled.prx.guest.prx").exists()

        # Retail modules carry extra flag bits above the permissions in their load segments.
        case = work / "segment-flags"
        (case / "sce_module").mkdir(parents=True)
        image = bytearray(module_with_symbol(True))
        phoff, = struct.unpack_from("<Q", image, 32)
        phsize, phcount = struct.unpack_from("<HH", image, 54)
        for index in range(phcount):
            header = phoff + index * phsize
            if struct.unpack_from("<I", image, header)[0] == 1:
                flags, = struct.unpack_from("<I", image, header + 4)
                struct.pack_into("<I", image, header + 4, flags | 0x08100000)
        (case / "sce_module" / "bundled.prx").write_bytes(bytes(image))
        (case / "input.elf").write_bytes(main_fixture())
        result = subprocess.run([str(relinker), "--windows", "--guest-dir", "libs", str(case / "input.elf"), str(case / "output.exe")],
                                cwd=case, capture_output=True, text=True, timeout=30)
        assert result.returncode == 0, (result.stdout, result.stderr)
        assert (case / "libs" / "bundled.prx.guest.prx").read_bytes().startswith(b"MZ")

        rejected = [
            (["--windows", "--guest-dir", "../escape"], "plain relative"),
            (["--windows", "--guest-dir", "/absolute"], "plain relative"),
            (["--windows", "--guest-dir", "C:\\elsewhere"], "plain relative"),
            (["--guest-dir", "guest"], "--windows"),
            (["--windows", "--skip-sce-module", "--guest-dir", "guest"], "skip-sce-module"),
        ]
        for index, (options, text) in enumerate(rejected):
            result = convert(work / f"rejected-{index}", options)
            assert result.returncode != 0 and text in result.stderr + result.stdout, (options, result.returncode, result.stdout, result.stderr)


main()
