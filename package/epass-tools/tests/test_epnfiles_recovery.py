"""Exercise EFS1 replay, directory traversal and failed cancellation."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest


HERE = Path(__file__).resolve().parent
SOURCE = HERE.parents[2] / "board/rhodesisland/epass-next/src"


class Recovery(unittest.TestCase):
    def test_recovery(self):
        with tempfile.TemporaryDirectory() as folder:
            probe = Path(folder) / "recovery"
            subprocess.run([*shlex.split(os.environ.get("CC", "cc")), "-Wall", "-Wextra", "-Werror",
                            "-I", SOURCE, HERE / "epnfiles_recovery.c", "-Wl,--wrap=unlinkat",
                            "-o", probe], check=True)
            subprocess.run([probe], cwd=folder, check=True, timeout=20)


if __name__ == "__main__":
    unittest.main()
