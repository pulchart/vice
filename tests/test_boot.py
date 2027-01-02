"""The computers start and load a program from a real drive.

The program ends VICE through the debug cartridge, with an exit code that VICE
itself never uses. A computer that hangs runs into the cycle limit.
"""

import os
import subprocess
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BIN = os.environ.get("VICE_BIN", os.path.join(ROOT, "dist", "headless", "bin"))
PASSED = 42
DEBUG_CARTRIDGE = 0xD7FF


def tool(name, *args, **kwargs):
    return subprocess.run([os.path.join(BIN, name), *args], stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                          errors="replace", timeout=60, **kwargs)


class Boot(unittest.TestCase):
    def start(self, computer, drive, image, value=PASSED, on_disk=True):
        with tempfile.TemporaryDirectory() as directory:
            program, disk = directory + "/test.prg", directory + "/test." + image
            source = "10 if peek(186)<>8 then end\n20 bank 15:poke %d,%d\n" if computer == "x128" else \
                     "10 if peek(186)<>8 then end\n20 poke %d,%d\n"
            tool("petcat", "-w70" if computer == "x128" else "-w2", "-o", program,
                 input=source % (DEBUG_CARTRIDGE, value), text=True, check=True)
            write = ["-write", program, "test"] if on_disk else []
            tool("c1541", "-format", "test,01", image, disk, *write, check=True)
            return tool(computer, "-default", "-warp", "-debugcart", "-limitcycles", "60000000",
                        "-drive8type", drive, "-drive8truedrive", "-autostart", disk + ":test")

    def check(self, computer, drive, image):
        result = self.start(computer, drive, image)
        self.assertEqual(result.returncode, PASSED, result.stdout[-2000:])

    def test_c64_1541(self):
        self.check("x64sc", "1541", "d64")

    def test_c64_1581(self):
        self.check("x64sc", "1581", "d81")

    def test_c128_1571(self):
        self.check("x128", "1571", "d71")

    def test_missing_file(self):
        """The test can fail: without the program nothing ends VICE with the code."""
        result = self.start("x64sc", "1541", "d64", on_disk=False)
        self.assertNotEqual(result.returncode, PASSED)
        self.assertIn("cycle limit reached", result.stdout)


if __name__ == "__main__":
    unittest.main()
